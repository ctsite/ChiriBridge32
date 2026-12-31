# Custom builds

The official image carries both smart home platforms and every language, and updates from this project's releases. A build of your own can change that, Tasmota style: change a few lines in one header file, build, and flash over USB or upload the file on the bridge's Firmware page.

## How it works

- [`config/user_config.h`](../config/user_config.h) lists every option with the value of the official image. Don't edit it.
- Your changes go in `config/user_config_override.h`, which git ignores. Start from [`config/user_config_override_sample.h`](../config/user_config_override_sample.h), and change each option with `#undef` first:

  ```c
  #undef  CHB_MATTER
  #define CHB_MATTER 0
  ```

- The build doesn't compile these files. `tools/chb_config.py` reads them when the build is configured, so they may hold only `#define` and `#undef` lines and comments. Values are numbers or `"strings"`.
- `python3 tools/chb_config.py show` prints what a build will use.
- The boot log names the options a build changed, never their values.

## Options

| Option | Official value | What it does |
|---|---|---|
| `CHB_MATTER` | `1` | `0` leaves Matter out. HomeKit is always in |
| `CHB_UI_LANGUAGES`, `CHB_UI_DEFAULT_LANGUAGE` | `""` | The page's languages, and the one it falls back to |
| `CHB_OTA_URL` | the project's `release.json` | Where the bridge looks for updates ([firmware-update.md](firmware-update.md#release-source)) |
| `CHB_OTA_BETA_URL` | the project's `beta.json` | The Beta channel's; with `""` the Firmware page offers Stable alone. Change it together with `CHB_OTA_URL` |
| `CHB_OTA_CA_FILE` | `""` | The CA certificate of an update server with a certificate of its own |
| `CHB_OTA_BUILD` | `""` | The last part of the file name the bridge looks for; `""` means the chip |
| `CHB_FIRMWARE_NAME` | `""` | The name told to the web installer |
| `CHB_SIGNING_KEY` | `""` | A private key to sign your images with ([below](#signing)) |
| `CHB_USAGE_URL` | the project's relay | Where bridges that share [usage statistics](#usage-statistics) report; `""` leaves them out |
| `CHB_MQTT_CA_FILE` | `""` | The CA certificate of an MQTT broker with a certificate of its own |
| `CHB_WIFI_SSID`, `CHB_WIFI_PASSWORD` | `""` | [First boot](#first-boot-presets): join this network |
| `CHB_MQTT_HOST`, `_PORT`, `_TLS`, `_USER`, `_PASSWORD`, `_PREFIX` | empty | First boot: start with MQTT on |
| `CHB_HOTSPOT_PASSWORD` | `""` | Protects the setup hotspot with WPA2 |
| `CHB_BUTTON_GPIO` | `-1` | The reset button; `-1` means the board's boot button |

Files are named in `config/` or by an absolute path. A private key must not sit in `config/`: git doesn't ignore it there.

## Usage statistics

Builds of your own ask the same question as the project's and report only after a yes, to the project's relay, marked as not official ([usage-statistics.md](usage-statistics.md)). To leave the question, the switch and the reports out, set `CHB_USAGE_URL` to `""`. **If you publish builds for other people**, do that or name a relay of your own (`relay/usage/`), so that their bridges don't report to this project.

## First-boot presets

They fill settings a new bridge doesn't have yet, and never change saved ones. They put passwords into the image and the build directory: don't share either.

## Signing

Your build needs no signature. To install it over the network, open **Settings → Firmware** on the bridge, turn off **Official Versions Only** and upload `build/esp32s3/chiribridge32.bin`.

- A version that doesn't work goes back by itself.
- While your build runs, the Firmware page offers the latest official version, whatever its number.
- With `CHB_SIGNING_KEY`, or a key in `keys/signing_key_rsa3072.pem`, the images are signed with it. On a bridge this changes nothing: Official Versions Only means the project's signature. A fork with releases of its own replaces the hash in `config/certs/`.
