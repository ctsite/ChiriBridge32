# ChiriBridge32

[![A floor plan with a robot vacuum taking the dust off room by room](site/assets/og-en.png)](https://chiribridge32.ctsite.cc/)

[Website](https://chiribridge32.ctsite.cc/) | [中文網站](https://chiribridge32.ctsite.cc/zh-TW/) | [Try the demo](https://chiribridge32.ctsite.cc/demo/) | [Install](https://chiribridge32.ctsite.cc/install/)

A bridge for Roborock robot vacuums on an ESP32-S3. It has a page of its own with a live map, commands and the camera, and it brings the robots to Apple Home or Matter and to MQTT with Home Assistant. No app, no computer that has to stay on. *Chiri* (塵) is Japanese for dust.

- **Live map:** rooms, the path, the robot, no-go zones. Tap rooms or draw areas to clean them, or send the robot to a place.
- **Everything the robot can do:** suction, water and route, settings for each room, floors, routines, schedules, the dock, parts, history, volume, child lock, do not disturb, steering by hand.
- **Live video** of models with a camera, straight from the robot to the browser.
- **HomeKit:** every robot, with switches and sensors of your choice. **Matter:** one robot, as a real robot vacuum with rooms. One of the two at a time, or neither: the page does everything by itself.
- **MQTT** with Home Assistant discovery.
- Commands go over the home network where the robot allows it, and through Roborock's cloud otherwise. Maps and video introductions always need the cloud.
- Up to six robots. English and Traditional Chinese.

It works with robots of Roborock's protocol 1.0, which is most vacuums up to 2025. The Q7 and Q10 series of 2025, washers and wet and dry cleaners speak another one and aren't supported yet.

The project grew out of the Homebridge plugin [homebridge-roborock-vacuum](https://github.com/tasict/homebridge-roborock-vacuum), where most models have been used with the same protocol. How the bridge itself is tested is in [docs/testing.md](docs/testing.md).

## What you need

- An ESP32-S3 board with 8 MB flash or more and 8 MB PSRAM (sold as N8R8 or N16R8)
- A Roborock account with the robots in it (not Mi Home)
- A 2.4 GHz Wi-Fi network

## Install

Open <https://chiribridge32.ctsite.cc/install/> in Chrome or Edge on a computer, plug the board in over USB, and follow the page. Then go on at the bridge's own address ([docs/setup-flow.md](docs/setup-flow.md)). Later versions install from the bridge's page, on a Stable and a Beta channel.

## Build

`tools/setup_sdks.sh` installs ESP-IDF v6.0.2, esp-matter and esp-homekit-sdk into `$CHB_SDK_DIR` (`~/esp` by default), once:

```sh
tools/setup_sdks.sh
. tools/env.sh
CHB_BUILD_ROOT=~/esp/build/chiribridge32 tools/build.sh esp32s3
```

Keep the build directory off network drives. Without the project's key the image is unsigned, which is all a build of your own needs ([docs/custom-builds.md](docs/custom-builds.md)).

## Test

```sh
make -C test/host                       # the rules, on this computer
python3 tools/sim/selftest.py           # the simulated robots and cloud
node test/web/test_page.mjs             # the page, in Chrome
node test/web/test_site.mjs             # the website
node test/web/test_demo.mjs             # its demo of the page
python3 tools/i18n.py check             # its texts
python3 tools/mock_server.py            # a pretended bridge, to look at the page
```

## Documentation

[docs/](docs/README.md)

## Support

ChiriBridge32 is free and open source. To help test more robots, you can [buy me a boba](https://tasict.bobaboba.me) by card without a PayPal account, or [tip with PayPal](https://paypal.me/tasict).

## Related projects

By the same author, free and open source too:

- [KazeBridge32](https://kazebridge32.ctsite.cc/): HomeKit or Matter for Wi-Fi air conditioners and Dyson fans
- [NamiBridge32](https://namibridge32.ctsite.cc/): a whole Zigbee home on a Sonoff Zigbee Bridge Pro, with no server
- [ZigRouter](https://zigrouter.ctsite.cc/): a Zigbee router from a Sonoff ZBBridge

## Licence

GPL-3.0-or-later ([LICENSE](LICENSE)). The Roborock protocol was learned from the projects named in [docs/roborock-protocol.md](docs/roborock-protocol.md). ChiriBridge32 isn't made, checked or supported by Roborock, Apple or the Connectivity Standards Alliance; their names belong to them.
