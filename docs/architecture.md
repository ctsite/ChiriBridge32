# Architecture

ChiriBridge32 is one firmware for the ESP32-S3 (8 MB flash, 8 MB PSRAM): a web page, HomeKit or Matter or neither, MQTT, and the Roborock protocol under all of them.

```
 phone, computer      Apple Home, Matter apps      MQTT broker
       │                        │                       │
    chb_web            chb_homekit │ chb_matter       chb_mqtt
       └────────────────┬───────┴───────────────────────┘
                     chb_core          the robots, the account, commands
                        │
                      chb_rr           frames, connections, the cloud's web API
                 ┌──────┴───────┐
          home network      Roborock's cloud
                 └──── robot ───┘
```

The camera's picture isn't in this drawing: it goes from the robot to the browser without touching the bridge ([roborock-protocol.md](roborock-protocol.md#the-camera)).

## Repository layout

| Path | What |
|---|---|
| `main/` | The boot sequence |
| `components/` | The parts below, each with a README |
| `web/src/` | The page: one HTML file made of these by `tools/build_web.py` |
| `i18n/` | Every text of the page and the website |
| `site/` | The website's styles, scripts and pictures; `tools/build_site.py` puts it together |
| `config/` | Build options and ESP-IDF settings |
| `tools/` | Building, releasing, the simulator, the pretended bridge |
| `test/` | Tests that run on a computer ([testing.md](testing.md)) |

## Components

| Component | What it does |
|---|---|
| `chb_base` | Small things everyone needs: JSON, hashes and ciphers, text, base64, time, restarts and their reasons, the slots for TLS connections |
| `chb_settings` | Settings as JSON documents in NVS |
| `chb_log` | The log the page shows |
| `chb_net` | Wi-Fi, the setup hotspot, mDNS, time, Improv |
| `chb_rr` | The Roborock protocol. Knows nothing of settings, homes or pages |
| `chb_core` | The robots and the account: the only owner of their state |
| `chb_homekit`, `chb_matter` | The smart home platforms, one at a time or none |
| `chb_mqtt` | MQTT and Home Assistant discovery |
| `chb_ota` | Updates, their checks and their self-test |
| `chb_usage` | [Usage statistics](usage-statistics.md): the choice, and one small report a day after a yes |
| `chb_web` | The page, its API and its WebSocket |
| `chb_button` | The board's button: 10 seconds clear the admin password |

## Robots

`chb_core` holds up to six robots. **One task looks after all of them** (`chb_rr`'s link task); everyone else reads copies of a robot's state and leaves wishes.

- **The home network first.** Each robot has a TCP connection of its own. The cloud is used when that fails, and for what only it can do: maps, routines, the newer schedules, the camera's introductions.
- **Reading the state.** Every 5 s while a robot moves, every 30 s while it rests, 10 s with a page open. Through the cloud: 10 s and 60 s. What a robot says by itself makes the bridge read at once.
- **Offline** is a robot without either connection for 20 s.
- **What a robot can do** comes from its model, its feature bits and its dock. The API, HomeKit, Matter, MQTT and the page offer that and nothing else.
- **Commands** pass one place (`chb_core_cmd.c`), whoever sends them. It knows what a command means in the state the robot is in: starting a paused robot goes on, "dock" ends the clean first. Each robot has one queue. An accepted command isn't a done one: everyone shows what the robot reports, not what was asked.
- **Maps** are read only while a page asks for them, every 5 s while the robot moves and every 30 s at rest. The bridge decrypts a map and hands over the file inside it; the page unpacks and draws it.
- **Requests of the page** to a robot (`/rpc`, schedules, floors, records) run on two worker tasks, with six waiting at most.

`chb_core` tells everybody about changes: state, what a robot is, a new map, a refusal, the account. A robot can be added, renamed and removed at any time.

## Data flow of a command

1. The page, HomeKit, Matter or MQTT asks `chb_core` for, say, rooms 3 and 5.
2. `chb_core` checks that the robot can do that now, and answers at once: accepted, or why not.
3. `chb_rr` sends it over the home network, or through the cloud.
4. The robot answers. A refusal goes to everyone as an event, with the robot's words.
5. The next state shows what it does. Platforms and the page follow that.

## Boot sequence

`app_main` in `main/chiribridge32.c`:

1. `chb_log` takes over the log, so that every later line lands in it.
2. `chb_settings` opens NVS. When it can't be read, the bridge starts as a new one, so that the page and flashing stay reachable. The log then says the version, the chip, the number of starts and why it restarted; after a crash also where.
3. `chb_ota` notes whether this image is on trial.
4. First-boot presets of a custom build are saved ([custom-builds.md](custom-builds.md#first-boot-presets)).
5. `chb_net` prepares Wi-Fi; `chb_core` loads the robots.
6. Wi-Fi starts: the saved network, or the setup hotspot beside it. Improv listens on the serial port.
7. `chb_web` starts, then `chb_core` connects to the robots.
8. The chosen platform starts, if one was chosen and it isn't off, and MQTT, if it is on.
9. On an image that is on trial, the self-test starts ([firmware-update.md](firmware-update.md#self-test)).

## Wi-Fi and setup (`chb_net`)

- **During setup the hotspot stays up while the bridge joins the chosen network**, so the page can say how it went. A radio has one channel, so the hotspot moves to the network's and the phone may drop off for a moment; the page survives that.
- **Everything after joining happens on the home network** ([setup-flow.md](setup-flow.md)). `/api/reach` says from which side a request came.
- **Bridge ID:** the last four hex digits of the station's MAC address. It is part of every name: the hotspot `ChiriBridge32-7F3A`, the address `chiribridge32-7f3a.local`, the bridge in Apple Home and Matter.
- **Reconnecting** goes on for good, after 1 s at first and up to every 30 s. The hotspot comes back when the network has been gone for 5 minutes, and goes 5 minutes after it returned.
- **Improv** answers on both of the board's USB ports: UART0 behind a USB-to-serial chip, and the chip's own. The log goes there too.
- **Static IPv4** belongs to one network; joining another drops it.

## Settings (`chb_settings`)

One JSON document for each area, and one for each robot, in NVS. [Its README](../components/chb_settings/README.md) lists them. Components load a document, change their own keys and save it.

**Secrets** are stored but never sent to the page: the Wi-Fi and MQTT passwords, the account's tokens, the robots' local keys, a remembered camera pattern. The admin password is stored as a salted PBKDF2 hash. Tokens, local keys and the pattern (`t_rr`, `t_cam`) stay out of backups. The password of a Roborock account isn't stored at all.

### Compatibility across versions

Settings must survive an update and the way back, which can come long after.

- **Unknown keys are kept.** A version changes its own keys in the parsed document and writes back all others as it found them.
- **Missing keys take their default**, which is how things were before the key existed.
- **Add, never change.** A key keeps its name, type and meaning for good.
- **Platform IDs are never reused:** a robot removed and added again is a new accessory, and an old one never turns into another robot.
- **The partition table is fixed** (`partitions_8mb.csv`): 128 KB for settings, 24 KB for HomeKit's keys, two slots of 3.75 MB. An update can't change it.
- **Tested:** `test/fixtures/settings/<version>/` holds what each version writes. A release that changes a document adds its own.

## Logging (`chb_log`)

ESP-IDF's log goes into a ring of whole lines in PSRAM. Lines are always English. The page gets the last ones, then new ones over the WebSocket. No password, token or key is ever logged, nor the account's e-mail address.

## Flash and memory

- **Flash:** the image with both platforms is about 1.9 MB of a 3.75 MB slot; the page takes about 100 KB of it. Its limit is 128 KB.
- **Internal RAM** is what runs short: Wi-Fi, TLS and every task's stack need it. So whatever is made of many small blocks goes to PSRAM first (cJSON, Matter's data model), and blocks of 4 KB and more go there by themselves.
- **TLS** connections cost up to 28 KB each. Whoever opens one waits for a slot (`chb_tls`).
- **Sockets:** 32 for everyone: 7 for the page, 6 for HomeKit, one for each robot, one for the cloud, one for MQTT.
- **PSRAM is expected.** An image on a board without it starts and shows its page, but large maps don't fit.

How much is free on a board isn't measured yet.

## Security

- **The admin password guards the page.** It can be declined; then everybody on the home network can use it. The setup hotspot is open, so nothing but Wi-Fi is set there, and the password can't be made over it.
- **The page is served over plain http**, as with every bridge in a home: the password and the answers can be read by who listens on the same network.
- **Requests from other websites are refused** ([http-api.md](http-api.md#access-rules)).
- **Only the maker's servers** are sent anything of the account, and only over TLS.
- **Harmful methods are never sent** to a robot, whoever asks ([roborock-protocol.md](roborock-protocol.md#commands)).
- **MQTT:** who may publish to the broker may command the robots ([mqtt.md](mqtt.md)).
- **Firmware** from the network must be signed by the project, unless the owner switches that off ([firmware-update.md](firmware-update.md#official-versions-only)).
