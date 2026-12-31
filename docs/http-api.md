# HTTP API

> **Status: draft.** The firmware and the web UI implement this page. Change it freely until the first stable release, together with both sides, and keep it in sync with the code afterwards. The mock server (`tools/mock_server.py`) implements it too, for UI work without hardware.

The bridge serves the web UI at `/` and a JSON API under `/api/`. All bodies are UTF-8 JSON unless noted. Long-running actions return `202 Accepted`; their progress arrives over the WebSocket, or by polling the matching `GET`.

## Conventions

- Errors return a 4xx/5xx status with `{"error": "<code>"}`. The `<code>` values are stable strings the UI maps to translated text. Codes used by every endpoint:
  - `401 {"error": "login_required"}`: the endpoint needs an admin session.
  - `403 {"error": "setup_finished"}`: a setup-only endpoint after setup.
  - `403 {"error": "hotspot_only"}`: a Wi-Fi setup endpoint called from the home network.
  - `400 {"error": "bad_request"}`: the body is missing or malformed.
  - `403 {"error": "csrf"}`: a state-changing request without the `X-ChiriBridge: 1` header.
  - `404 {"error": "not_found"}`, `405 {"error": "bad_method"}`: no such endpoint or robot, or not with this method. Below `/api/vacs/{id}/` a wrong method is `not_found` too.
  - `500 {"error": "storage"}`, `503 {"error": "no_memory"}`: the bridge could not save or had no memory for the request; try again.
  - `503 {"error": "busy"}`: too many requests that wait for a robot or the cloud; try again. `409 {"error": "busy"}`: a firmware install or upload is running.
