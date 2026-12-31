# Testing without a robot

`tools/sim/` holds a home with five robots that don't exist, and the cloud they are signed in to. The bridge can be set up against it, clean rooms, draw maps and keep schedules, without an account, a robot or a connection to the maker.

| File | What it is |
|---|---|
| `robot.py` | One robot: takes commands, drives, empties its battery, returns, and gives the answers of a real one |
| `rrmap.py` | Two floors with rooms, walls and a carpet, and the map file robots make of them |
| `cloud.py` | The maker's web API and MQTT broker, and the way to every robot through the cloud and on the home network |
| `selftest.py` | Tests of those three |

All of it is made up: names, keys, IDs, addresses. Nothing here connects to anything; it only listens, on 127.0.0.1 unless told otherwise.

`robot.py` and `rrmap.py` need only Python 3.12. The other two also need the package `cryptography`, which ESP-IDF's Python has; `. tools/env.sh` makes that the `python` in use.

```
python tools/sim/selftest.py              # about 7 seconds
python tools/sim/rrmap.py --out home.gz   # a map file
```

## The bridge in the emulator

```
. tools/env.sh
tools/build.sh emulator
python tools/sim/cloud.py                 # in one terminal
python tools/emulator.py --fresh          # in another; then open http://127.0.0.1:8033
```

Sign in as `someone@example.com` with the code `123456` or the password `simulated`. The emulator's build has the address of the simulated cloud built in (`CONFIG_CHB_TEST_CLOUD`) and uses neither TLS nor the check that the servers are the maker's. It must never go on a board.

From inside QEMU this computer is 10.0.2.2, which is what `--host` says by default and what the cloud hands out as its own address. For a bridge on a real board with such a build, or any other client, give both: `--bind 0.0.0.0 --host <this computer's address>`.

**The bridge's clock.** Signatures and frames carry the time, and the cloud turns down what is off by more than five minutes, as real ones do in some way. In the emulator the bridge gets the time over the internet. Without it, start the cloud with `--clock 0`, and no time is checked.

`test/emulator/e2e.py` goes through all of it by itself: setup and signing in, commands, the map, schedules, the camera's signalling, faults, MQTT with a small broker of its own, HomeKit and Matter, backup, a firmware upload. It needs the bridge and the cloud above running, takes the parts to run as arguments, and starts over with a bridge from `--fresh`.

```
python test/emulator/e2e.py               # all parts, or for example: commands map
```

QEMU has no Wi-Fi, so the emulator's build talks over an Ethernet card that boards don't have, and Matter with it. Its PSRAM is slower to fill and four bits wide, ciphers run without the chip's hardware, and the running image is checked by its signature alone, because QEMU loses code that is mapped a second time. The emulator goes on for good after a crash: a bridge that answers nothing, with QEMU at 200% of a processor, has crashed. Bluetooth, Wi-Fi, the setup hotspot and the button need a board.

## The robots

| Name | Model | What it is for | Home network |
|---|---|---|---|
| `top` | Saros 10 (`a147`) | Everything: camera, water in 30 steps, a dock that empties, washes and dries, two floors, the newer kind of schedules | yes, protocol `L01` |
| `middle` | Q7 Max (`a38`) | Rooms and mopping, a dock that only charges, the newer kind of schedules | only when asked for |
| `old` | S5 (`s5`) | Vacuums, no rooms, one floor, answers in the old shapes, the older kind of schedules | only when asked for |
| `shared` | Q7 Max | Belongs to somebody else, who shares it | only when asked for |
| `washer` | A wet and dry vacuum | Speaks another protocol (`A01`), so the bridge can't use it | – |

Those with schedules have two each. There are four routines: rooms, two steps after another, one for two robots, and one that is turned off.

With `--speed 20` they live twenty times as fast; a clean of all rooms takes forty minutes otherwise.

### Several robots behind one address

The bridge connects to TCP port 58867 of the address a robot reports. All simulated robots are on the same computer, so all would need the same port of the same address. By default only `top` is on the home network. The others report an address of the kind reserved for documentation (192.0.2.x), where nobody answers, and are reached through the cloud, which needs testing as well.

More of them can share the port:

```
python tools/sim/cloud.py --local top --local middle --protocol middle=L01
```

A connection doesn't say which robot it is for, but the first request does: only one robot's key opens it. The greeting before that comes in one version, so robots on one port must speak the same one. That is why the second needs `--protocol` here. Faults that concern connecting then concern all robots on that port.

With addresses of its own for each robot nothing is shared: `--local middle:58867:<address>`. That takes addresses this computer really has. On macOS, 127.0.0.2 and up must be added first (`sudo ifconfig lo0 alias 127.0.0.2`), and the emulated bridge can't reach them. QEMU could give each robot an address in its own network with `guestfwd` in the `-nic` option; nobody has tried that here.

## Options

