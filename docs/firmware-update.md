# Firmware install and updates

The Firmware page installs updates from the internet or a `.bin` file from the computer. Three promises shape it:

1. **Only firmware signed by the ChiriBridge32 project is installed over the network, unless the owner says otherwise.** The switch [Official Versions Only](#official-versions-only) is on until somebody turns it off. A refused image leaves the running version untouched.
2. **A bad update undoes itself.** A version that can't reach Wi-Fi or the robots goes back to the one before it.
3. **Nothing installs by itself.** The bridge looks for a new version once a day and says that there is one.

Flashing over USB stays open (see the [licence note](#licence-note-gpl-30)).

## Mechanism

- **Two app slots**, `ota_0` and `ota_1`, and `otadata`. A new image goes into the slot that isn't running.
- **The signature is checked before the slots change**, by the bridge's own code (`chb_ota_slot.c`), against the project's public key, for the reasons [below](#official-versions-only). The format is ESP-IDF's (`CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT`, RSA-3072).
- **Whole images only:** each carries its SHA-256 (`damaged`).
- **The right image:** another product's, another chip's or another flash size's is refused before anything is written (`not_firmware`, `wrong_chip`, `wrong_build`).
- **Newer only, from the internet** (`not_newer`). An uploaded file may be any version.
- **Downloads** use ESP-IDF's list of certificate authorities and stream into the slot, so an image never has to fit in memory.

### Self-test

A new image starts on trial and is kept once, within 5 minutes,

1. Wi-Fi has an address, and
2. one of the robots that answered on the home network before the update answers again. When none did, Wi-Fi is enough. A robot known only through the cloud isn't waited for: an outage there can't undo an update.

Otherwise, or after a crash or a reset before that, the version before it starts again. The bridge notes the robots right before it restarts into the new image.

### The daily look

The first comes 5 to 15 minutes after a start, at random, then one a day. It waits while an update runs or memory is short. It asks for the same file as the Firmware page, says `ChiriBridge32` as its name and nothing else about the bridge or the home. A green dot on Settings and "Version X is available" on its Firmware row show what it found.

## Official Versions Only

A switch on the Firmware page, on from the start. On, the bridge installs only what the project signed. Off, it also installs what people built themselves. Uploads and downloads follow the same rules:

| The image | On | Off |
|---|---|---|
| Signed by the project | installed | installed |
| Unsigned | refused (`unsigned`) | installed |
| Signed with another key, or changed after signing | refused (`bad_signature`) | installed |
| Damaged, or not complete | refused | refused |
| For another product, chip or flash size | refused | refused |

- **Off only drops the question who made it.** A version that doesn't work still goes back.
- **Only the project's key counts**, whoever signed the running build. Its hash is in the source, `config/certs/signing_key_rsa3072_digest.bin`.
- **A build with an update server of its own starts with it off** (`CHB_OTA_URL` changed). Only a choice that differs from the build's own start is stored.
- **Whoever can open the page can change it.** The admin password is what guards it.

ESP-IDF's update functions can't do this: they compare with the key of the running image, never go back to an unsigned one, and stop an unsigned image at its start. So the bridge inspects the slot and writes `otadata` itself, and leaves out the check at the start (`--wrap=esp_secure_boot_init_checks`), which does nothing else while secure boot is off. Look at these again with every ESP-IDF update.

### Going back to an official version

While an image runs that the project didn't sign, the Firmware page offers the latest official version, whatever its number, and takes only a signed one for it.

## Release source

Two small files on the project's website, built in as `CHB_OTA_URL` and `CHB_OTA_BETA_URL`:

| Channel | Address |
|---|---|
| Stable | <https://chiribridge32.ctsite.cc/firmware/release.json> |
| Beta | <https://chiribridge32.ctsite.cc/firmware/beta.json> |

- They have the shape of GitHub's release JSON, cut to what the bridge reads: `tag_name`, `name`, `body` (the notes, its `- ` lines) and `assets` with `name`, `browser_download_url` and `size`.
- A bridge looks for its own file only, `chiribridge32-<version>-esp32s3.bin`, by its whole name.
- The images are beside them, in `firmware/<version>/`: copies of the files of the [releases at GitHub](https://github.com/ctsite/ChiriBridge32/releases). The website is GitHub Pages, with Cloudflare in front.
- A bridge keeps the address it was built with, so it has to go on answering.

### Channels

The Firmware page offers Stable and Beta. The choice is kept, and the daily look follows it.

- `beta.json` is the newest beta while that is newer than the latest release, and the latest release otherwise. So a bridge on a beta is offered the release that follows it.
- Both follow the same rules: signed by the project unless that is switched off, and newer than what runs. Going back from Beta to Stable therefore offers nothing until a release is newer than the beta.
- A build with `CHB_OTA_BETA_URL` set to `""` offers Stable alone.

## Release files

| File | Contents |
|---|---|
| `chiribridge32-<version>-esp32s3.bin` | The signed app. Updates install it |
| `…-bootloader.bin`, `…-partition-table.bin`, `…-ota-data-initial.bin` | The other parts of a first install |
| `…-flasher-args.json` | Where each part goes |
| `…-factory.bin` | All parts in one image for `0x0`. It erases the settings; the Firmware page refuses it by its name |
| `SHA256SUMS` | Checksums of all of them |

### Making a release

1. `version.txt` says the version, `0.4.0` or `0.4.0-beta.1`. Commit and push it.
2. `git tag -a <version>` with the notes as its message, one line starting with `- ` for each thing that changed: the bridge shows those lines. Push the tag.

The tag starts `.github/workflows/release.yml`. It builds the image, signs it and publishes the release, a beta as a pre-release. It refuses when the tag isn't what `version.txt` says, when there are no notes, and when the key isn't the one whose hash is in `config/certs/`. `.github/workflows/pages.yml` follows by itself: `tools/pages.py` fetches the latest release and the newest beta, compares them with their `SHA256SUMS`, and builds the [website](#first-install-from-the-browser) with them. A version is never made twice: a rebuild is another image.

A release at GitHub also has `symbols-<version>-esp32s3.elf.gz`, which turns the addresses of a crash into source lines, and its own `release.json`, whose addresses are GitHub's.

What it needs, once: the repository's secret `CHB_SIGNING_KEY_RSA3072` with the text of the key, and Pages with *GitHub Actions* as its source. A fork has a key of its own, and its hash in `config/certs/`.

## Signing keys

- `keys/signing_key_rsa3072.pem` is ignored by git. It lives in the maintainer's own copies and in the repository's secrets, which only the release workflow reads. **Lose it, and bridges take updates over the network only after somebody has switched off Official Versions Only.** It never changes: bridges in use would refuse every later release.
- **No key is ever made up.** Without one, images are unsigned, and `tools/build.sh` says so.

## First install from the browser

<https://chiribridge32.ctsite.cc/install/>, in Chrome or Edge on a computer, over USB. It writes the latest release, or the newest beta while there is none, with [ESP Web Tools](https://github.com/esphome/esp-web-tools), then asks for the Wi-Fi network over Improv ([setup-flow.md](setup-flow.md#wi-fi-from-the-installer)).

`tools/build_site.py` puts the site together from `i18n/site.json` and `site/`, with [a demo of the page](testing.md#the-websites-demo). `.github/workflows/pages.yml` does it after every release and when `main` gets a change to the site. No firmware is built there, and the signing key never gets there.

To try a change on this computer (the installer works on `localhost`, too):

```sh
tools/pages.py --repo ctsite/ChiriBridge32 --out /tmp/chb-site      # with GitHub's command line tool
tools/build_site.py --out /tmp/chb-site --serve
```

`tools/site_pictures.mjs` takes the site's pictures of the page, and the one a link to it shows elsewhere.

## Licence note (GPL-3.0)

GPL-3.0 asks that people who get the firmware on a device can install changed versions of it. The signature is checked for updates over the network only, and the owner can switch that off. Secure boot and flash encryption stay off, so anyone can flash their own build over USB.