- Every `POST`, `PUT`, `PATCH` and `DELETE` carries the header `X-ChiriBridge: 1`. It is cheap CSRF protection on top of `SameSite=Strict`, because a cross-site form can't set it.
- Secrets (the Wi-Fi password, the account's tokens, the robots' keys, the MQTT password, the camera's PIN) are write-only. `GET` responses never include them. The settings backup is the one exception for the first and the MQTT password, and it needs the admin password again.
- A robot's `id` is its ID in the Roborock account (`duid`), URL-encoded in paths.
- Times: `*_s` fields are seconds (ages or durations); `*_at` fields are Unix times in seconds, or `null` while the clock is not synced.
- Unknown values are `null`.

## Access rules

| Mode | Client on the hotspot | Client on the home network |
|---|---|---|
| Setup | The Wi-Fi endpoints, `/api/reach`, `/api/info`, language and clock, `PUT /api/setup/screen`, the WebSocket | `/api/info`, `/api/reach`, language and clock, creating the admin password, login; everything else with a session |
| Normal (after setup) | `/api/info`, `/api/reach`, login; the Wi-Fi endpoints with a session | `/api/info`, `/api/reach`, login; everything else, the Wi-Fi endpoints included, with a session |

- **Open in every mode:** `/api/info`, `/api/reach`, `GET /api/lang`, `POST /api/admin/password` and `POST /api/admin/decline` (only while no password is set), `/api/login`, `/api/logout`.
- **Open during setup, a session after:** `PUT /api/lang`, `PUT /api/time`. The page uses them on the password screens.
- **The Wi-Fi endpoints:** during setup, hotspot clients only (`403 hotspot_only` elsewhere). After setup, a session on either side: on the home network for Change Network in the settings pages, on the hotspot for when it came back because the saved network is gone.
- **Setup only:** `PUT /api/setup/screen` and `POST /api/setup/finish` (`403 setup_finished` after setup), for hotspot clients or with a session.
- **The WebSocket:** a session. During setup hotspot clients may connect without one, and get only `hello` and `wifi` events. Ending sessions (a new password, signing out, a restored backup) closes every WebSocket, and each page connects again if it still may. A browser's request must also come from the bridge's own page (`Origin` naming the same host as `Host`), since browsers let any site open a WebSocket to any address and read it. One that is refused is closed without an answer, and the page falls back to polling.
- **Everything else needs a session, in setup mode too:** the account, robots, scenes, platform, pairing, status, bridge information, logs, MQTT, firmware, backup, restore and restart. That is why the admin password is created first on the home network ([setup-flow.md](setup-flow.md#protect)). During setup it can't be created over the hotspot (`403 home_network_only`).

A request without the session it needs gets `401 login_required`. Sessions live in RAM, so every restart ends them and the page signs in again.

**Without a password.** When the admin password was declined (`"admin": "declined"` in `/api/info`), every request from the home network counts as having a session, and no request from the hotspot does. A hotspot visitor then creates a password first, as after a reset (`POST /api/admin/password` is open while there is no password, outside setup on the hotspot too). With no cookie to rely on, the bridge also checks the `Host` header of every `/api/` request and the WebSocket: it must name the bridge, as its IP address, its hostname with or without a domain (`chiribridge32-7f3a`, `chiribridge32-7f3a.local`, `chiribridge32-7f3a.lan`) or the hotspot address, else `403 {"error": "host"}`. This keeps a web page that rebinds its own domain name to the bridge's address from using the API.

## Common

| Method | Path | Purpose |
|---|---|---|
| `GET` | `/api/info` | Bridge summary, below. Never needs a session |
| `GET` | `/api/lang` | `{"lang": "<code>" \| null}`: the stored choice, `null` while the page follows the browser |
| `PUT` | `/api/lang` | `{"lang": "<code>" \| null}`. `null` goes back to detection. Any language tag of at most 15 characters (`en`, `zh-Hant`, `pt-BR`) is stored, else `400`: the list of languages belongs to the page ([i18n/README.md](../i18n/README.md)), so a new one needs no firmware change. Needs a session after setup |
| `GET` | `/api/reach` | `{"via": "hotspot" \| "home", "product": "ChiriBridge32", "name": "chiribridge32-7f3a", "version": "0.10.0"}`. `via` is the side the request came from, judged by the client's address. `product`, `name` (the bridge's name on the network, without `.local`) and `version` let a page that looks for bridges at home say which one it found. Sends `Access-Control-Allow-Origin: *`, because the `joined` page on `192.168.4.1` calls it on the bridge's home address. So any website can read the answer, and nothing about addresses, the Wi-Fi network, devices or accounts belongs in it. Answers in every mode |
| `PUT` | `/api/time` | `{"tz_offset_min", "now"}`, `"tz_name"` and `"tz_rule"`: the browser's UTC offset in minutes east (-840 to 840), its time zone and that zone's rule ([Time zone](#time-zone)), and its clock as a Unix time, used only while the bridge has no time from the network. The zone is taken only while the bridge's time zone is automatic. Needs a session after setup |
| `GET` | `/api/ws` | WebSocket, below. Needs a session after setup |

`GET /api/info`:

```json
{
  "name": "ChiriBridge32",
  "bridge_id": "7F3A",
  "hostname": "chiribridge32-7f3a.local",
  "ip": "192.0.2.42",
  "hotspot": "ChiriBridge32-7F3A",
  "via": "hotspot",
  "version": "0.1.0",
  "chip": "ESP32-S3",
  "mode": "setup",
  "setup_screen": "account",
  "wifi_ssid": "Home",
  "lang": null,
  "platform": "homekit",
  "matter_vac": null,
  "platforms": ["homekit", "matter"],
  "psram": true,
  "admin": "unset",
  "admin_set": false,
  "logged_in": false,
  "account": {"state": "none", "email": null, "region": "", "cloud": false},
  "vacs": 0
}
```

- `usage` (signed in, from the home network): `{"share", "seen", "again"?}` as in [`/api/usage`](#status-and-robots), or `{"ready": false}` until the bridge has read whose version it runs. Missing in a build without usage statistics.
- `mode`: `setup` until `/api/setup/finish`, then `normal`.
- `setup_screen`: the last setup screen reached on the home network, or `null`. Opening the bridge's address continues there.
- `admin`: `unset` (no password, nothing decided), `set`, or `declined` (the person chose to go without one). `admin_set` is `admin == "set"`. `logged_in` is `true` for a request that counts as signed in, which without a password is every request from the home network.
- `hostname`: the bridge's `.local` name as it actually got it ([Network](#network)).
- `ip`, `wifi_ssid`: the station's address and network, or `null` before joining.
- `hotspot`: the setup hotspot's name, or `null` while it is off.
- `platform`: `homekit`, `matter`, `off` for neither, or `null` before anything is chosen. `platforms` lists the ones this image carries, without `off`.
- `matter_vac`: the robot Matter shows ([matter.md](matter.md)), or `null`. Only for a request that counts as signed in.
- `psram`: `false` on a board without PSRAM, which can't serve robots; the page says so.
- `account`: below; `email` only for a request that counts as signed in.
- `vacs`: how many robots are on the bridge.
- `update`: the version that can be installed as an update, as the bridge's last look at its channel found it, or `null`. Only for a request that counts as signed in. The page reads it and never asks for it to be looked up; `POST /api/firmware/check` does that, and its answer counts here too.

## Setup

These endpoints serve the setup flow. Who may call each is in [Access rules](#access-rules).

**On the hotspot** during setup (`403 hotspot_only` from the home network). After setup, with a session from either side, for Change Network ([settings-page.md](settings-page.md#name--network)):

| Method | Path | Purpose |
|---|---|---|
| `POST` | `/api/wifi/scan` | Start a scan (`202`) |
| `GET` | `/api/wifi/scan` | `{"scanning": bool, "networks": [{"ssid", "rssi", "level": 1-3, "secure": bool, "channel"}]}`, strongest first, one entry per SSID |
| `POST` | `/api/wifi/connect` | `{"ssid", "password"}` starts joining (`202`). `password` is `""` for open networks, up to 63 characters, or the key as 64 hex digits |
| `GET` | `/api/wifi/status` | `{"phase": "idle" \| "joining" \| "dhcp" \| "joined" \| "failed", "error": "wrong_password" \| "not_found" \| "no_ip" \| null, "ssid", "ip", "hostname"}`. `ssid` is the network being joined or joined (`null` before any), `ip` is `null` until joined, `hostname` is the bridge's `.local` name |

**With a session** (on either side, in practice the home network):

| Method | Path | Purpose |
|---|---|---|
| `PUT` | `/api/platform` | `{"platform": "homekit" \| "matter" \| "off", "vac"?}`. `off` is neither of them: only the page and, if it is on, MQTT; the pairings stay for when that platform is chosen again. `vac` is the robot Matter shows; without it, the first one. What is chosen already: `200`, nothing changes. In setup mode, while no platform runs, the choice is only stored (`200`); it starts with `POST /api/platform/start`. `off` while no platform runs is `200` as well. Any other change restarts the bridge (`202`): into the other platform, where it has to be paired unless it was before, into none, or with another robot in Matter. `400 {"error": "bad_request"}` for a platform this image doesn't have or an unknown robot |
| `POST` | `/api/platform/start` | Start the chosen platform, which the `pair` screen does when it opens. `200` once it runs, also when it ran already; `409 {"error": "no_platform"}` before one is chosen and while it is off; `500 {"error": "platform_failed"}` |
| `GET` | `/api/pairing` | Pairing code and QR, below. `409 {"error": "no_platform"}` before one is chosen and while it is off, `503 {"error": "not_ready"}` while it is still starting |
| `PUT` | `/api/setup/screen` | `{"screen"}`: remember the screen reached |
| `POST` | `/api/setup/finish` | Ends setup mode and starts the 5-minute hotspot shutdown. `409 {"error": "no_password"}` while the admin password was neither created nor declined. The bridge also ends setup by itself once a HomeKit controller or Matter fabric has paired, if the password was created or declined; until then, the hotspot turns off 30 minutes after the bridge joined the network |

`GET /api/pairing`:

```json
{
  "platform": "homekit",
  "code": "123-45-678",
  "setup_uri": "X-HM://0023ISYWY1234",
  "qr": {"size": 25, "modules": "<base64>"},
  "factory": false,
  "paired": false,
  "controllers": 0
}
```

- `modules` is the QR module matrix as base64, row by row, one bit per module, most significant bit first, rows padded to whole bytes. The page draws it as one SVG path.
- `factory`: the codes come from the factory data (and so are printed on the bridge).
- `controllers`: HomeKit controllers, or Matter ecosystems: fabrics, with the iPhone's own (Apple Keychain, vendor 0x1384) counted with Apple Home's (0x1349) while both are there ([matter.md](matter.md#pairing)). `paired` is true as soon as there is any controller or fabric. `/api/status` and `/api/bridge` report the same count.
- `pairings`, Matter only: every fabric, `{"id": 4, "vendor_id": 4937, "label": "Home"}`, where `id` is the fabric index (the ID for `DELETE /api/pairing/{id}`), `vendor_id` the commissioner's vendor ID and `label` the label it gave the fabric, possibly empty. HomeKit lists none.
- For Matter, asking opens commissioning for 15 minutes when it isn't open, also on a bridge that already has fabrics, so the code shown can be used to add the bridge to another ecosystem, or again after it was removed from one ([matter.md](matter.md#pairing)).

## Admin

| Method | Path | Purpose |
|---|---|---|
| `POST` | `/api/admin/password` | `{"password"}`, at least 8 characters. Only while no password is set (`409 {"error": "password_set"}` otherwise), also after it was declined, which it ends; logs in as well. During setup only from the home network (`403 {"error": "home_network_only"}` on the hotspot) |
| `DELETE` | `/api/admin/password` | `{"password"}`: remove the password, from Name & Network ([settings-page.md](settings-page.md#admin-password)). The bridge then goes without one, as after `decline`, and every session ends. Needs a session; `409 {"error": "no_password"}` while none is set; only from the home network (`403 {"error": "home_network_only"}`); `403 {"error": "wrong_password"}`, counted toward the sign-in limit (`429` while locked out) |
| `POST` | `/api/admin/decline` | Go without a password ([setup-flow.md](setup-flow.md#protect)). Only while no password is set (`409 {"error": "password_set"}`), and only from the home network, in every mode (`403 {"error": "home_network_only"}`) |
| `POST` | `/api/login` | `{"password"}` → session cookie `chb_session` (`HttpOnly`, `SameSite=Strict`, `Path=/`). `403 {"error": "wrong_password"}`. After 5 wrong attempts, `429 {"error": "too_many_attempts", "retry_s": n}` |
| `POST` | `/api/logout` | Ends the session |

Sessions end after 7 days, or 30 minutes without a request. The bridge keeps at most 4 sessions; a fifth login ends the oldest.

## Account and robots

The account is the one of the Roborock app. The bridge keeps what the sign-in handed out, never the password. Requests here that ask the cloud can take up to half a minute.

| Method | Path | Purpose |
|---|---|---|
| `POST` | `/api/account/code` | `{"email", "region"?}`: have a sign-in code sent to the address. `202 {"step": "code_sent"}`. `region` (`us`, `eu`, `cn`, `ru`) only when the cloud can't tell the account's own |
| `POST` | `/api/account` | `{"email", "code"}` or `{"email", "password", "region"?}`: sign in. `200 {"step": "ok"}` |
| `DELETE` | `/api/account` | Sign out. The robots stay, and those on the home network go on working. `{"forget": true}` removes them too |
| `GET` | `/api/vacs/found` | The account's devices, `?refresh=1` read anew: `{"found": [{"id", "name", "model", "product", "shared", "online", "added", "fit"}], "max": 6}`. `fit`: `ok`, `other_protocol` (a robot whose protocol this firmware doesn't speak) or `not_a_vacuum`. `409` for `no_account` and `account_expired`, `504 {"error": "unreachable"}` |
| `PUT` | `/api/vacs` | `{"ids": [...]}`: add these robots; those already there stay. `200 {"added": 2}`, with `"error"` when some couldn't be. `409` with `vac_limit`, `unsupported` or `not_found` when none was added |

The sign-in's errors: `403 account_rejected` (a wrong address or password), `410 code_wrong` (a wrong or old code), `429 too_many_codes`, `409 account_terms` (the app has terms to accept first), `504 unreachable`, and `502 account_failed` with the cloud's words in `detail`.

`account` in `/api/info` and `/api/status`: `state` is `none`, `ok` or `expired` (the cloud took the access back: sign in again); `cloud` says whether the bridge is connected to the cloud's MQTT server now.

## Status and robots

| Method | Path | Purpose |
|---|---|---|
| `GET` | `/api/status` | `{"bridge": {...}, "account": {...}, "vacs": [robot summary]}`, below |
| `GET` | `/api/bridge` | Bridge information, below |
| `GET` | `/api/bridge/debug` | `text/plain`: the "Copy Information" block, English, without network name, addresses, MAC, broker, and without the robots' names, IDs and serial numbers |
| `GET` | `/api/vacs/{id}` | Robot detail, below |
| `PATCH` | `/api/vacs/{id}` | `{"name"}`: rename. The MQTT topic stays. `{"show": {"dock": true, "rooms": false}}`: show or hide parts in Apple Home, each one of the robot's `show` keys |
| `DELETE` | `/api/vacs/{id}` | Remove the robot from the bridge, and from HomeKit, Matter and Home Assistant |
| `POST` | `/api/vacs/{id}/command` | Below. `202`: it is on its way; the result arrives as a `vac` event, or a `refused` one |
| `GET` | `/api/vacs/{id}/map` | Below |
| `GET` | `/api/vacs/{id}/records/{begin}/map` | The map of a finished clean, by its start time from `get_clean_summary`: like the live map, without the headers. Errors as for `rpc` |
| `POST` | `/api/vacs/{id}/rpc` | Below |
| `GET` | `/api/scenes` | `{"scenes": [{"id", "name", "vacs": [robot IDs]}]}`: the routines of the Roborock app |
| `POST` | `/api/scenes/{id}/run` | Run one (`202`). `409 {"error": "account_expired"}` without a working account |
| `GET` | `/api/usage` | [Usage statistics](usage-statistics.md): `{"share": true \| false \| null, "seen": bool, "again"?: true, "host", "last_sent": <unix time> \| null, "report": {…}}`. `share` is `null` until somebody answers; `seen` says that the question has opened by itself; `again` that an earlier answer was to another question; `report` is what the bridge would send now, with `id` `null` while nothing is shared. Home network only (`403 home_network_only`); `404` in a build without them, and for a few seconds after a start |
| `PUT` | `/api/usage` | `{"share": bool}` or `{"seen": true}`; answers like `GET`. A first report follows a yes after about 15 seconds |
| `POST` | `/api/restart` | Restart the bridge (`202`) |

`bridge` in `/api/status`:

```json
{
  "version": "0.1.0",
  "uptime_s": 187980,
  "rssi": -58,
  "rssi_level": "good",
  "heap_free": 184320,
  "heap_min": 144384,
  "heap_total": 307200,
  "platform": "homekit",
  "controllers": 2,
  "mqtt": "connected",
  "hotspot": false
}
```

- `rssi_level`: `excellent` (≥ -50), `good` (≥ -60), `fair` (≥ -70), `weak`.
- `mqtt`: `off`, `connecting`, `connected` or `error`.

A robot summary (in `/api/status` and the `vac` event):

```json
{
  "id": "0AbCdEfGhIjKlMnOpQrStU",
  "name": "Upstairs",
  "model": "roborock.vacuum.a15",
  "product": "S7",
  "shared": false,
  "local": true,
  "seen_s": 2,
  "phase": "cleaning",
  "state": 18,
  "battery": 82,
  "error": 0,
  "dock_error": 0,
  "mode": "vacuum_mop",
  "fan": 102,
  "water": 202,
  "route": 300,
  "cleaning": 3,
  "progress": 40,
  "area_cm2": 184000,
  "time_s": 1260,
  "room": 17,
  "map": 0,
  "dock": 3,
  "mop_on": true,
  "locked": false,
  "tanks": {"clean": true, "dirty": true},
  "parts": {"main_brush": 87, "side_brush": 80, "filter": 74, "sensors": 100},
  "done_s": null
}
```

- `product`: the model's name in the shops, `null` for one this firmware doesn't know.
- `shared`: somebody else's robot, shared with this account. `local`: reached over the home network now, else through the cloud.
- `seen_s`: how old the state is; `null` before the first answer, and then the fields after `phase` are left out.
- `phase`: `offline`, or what the many codes of `state` come down to: see `rr_phase_name` in `components/chb_rr`. `state`, `error`, `dock_error`, `fan`, `water`, `route` and `dock` are the robot's own codes; the page puts them into words.
- `cleaning`: 0 not, 1 everywhere, 2 a zone, 3 rooms, 4 a spot.
- `room`: the room being cleaned, for a clean of one room started here; the page finds others from the map.
- `tanks`: whether each is all right, for those the robot reports (`clean`, `dirty`, `bag`, `fluid`).
- `parts`: percent of life left. The dust bag has none, because no robot measures how full it is: `tanks.bag` says when the dock wants a new one.
- `done_s`: seconds since the last clean seen from here ended.

`GET /api/vacs/{id}` adds `serial`, `firmware`, `ip`, and:

```json
{
  "caps": ["rooms", "mop", "mop_only", "route", "custom", "dust", "wash", "carpet", "child_lock"],
  "modes": ["vacuum", "vacuum_mop", "mop", "custom"],
  "fans": [101, 102, 103, 104],
  "waters": [201, 202, 203],
  "routes": [300, 301, 304],
  "rooms": [{"id": 16, "name": "Kitchen"}],
  "show": {"rooms": false, "dock": true, "is_cleaning": false},
  "mqtt_topic": "chiri_7F3A/upstairs",
  "camera_pin": false
}
```

- `caps`: what the robot can do (`rr_cap_name` in `components/chb_rr`); the page shows a feature only with its cap.
- `camera_pin`: only for a robot with a camera: its PIN is remembered here.

`POST /api/vacs/{id}/command` takes one of:

- `{"do": "start"}`: a name from `chb_do_from_name`: `start`, `pause`, `resume`, `stop`, `dock`, `locate`, `spot`, `dust`, `wash` and `dry`, the last three also with `_stop`.
- `{"rooms": [16, 17], "repeat": 2}`: clean these rooms, in this order. A clean under way ends first.
- `{"mode": "vacuum"}`: one of the robot's `modes`.
- `{"fan": 102, "water": 202, "route": 300}`, any subset: the robot's own codes.

`400 bad_request`, `409 offline`, or `409 unsupported` for what this robot doesn't do.

### Map

`GET /api/vacs/{id}/map?after=<seq>` answers with the robot's own map file (`RRMap`, [roborock-protocol.md](roborock-protocol.md)) as `application/octet-stream` with `Content-Encoding: gzip`, exactly as the robot packed it; the page draws it. `204` when there is none newer than `after`. Headers of both: `X-Map-Seq`, `X-Map-Age` (seconds) and `X-Map-State` (`none`, `reading`, `ok`, `busy`: the robot is making one, `offline`: the cloud isn't connected, and maps only travel through it).

The bridge reads maps only while somebody looks: each request here keeps it going for 30 seconds, every 5 seconds while the robot moves. A `map` event says that a new one is there.

### Everything else a robot does

`POST /api/vacs/{id}/rpc` with `{"method", "params"}` sends one request of the robot's own protocol and waits for the answer: `200 {"result": ...}`. Do not disturb, volume, the dock's settings, records and the rest go this way ([roborock-protocol.md](roborock-protocol.md) lists them). Errors: `403 blocked` for the methods the bridge never sends (resetting, erasing maps, updating the robot's firmware and the like), `409 refused` with the robot's words in `detail`, `409 unknown` when this model lacks it, `409 offline`, `504 timeout`.

### Schedules

The robot starts them by itself, without the bridge. Models keep them in two ways, and newer ones need a record in the cloud too ([roborock-protocol.md](roborock-protocol.md)); here they are all alike. Requests can take up to a minute.

| Method | Path | Purpose |
|---|---|---|
| `GET` | `/api/vacs/{id}/schedules` | `{"schedules": [...]}`, below |
| `POST` | `/api/vacs/{id}/schedules` | A new one: `{"h", "m", "days", "rooms"?, "mode"?, "fan"?, "water"?, "route"?, "repeat"?}` |
| `PUT` | `/api/vacs/{id}/schedules/{schedule}` | The same fields and `on`, all of them: change it. It has another `id` afterwards. `{"on": bool}` alone turns it on or off |
| `DELETE` | `/api/vacs/{id}/schedules/{schedule}` | Remove it |

```json
{"id": "1792329301298", "on": true, "h": 9, "m": 30, "days": [1, 2, 3, 4, 5], "once": null, "rooms": [16, 17],
 "mode": "vacuum_mop", "fan": 102, "water": 202, "route": 300, "repeat": 1, "fixed": false}
```

- `days`: 0 is Sunday. A schedule for one day has none, and `once` is `{"month", "day"}`. The time is the robot's own.
- `rooms`: empty for the whole home.
- `mode` is `""` and the codes are `null` for one that leaves them to how the robot is set then.
- `fixed`: it says more than the bridge can write; it can be turned on and off and removed.

Errors: `409 account_expired` when the cloud is needed and there is no working account, `504 unreachable` when it doesn't answer or refuses, `409 fixed`, `409 limit` (24 are there), and those of `rpc`.

### Live video

The video goes from the robot to the browser over WebRTC and never through the bridge, which unlocks the camera and passes the messages that connect the two on. Remote viewing has to be allowed in the Roborock app, where the PIN is set too.

| Method | Path | Purpose |
|---|---|---|
| `POST` | `/api/vacs/{id}/camera/start` | `{"pin"?, "remember"?, "quality"?: "HD" \| "SD"}`. Without `pin`, the remembered one. `200 {"client_id", "turn": {"url", "user", "pwd"} \| null}`. `403 pin_needed`, `403 pin_wrong` (never tried twice: robots lock the camera after a few), `409 camera_in_use` |
| `POST` | `/api/vacs/{id}/camera/alive` | At least once a minute while watching; else the bridge switches the camera off. `{"path"?: "direct" \| "relay"}`, once it is connected, is for the log |
| `POST` | `/api/vacs/{id}/camera/stop` | Switch it off. `{"why"?}`, how far a video that failed came, is for the log |
| `DELETE` | `/api/vacs/{id}/camera/pin` | Forget the PIN |

In between, the page sends its offer and candidates with `/rpc`: `send_sdp_to_robot`, `get_device_sdp`, `send_ice_to_robot`, `get_device_ice` ([roborock-protocol.md](roborock-protocol.md)).

`GET /api/bridge`:

```json
{
  "firmware": {"version": "0.1.0", "slot": "ota_0", "built": "2026-12-15 10:00:00", "idf": "v6.0.2",
               "matter": "release/v1.6.1", "homekit": "613f0a7", "image_size": 1500000, "slot_size": 3932160},
  "running": {"uptime_s": 187980, "started_at": 1765500000, "restart_reason": "power_on", "boot_count": 12, "clock_synced": true,
              "brownouts": 0, "brownout_at": null},
  "hardware": {"chip": "ESP32-S3", "revision": "0.2", "cores": 2, "mhz": 240, "flash": 8388608, "psram": 8388608,
               "mac": "02:00:00:00:7f:3a", "bridge_id": "7F3A"},
  "memory": {"heap_free": 184320, "heap_min": 144384, "heap_total": 307200, "heap_largest": 110592, "psram_free": null},
  "network": {"ssid": "Home", "rssi": -58, "rssi_level": "good", "channel": 6, "bssid": "...", "hostname": "chiribridge32-7f3a.local",
              "ip": "192.0.2.42", "netmask": "255.255.255.0", "gateway": "192.0.2.1", "dns": "192.0.2.1", "hotspot": false},
  "services": {"platform": "homekit", "controllers": 2, "mqtt": {"state": "connected", "broker": "host:1883", "tls": false, "client_id": "chiri_7F3A"},
               "account": {"state": "ok", "email": "you@example.org", "region": "eu", "cloud": true}}
}
```

- `services.mqtt`: `broker` and `client_id` are `null`, and `tls` is `false`, while MQTT is off.
- `services.account`: as in `/api/status`.

`restart_reason`: `power_on`, `reset_button`, `update`, `rollback`, `platform_switch`, `matter_vac` (Matter shows another robot), `restore`, `restart`, `watchdog`, `crash`, `brownout`, `unknown`.

After a crash, `running` also has `crash`: `{"task": "httpd", "why": "LoadProhibited", "pc": 1107558400, "trace": "0x42012345 0x42023456", "uptime_s": 4560}`: the task that ran, the exception or the text of `abort()`, its address, the callers' addresses (Xtensa chips only), and how long the bridge had run. The same is in the log's first lines. It is kept in RTC memory through the restart, without writing flash, and only the start right after the crash shows it. The addresses belong to that version's ELF file.

`brownouts`: restarts for low voltage since the power was last connected (a power-on start sets it to 0); `brownout_at`: the start time of the last one, `null` when there was none or the clock wasn't known since it.

## Logs

| Method | Path | Purpose |
|---|---|---|
| `GET` | `/api/logs` | The ring buffer as `{"lines": [{"seq", "t", "lv", "tag", "msg"}]}`, newest first. `t` is `"HH:MM:SS"` (wall clock once synced, uptime before). `lv` is `I`, `W` or `E`. The answer's own `seq` is the latest line's. `?after=<seq>` gives only the lines after that one, or all of them when the bridge's latest is older, as after a restart. New lines arrive over the WebSocket. The log is kept in RAM, so `seq` starts over at every restart |

## MQTT

| Method | Path | Purpose |
|---|---|---|
| `GET` | `/api/mqtt` | `{"enabled", "host", "port", "tls", "user", "password": {"set": bool}, "topic", "topic_default", "telemetry_s", "ha_discovery", "state", "error"}`: `topic` is the device topic in use, `topic_default` the one an empty name gives |
| `PUT` | `/api/mqtt` | The same fields, any subset; `password` is a string to change it, `null` to clear it, absent to keep it. Saves and reconnects (`202`); state changes arrive over the WebSocket. Errors, all `400`: `bad_host` (empty while enabled, 64 bytes or more, or with a `/`), `bad_port` (not 1 to 65535), `bad_topic` (not 1 to 32 letters, digits, `-` or `_`; `null`, `""` or the default itself restores the default), `bad_request` (`telemetry_s` not 10 to 3600, `user` or `password` of 64 bytes or more, a wrong type) |

`state` is `off`, `connecting`, `connected` or `error`. `error` comes with the `error` state as a code, else it is `null`: `unreachable`, `refused` (the broker refused the connection), `auth` (wrong user name or password), `dns` (the host name didn't resolve), `tls` or `no_memory`.

## Network

The bridge's name and IP address settings ([settings-page.md](settings-page.md#name--network)). With a session.

| Method | Path | Purpose |
|---|---|---|
| `GET` | `/api/network` | Below |
| `PUT` | `/api/network` | `{"hostname"}`, `{"ipv4"}` or both. `hostname`: 1 to 32 characters of `A`–`Z`, `a`–`z`, `0`–`9` and `-`, not starting or ending with `-`, or `null` for the default. Capitals are kept, so compare names without regard to case; `400 {"error": "bad_hostname"}` otherwise. It applies at once. `ipv4`: `{"mode": "dhcp"}` or `{"mode": "static", "ip", "netmask", "gateway", "dns"}` (`dns` may be `""`, meaning the gateway); `400 {"error": "bad_address"}` for addresses that don't make a subnet, a gateway off the subnet, or the hotspot's subnet. The reply (`200`, the `GET` body with the new settings) goes out first; the address changes about a second later |

`GET /api/network`:

```json
{
  "hostname": "chiribridge32-7f3a",
  "default_hostname": "chiribridge32-7f3a",
  "ipv4": {"mode": "dhcp", "ip": "", "netmask": "", "gateway": "", "dns": ""},
  "current": {"ip": "192.0.2.42", "netmask": "255.255.255.0", "gateway": "192.0.2.1", "dns": "192.0.2.1"}
}
```

- `ipv4` is what is saved; its addresses are `""` in `dhcp` mode. `current` is what the bridge uses now, `null` while it has no address.
- A static address is kept for the Wi-Fi network it was saved on. Joining another network (`POST /api/wifi/connect`, Improv) returns to `dhcp`, and so does holding the button for 10 seconds.
- **Changing network after setup.** `POST /api/wifi/connect` answers `202`, turns the hotspot on and leaves the saved network for the new one, which is saved only once the bridge has an address there. When joining fails, the bridge goes back to the saved network, and `/api/wifi/status` reports `failed` with the reason there. The hotspot turns off 5 minutes after the bridge is back on a network.

### Time zone

| Method | Path | Purpose |
|---|---|---|
| `GET` | `/api/timezone` | `{"auto": bool, "name": "Europe/Berlin", "rule": "<+01>-1<+02>,M3.5.0,M10.5.0/3", "offset_min": 60}`. `name` and `rule` are `""` when only an offset is known; `offset_min` is the current UTC offset in minutes east |
| `PUT` | `/api/timezone` | `{"auto": true}`, or `{"auto": false, "name", "rule"}`. `rule` is a POSIX `TZ` string of up to 63 characters (letters, digits, `<>+-,.:/`), `400 {"error": "bad_request"}` otherwise; the bridge applies it at once. With a session |

- The page computes `rule` from the browser's own time zone data (`Intl`): the standard and daylight offsets of the zone this year, and the two changes between them as `Mm.w.d/time`. Abbreviations are written as offsets (`<+01>`), never as names.
- The bridge stores `name`, `rule` and `auto` in the `ui` document next to `tz`, the offset in minutes.

## Firmware

| Method | Path | Purpose |
|---|---|---|
| `GET` | `/api/firmware` | `{"version", "slot", "previous": "0.0.9" \| null, "source": "chiribridge32.ctsite.cc/firmware", "channel": "stable", "channels": ["stable", "beta"], "chip": "ESP32-S3", "build": "esp32s3", "signed_only": true, "ota": {"phase", "pct", "error", "version"}}`. `chip` is named as in `/api/info`; `build` is the build's part of a release file's name (`esp32s3`), for naming the file to upload. `signed_only` is the switch [Official Versions Only](firmware-update.md#official-versions-only) |
| `PUT` | `/api/firmware` | `{"signed_only": bool}`: whether only images signed by the project are installed (from the start `true`, `false` in a build with its own update server). Answers like `GET /api/firmware`. `400 {"error": "bad_request"}` without a boolean, `409 {"error": "busy"}` while an update runs, `500 {"error": "storage"}` when it can't be saved |
| `PUT` | `/api/firmware/channel` | `{"channel": "stable" \| "beta"}`, one of `channels`. Answers like `GET /api/firmware`, whose `source` follows the channel. `400 {"error": "bad_channel"}` for a channel the build doesn't offer, `409 {"error": "busy"}` while an update runs |
| `POST` | `/api/firmware/check` | `{"latest", "available": bool, "newer": bool, "back": bool, "notes": [...]}` for the chosen channel. `notes` are the latest release's, whether or not it is newer; `newer` says it is newer than the running version, `back` that it isn't but may be installed all the same, because the bridge runs a build the project didn't sign ([firmware-update.md](firmware-update.md#going-back-to-an-official-version)), and `available` that one of the two holds and there is a file for this build. `502 {"error": "check_failed"}` |
| `POST` | `/api/firmware/install` | Download and install the latest release (`202`). Optional `{"version"}`: the release the page showed the notes of; when the channel's latest is another one (the channel changed, or a release came out since the check), nothing starts and the answer is `409 {"error": "changed"}`. `409 {"error": "busy"}` while an install or upload runs, `502 {"error": "check_failed"}` when no release for this build can be found |
| `POST` | `/api/firmware/upload` | Raw `.bin` body (`Content-Type: application/octet-stream`), streamed into the OTA slot. `200` then the bridge restarts. Errors are `400`: `wrong_chip` (with `"image_chip"` and `"chip"`, both chip names such as `"ESP32-S3"`), `wrong_build` (with `"image_flash"` and `"flash"`, flash sizes such as `"4MB"`: an image for another build of the same chip), `unsigned` and `bad_signature` (only while `signed_only`), `damaged` (not whole), `install_failed` (the bridge couldn't check or select the image, for want of memory), `not_firmware`, and `upload_failed` when the upload broke off; `409` for `busy`, `503` for `no_memory` |
| `POST` | `/api/backup` | `{"password"}`, which a bridge without a password doesn't need, → the settings backup as a JSON file download (`Content-Disposition: attachment; filename="chiribridge32-7f3a-2026-12-15.json"`, without the date while the clock is not synced), secrets included. `403 {"error": "wrong_password"}`; wrong passwords count toward the login limit, so `429 {"error": "too_many_attempts", "retry_s": n}` as for `/api/login` |
| `POST` | `/api/restore/check` | Backup file body → `{"bridge_id", "firmware", "created_at", "network", "vacs", "same_bridge": bool, "newer": bool}`. `400 {"error": "not_a_backup"}` |
| `POST` | `/api/restore` | Backup file body → `202`; the bridge replaces its settings and restarts |
| `POST` | `/api/factory-reset` | `{"bridge_id", "password"}`: erase every setting and restart, as right after installing ([settings-page.md](settings-page.md#erase-all-settings)). `bridge_id` must be this bridge's ID, capitals ignored (`400 {"error": "bad_confirm"}`); with an admin password, `password` must be it (`403 {"error": "wrong_password"}`, counted toward the sign-in limit; `429` while locked out). `202`, then the bridge erases the `nvs` partition, HomeKit pairings and Matter fabrics included, and restarts about 1.5 s later. The firmware and `fctry` (the pairing code) stay |

OTA progress (in `ota` and the `ota` event): `phase` is `idle`, `download`, `upload`, `verify`, `restart`, `confirm`, `done` or `rejected`; `pct` during transfer, `null` for a download whose size neither the server nor `release.json` gives; `error` with `rejected` (`unsigned`, `bad_signature`, `damaged`, `install_failed`, `wrong_chip` and `wrong_build` with the fields an upload's answer has, `download_failed`, `not_firmware`, and `not_newer` when a downloaded release isn't newer than the running firmware); `version` of the image being installed.

## WebSocket

`/api/ws` sends JSON text frames, one event each. The client sends nothing.

| `type` | Fields | When |
|---|---|---|
| `hello` | `seq` (latest log line), `update` as in `/api/info` | On connect. Without `update` for a hotspot client that isn't signed in |
| `log` | `seq`, `t`, `lv`, `tag`, `msg` | Every new log line |
| `vac` | `vac` (robot summary) | A robot's state or name changed |
| `vacs` | | Robots were added or removed: re-read `/api/status` |
| `rooms` | `id` | A robot's rooms changed: re-read its detail |
| `map` | `id` | A robot has a new map |
| `refused` | `id`, `what` | A robot didn't take a command |
| `scenes` | | The routines changed: re-read `/api/scenes` |
| `account` | `account` | The account's state changed |
| `wifi` | `phase`, `error`, `ssid` (the network being joined), `ip` | Joining progress |
| `mqtt` | `state`, `error` | MQTT state changed (values as in `/api/mqtt`) |
| `ota` | `phase`, `pct`, `error`, `version`, `update` | Firmware install progress, and the version that can be installed as in `/api/info` |
| `bridge` | `heap_free`, `heap_min`, `rssi`, `uptime_s` | Every 10 seconds |

## Settings backup file

```json
{
  "chiribridge32_backup": 1,
  "bridge_id": "7F3A",
  "firmware": "0.1.0",
  "created_at": 1765700000,
  "docs": {
    "net": {"ssid": "Home", "pass": "..."},
    "u00": {"...": "..."}
  }
}
```

`docs` holds every settings document as stored, keyed by its NVS key, unknown keys included. The account's tokens, the robots' keys and the camera's PIN are stored under keys starting with `t_` and are left out. A bridge keeps its own when the file is for the account it is signed in to; otherwise the account is `expired` after restoring, until somebody signs in.
