# Roborock protocol

What the bridge speaks with a robot and with Roborock's cloud. The maker publishes none of this. It was learned from others' work, and every line of the bridge's code was written for it:

| Source | Licence | What for |
|---|---|---|
| [python-roborock](https://github.com/Python-roborock/python-roborock) | Apache-2.0 | frames, sign-in, models and feature bits, codes |
| [homebridge-roborock-vacuum](https://github.com/tasict/homebridge-roborock-vacuum) | MIT | L01, map parts, rooms of a floor |
| [homebridge-roborock-room-clean](https://github.com/orenasher/homebridge-roborock-room-clean) | MIT | room cleaning, routines |
| [go2rtc](https://github.com/AlexxIT/go2rtc) | MIT | the camera's order of requests |
| [local_roborock_server](https://github.com/Python-roborock/local_roborock_server) (`docs/camera.md`, pull request 173), [roborock-camera](https://github.com/pickeld/roborock-camera) | MIT | the offer robots answer, and the way to send it |
| LocalRock (pull request 37), local_roborock_server (pull requests 179 and 362) | see there | the newer kind of schedules |

The bridge handles protocol `1.0` ("V1") and, on the home network, `L01`. Robots whose product says `A01` or `B01` (washers, wet and dry cleaners, the Q7 and Q10 series of 2025) speak another protocol; the page lists them as not supported yet.

**On real robots so far:** a Qrevo MaxV (`a87`), which speaks `1.0` at home, and an `a288` (Saros 20 or 20X), which speaks `L01` there: signing in, both connections, reading everything the page shows, and live video straight from the robot. What else was checked, and how, is in [testing.md](testing.md).

## The account

`rr_cloud.c`. Four servers, `usiot`, `euiot`, `cniot` and `ruiot.roborock.com`; any of them knows where an account lives.

1. `POST api/v1/getUrlByEmail` gives the account's server and country. When it doesn't know, the page asks for the region.
2. A code by e-mail: `POST api/v4/email/code/send`. Or a password.
3. `POST api/v3/key/sign?s=<16 random characters>` gives a key `k` for this sign-in. The headers `x-mercy-ks` and `x-mercy-k` carry both. A password is encrypted with AES-128-ECB under the characters of `k` in another order.
4. `POST api/v4/auth/email/login/code` or `…/pwd` answers a token and the `rriot` record: names and secrets (`u`, `s`, `h`, `k`), the web API's address and the MQTT server's.

`header_clientid` is `base64(md5(email + device))`; the device's name is made up once for each bridge, so that a new sign-in isn't a new client every time.

Answers have a `code`: 200 is success, 2008, 2012 and 3039 a wrong account or password, 2018 a wrong code, 9002 too many tries, 3006 and 3009 new terms to accept in the app, 2010 an ended sign-in.

**Only `*.roborock.com` is ever sent anything** (`rr_url_ok`), whatever address an answer names.

## The web API

`rr_hawk`. Requests to `rriot.r.a` are signed: `Authorization: Hawk id, s, ts, nonce, mac`, where `mac` is the HMAC-SHA-256 under `h` of `u:s:nonce:ts:md5(path):md5(query):md5(body)`, an empty part staying empty.

| Request | What |
|---|---|
| `GET api/v1/getHomeDetail` (the account's server, with the token) | the home's ID |
| `GET /v2/user/homes/<home>` | robots, those shared by others, products, rooms |
| `GET /user/scene/home/<home>`, `POST /user/scene/<id>/execute` | routines |
| `GET`, `POST`, `PUT`, `DELETE /user/devices/<duid>/jobs[/<id>]` | the newer schedules, below |

A robot has a `duid`, a `localKey` (the secret of its frames), a `pv` (protocol), and its `featureSet` and `newFeatureSet`.

## Frames

`rr_proto.c`. All numbers are big-endian.

| Bytes | Field |
|---|---|
| 3 | version: `1.0` or `L01` |
| 4 | sequence |
| 4 | random |
| 4 | time, seconds |
| 2 | protocol: 0 hello, 1 its answer, 2 ping, 3 its answer, 4 a request or answer on the home network, 101 and 102 the same through the cloud, 300 and 301 map parts |
| 2 | payload's length; left out with the payload |
| n | payload, encrypted |
| 4 | CRC-32 of everything before |

- **1.0**: AES-128-ECB with PKCS#7 padding. The key is the MD5 of the time's eight hex digits in the order 5 6 3 7 1 2 0 4, the local key and a constant.
- **L01**: AES-256-GCM. The key is the SHA-256 of the same text; the nonce is the first 12 bytes of the SHA-256 of sequence, random and time; the additional data is sequence, both hellos' random numbers, random and time.

A frame's key comes from its time, so the bridge sets its clock before it speaks with a robot, or gives up waiting for a time server after a while.

The payload is JSON: `{"dps": {"101": "{\"id\": …, \"method\": …, \"params\": …}"}, "t": …}`. The answer is in `dps["102"]`, with `result` or `error`. Data points a robot sends by itself (`121` state, `122` battery, …) make the bridge read its state at once.

## On the home network

`rr_link.c`. TCP port 58867; every frame has its length in four bytes before it. The robot also announces its ID and address on UDP port 58866, encrypted with a constant.

- **Some robots the cloud calls `1.0` take only `L01` at home**, so the bridge greets each with an `L01` hello. One that speaks `1.0` ignores it; after 3 s of silence the bridge speaks `1.0`.
- A robot's answer to a hello has four zeros where the checksum would be.
- A ping every 30 s: an L01 robot hangs up after 60 s of silence.
- The robot's address comes from its announcement, from what was saved, or from `get_network_info` through the cloud. An announcement can be forged, so a connected robot is never moved, and only the holder of the local key gets past the hello.
- Lost connections are tried again after 5 s, then ever later up to 60 s.

## Through the cloud

MQTT over TLS, one session for all robots. The user name is `md5hex(u:k)[2:10]`, the password `md5hex(s:k)[16:]`. Requests go to `rr/m/i/<u>/<user>/<duid>`, answers come on `rr/m/o/<u>/<user>/<duid>`. One message may hold several frames.

A request goes over the home network when the robot is connected there, else through the cloud. One that gets no answer at home within 8 s is sent again through the cloud, except for the commands that must not run twice (`rr_method_once`). They go out with QoS 0, so that a command never arrives minutes later.

## Maps

`get_map_v1` answers through the cloud only, and to one asker at a time: while the Roborock app shows the map, the robot says `retry`.

- The request carries `security: {endpoint, nonce}`. The endpoint is six bytes of `md5(k)` in base64; the nonce is the answer's key.
- The answer is one frame of protocol 301, or several of 300 and one of 301 with the same random and time, in any order. The first starts with 24 bytes: endpoint, eight unused, the request's ID (16 bits, little-endian), six unused.
- The rest is AES-128-CBC with the nonce as the key and a zero IV, and inside is a gzip file. The bridge hands that to the page as it is ([http-api.md](http-api.md#map)); `web/src/map.js` unpacks and reads it.
- In the file: `rr`, a header with the map's index and number, then blocks of a type, a header length and a data length. The page reads the dock (1), the image with its room numbers (2), the path (3), the areas being cleaned (6), the target (7), the robot (8), no-go zones (9), virtual walls (10), the rooms being cleaned (11), the mop's no-go zones (12), carpets (17) and the mopped part of the path (18).
- The image has one byte for each 50 mm cell, from the lowest row up: 0 outside, 1 a wall, 255 floor, else a type in the low three bits and the room's number above them.
- Coordinates are millimetres in the same frame that commands take, with 25500 near the middle.

## Commands

The page can send any request but those on the list of refused ones ([http-api.md](http-api.md#everything-else-a-robot-does)). The bridge itself uses these:

| Method | What |
|---|---|
| `get_prop ["get_status"]`, `get_status` | state, battery, errors, dock, suction, water, route, progress |
| `get_consumable`, `reset_consumable` | parts |
| `get_multi_maps_list`, `get_room_mapping`, `load_multi_map` | floors and their rooms |
| `app_start`, `app_pause`, `app_stop`, `app_charge`, `app_spot`, `find_me` | the plain ones |
| `app_segment_clean [{segments, repeat}]`, `resume_segment_clean` | rooms |
| `app_zoned_clean {zones: [{x1, y1, x2, y2, repeat}]}`, `resume_zoned_clean` | areas |
| `app_goto_target [x, y]` | go to a place |
| `app_rc_start`, `app_rc_move`, `app_rc_end` | steering |
| `app_start_collect_dust`, `app_start_wash`, `app_set_dryer_status` and their opposites | dock |
| `set_custom_mode`, `set_water_box_custom_mode`, `set_mop_mode`, `set_clean_motor_mode` | how it cleans |

**Never sent**, by the page, MQTT or anything else: what removes or changes a map, the Wi-Fi, the camera's password, the robot's own firmware or its records (`rr_method_ok`). Those stay in the maker's app.

What "start" or "resume" means depends on what the robot was doing: `in_cleaning` 2 is an area, 3 are rooms, anything else the whole home.

## What a robot can do

`rr_model_read`. A robot says it in four ways, and all four are needed: its model, `featureSet` (a 64-bit number), `newFeatureSet` (a long hex number, bit 0 at its end) and the numbers in `app_get_init_status`. The kind of dock comes with the state (`dock_type`): 1 and 5 empty the dustbin, 2 washes the mop, 3 does both, higher ones also dry it. A model the bridge doesn't know is taken for one of the maker's recent ones.

Suction is 101 to 104, 108 for the strongest and 105 for the gentlest, or off on robots that can mop alone. Water is 200 to 203, 208 on some, or 221 to 250 as a scale of 30. Routes are 300, 301, 303 and 304. 106, 204 and 302 mean "as set for each room", 110, 209 and 306 "the robot decides".

## Schedules

`rr_sched.h`. There are two kinds, and `local_info.featureset` in `app_get_init_status` says which one a robot has:

- **Older:** the robot keeps everything. `get_timer`, `set_timer`, `upd_timer`, `del_timer`.
- **Newer:** the robot keeps a name and whether it is on (`get_server_timer` and the like); time and content are in a record in the cloud, `/user/devices/<duid>/jobs`. The bridge writes the record first, then the robot's part, and takes the record back when the robot refuses.

Changes keep every field the bridge doesn't know.

## The camera

The page and the robot connect to each other with WebRTC. The bridge passes on what they have to tell each other, and no picture goes through it.

1. `check_homesec_password` with the MD5 of the pattern, the dots numbered 1 to 9. A wrong one is never tried again by itself.
2. `start_camera_preview {client_id, quality, password}`. It ends another viewer's session.
3. `get_turn_server`: the maker's relay with a name and a password for it. The robot fetches them when the camera goes on, and answers `{"url": "retry"}` until it has them.
4. `send_sdp_to_robot` with an offer (base64 of the JSON), then the browser's candidates with `send_ice_to_robot`.
5. `get_device_sdp` until there is an answer instead of `retry`, then `get_device_ice` for the robot's candidates until the two are connected.
6. `stop_camera_preview {client_id}`.

**An offer a robot doesn't like gets an `ok`, and then `retry` for ever.** Others saw that with a browser's own offer, which lists every codec, so the page sends a part of it (`vidOffer()` in `robots.js`): sound first and both ways, with Opus and telephone events; the video with one H.264 baseline format, its repeats, `red` and `ulpfec`; no `extmap-allow-mixed` and no candidates. The same happens on some robots when these requests come over the home network. They go through the cloud while there is one (`rr_method_video`), as from the maker's app.

A browser gives a microphone only to pages opened over https, so the page can listen but not talk.