| Option | Default | |
|---|---|---|
| `--bind` | 127.0.0.1 | The address to listen on |
| `--host` | 10.0.2.2 | This computer's address as the bridge sees it |
| `--http-port`, `--mqtt-port`, `--control-port`, `--local-port` | 18080, 18883, 18081, 58867 | 0 takes a free one |
| `--public-http-port`, `--public-mqtt-port` | the same | When something between them and the bridge changes the ports |
| `--local NAME[:PORT[:ADDRESS]]` | `top` | A robot on the home network; again for more, `none` for none |
| `--robot-address` | `--host` | The address those robots report |
| `--protocol NAME=1.0` or `=L01` | `top` L01, others 1.0 | What the robot speaks on the home network |
| `--speed` | 1 | |
| `--map-part BYTES` | 0 | Send maps in parts of this size; 0 in one |
| `--announce HOST[:PORT]` | – | Send the UDP packets by which robots announce themselves, every 5 seconds, to port 58866 |
| `--announce-l01` | – | `L01` robots encrypt theirs differently (see below: unconfirmed) |
| `--clock SECONDS` | 300 | How far off a time may be; 0 for any |
| `--email`, `--code`, `--password`, `--pin` | someone@example.com, 123456, simulated, 1234 | The PIN is the camera's |
| `--old-suction` | – | `old` has the suction codes of its first firmware (38, 60, 75, 100) |
| `--fault NAME[=VALUE][:ROBOT]` | – | A fault from the start, again for more |
| `--verbose` | – | Log every request to a robot, with its answer |

## Finding mistakes

The simulated cloud is there to find mistakes in the bridge, so it doesn't let any pass. It checks signatures over path and body, that no nonce comes twice, tokens, times, the device ID across the steps of signing in, checksums, lengths, encryption, that a frame isn't a repeated one, topics, and the order on the home network. What it turns down it logs as `REJECTED` with the reason, and keeps:

```
curl http://127.0.0.1:18081/rejected
curl 'http://127.0.0.1:18081/rejected?clear=1'
```

After a test without faults this list should be empty.

### The control port

| | |
|---|---|
| `/state` | The robots, their faults, who is connected |
| `/fault?map_retry=2&robot=top` | Turns a fault on or off; without `robot`, for all of them |
| `/faults` | All there are |
| `/rejected` | What was turned down, and why |
| `/reports` | The [usage statistics](usage-statistics.md) that came. The simulated cloud is their relay, too, and refuses one that names a robot |
| `/call?robot=top&method=app_start&params=[]` | A command that doesn't come from the bridge, as from the maker's app |
| `/map?robot=top` | The map file |
| `/expire` | Ends the sign-in: old tokens and connections are refused, signing in again works |
| `/drop` | Ends the MQTT connections |
| `/speed?speed=100` | |

They are all GET requests, so that the address bar will do. In a shell the address needs quotes, and `[]` is `%5B%5D`.

### Faults

A fault is `on`, `off`, or a number: it strikes that many times and is gone.

| Of the cloud | |
|---|---|
| `code_wrong`, `too_many`, `no_account`, `terms`, `other_region` | Signing in fails with 2018, 9002, 2008, 3006, 3030 |
| `rest_down`, `rest_silent` | The web API answers HTTP 503, or nothing |
| `home_fails`, `routine_fails` | The list of robots, or running a routine, fails |
| `job_list`, `job_create`, `job_update`, `job_delete` | That call for a schedule's record fails |
| `job_lost` | The record is written, but the connection ends without an answer |
| `mqtt_refuse`, `mqtt_deaf` | The broker refuses to sign in, or to subscribe |

| Of a robot | |
|---|---|
| `offline` | It is off, and the cloud says so |
| `local_silent`, `local_closed`, `cloud_silent` | No answer on the home network; it hangs up there; no answer through the cloud |
| `map_retry` | A map request is answered with `retry` |
| `map_lost`, `map_shuffled`, `map_foreign` | A part is missing; they come out of order; another app's map comes in between (with `--map-part`) |
| `garbled`, `locked` | A wrong checksum; "action locked" |
| `slow` | Seconds until it answers |
| `error`, `dock_error`, `battery` | The code, or the percentage |
| `clean_water`, `dirty_water`, `dust_bag`, `fluid` | 1: the dock complains |

Some examples:

- **A schedule saved by half.** `/fault?job_create=1`, then make a schedule for `top`. The robot has taken it and the cloud hasn't; the bridge must take it back from the robot. `/state` shows both numbers, `schedules` and `records`.
- **From the home network to the cloud and back.** `/fault?local_silent=on&robot=top`, later `off`.
- **An expired sign-in.** `/expire`. The bridge must ask to sign in again, and keep its robots.

## A bridge on a board

What the emulator doesn't have, Wi-Fi, Bluetooth and a real power supply, shows only on a board, and some of it only after hours. `test/board/soak.py` watches a bridge and says at the end what went wrong: a restart, low voltage, memory that keeps shrinking, requests without an answer.

```
python3 test/board/soak.py http://192.0.2.42 --hours 8 --out /tmp/soak
python3 test/board/soak.py http://192.0.2.42 --hours 1 --load heavy --out /tmp/busy
```

It only reads, so it can watch any bridge. `--load heavy` keeps more visitors coming than the bridge has connections for, and some of them leave in the middle; a few lost requests are normal there.

`test/board/restarts.py` restarts a bridge over and over: plainly, by changing between HomeKit, Matter and off, and by installing an image. After every start it looks at the reason, the memory, the robots, the cloud, the pairing codes and the slot, and it stops at the first thing that isn't right. `--stay` also keeps HomeKit and Matter busy for so many minutes each.

```
python3 test/board/restarts.py http://192.0.2.42 --out /tmp/restarts --restarts 10 --platforms 5 --stay 12
python3 test/board/restarts.py http://192.0.2.42 --out /tmp/uploads --uploads 5 --image "$CHB_BUILD_ROOT/esp32s3/chiribridge32.bin"
```

It gives no robot a command, waits while somebody watches a live video, and leaves the bridge with the platform it had. The image has to be one for boards, not the emulator's: the bridge can't tell them apart, and the emulator's trusts any server.

## The page without a bridge

`tools/mock_server.py` is a pretended bridge for work on the web page. It answers all of [http-api.md](http-api.md) with the robots of `robot.py`, without the cloud, the firmware or the emulator, and needs only Python.

```
python3 tools/mock_server.py --scenario mode=normal,admin=declined,vac=cleaning
```

Open http://127.0.0.1:8080, which counts as the home network, or http://localhost:8080, which counts as the setup hotspot. The page is built again when it is loaded after a change in `web/src` or `i18n`.

Scenarios say how things are and how actions end: the first robot stuck, the map in use by the app, a sign-in that is turned down, an update to install. `--help` lists them. They can be changed while it runs, with `http://127.0.0.1:8080/api/mock?vac=stuck` for example, and `/api/mock/reset` starts over. `speed=60` makes a clean take about a minute; `speed=0` holds everything still, for screenshots.

It follows the document, not the firmware's code. What the page does with the real one is for the emulator to show.

### Testing the page

```
node test/web/test_page.mjs               # all, or for example: rooms map
node test/web/test_page.mjs screens --shots /tmp/shots
```

It opens the page in Chrome without a window, against pretended bridges it starts itself, and uses it as a person would: rooms, zones, schedules, the camera's pattern, setup, an update, commands the robot turns down. `phone` pretends to be the browsers of phones and tablets, one after another, for [Add to Home Screen](settings-page.md#add-to-home-screen). `screens` opens every page in both languages, dark and light, 320 to 1100 pixels wide, and looks for text that overflows or is missing, touch targets that are too small, and script errors. It needs Node 22 and Chrome, and no packages.

`tools/site_pictures.mjs` takes the website's pictures the same way.

### The website

`node test/web/test_site.mjs` builds it before the first release, with a beta and with a release, and looks at every page in both languages, light and dark, at five widths: that everything fits and can be read, that no link leads nowhere, and what the installer offers. `test/tools/test_pages.py` tests which version is on which channel.

## The website's demo

The website lets visitors try the page: `demo/` is the bridge's own page with a made-up bridge and home behind it, all in the visitor's browser. `tools/build_demo.py` puts it together as part of `tools/build_site.py`. What bridge and robots say at the start comes from the pretended bridge and the simulated robots above; `site/assets/demo.js` answers from there on, and drives the robots ten times as fast as real ones. Signing in, passwords, live video, backups and new firmware are left out, and the page says so when somebody tries.

```
node test/web/test_demo.mjs               # under a minute, or for example: walk off
node test/web/test_page.mjs               # after a change to the page, both
```

It collects every request the page can make from the page's source and fails when the demo doesn't know one. So a new request needs a line in `ROUTES` of `demo.js`.

## How far to trust it

The answers have the shapes that public clients of these robots work with, above all [python-roborock](https://github.com/Python-roborock/python-roborock), and for the camera [go2rtc](https://github.com/AlexxIT/go2rtc). The map file was checked with a reader written for real robots' maps. The frames, signatures and ciphers are tested against values from an independent implementation. A real account and two real robots have worked with the bridge since, but only what was tried there is certain, and a simulated robot can't prove how a real one behaves. These points are the least certain:

- **How strict a real cloud is.** The five minutes for clocks and for sign-in codes, a code that is good for once, and which mistakes are answered with which error.
- **Refusals.** That a robot doesn't start under 20 % battery, that a clean under way isn't replaced by another one, one viewer at a time for the camera, and the wording of those errors.
- **Remote control.** The fields of `app_rc_move`, state 7 while it lasts, and that it ends after a minute of silence.
- **Answers few clients read.** `get_led_status`, `get_carpet_mode`, `get_serial_number`.
- **Newer blocks of the map file.** The carpet (17) and the mopped path (18): their headers, and the order of the blocks.
- **Settings that don't go together**, such as mopping without water. Here the last one set wins and the others follow.
- **What counts as cleaned.** A second round adds no area. A spot isn't in the history, and reports no clean under way.
- **One-time schedules** turn themselves off here once they ran.
- **How `L01` robots announce themselves** on the home network. `--announce-l01` is a guess.
- **Times and speeds** are only plausible: 0.12 m/s while cleaning, nearly three hours of battery, three hours of drying.

The video of the camera doesn't work: signalling goes as far as an answer and candidates, but there is nobody at the other end.
