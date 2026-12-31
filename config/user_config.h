// SPDX-License-Identifier: GPL-3.0-or-later
//
// Build options for ChiriBridge32, Tasmota style.
//
// This file holds every option with the value of the official images.
// Don't edit it for your own build: create config/user_config_override.h
// (git ignores it; start from user_config_override_sample.h) and change
// only what you need there, each option with #undef first:
//
//   #undef  CHB_MATTER
//   #define CHB_MATTER 0
//
// The build reads both files with tools/chb_config.py (it doesn't compile
// them), so they may contain only #define and #undef lines and comments.
// Values are numbers (0 = off, 1 = on) or "strings"; long strings can be
// split into several "parts" "like this". `python3 tools/chb_config.py show`
// prints what a build will use. A changed option takes effect at the next
// build, also in an existing build directory.
//
// Options marked "first boot" only seed the settings of a bridge that has
// none yet (after flashing with erase); they never change saved settings,
// which are edited on the bridge's own pages. Presets put their passwords
// into the image and the build directory: don't share such an image.
//
// The boot log names the options a build changed (never their values).

// ---- Smart home platforms -------------------------------------------------
// HomeKit is always built in; 0 leaves Matter out, to save flash.

#define CHB_MATTER 1

// ---- Web UI languages -----------------------------------------------------
// "" builds in every language of i18n/languages.json. Otherwise list the
// codes from that file, separated by spaces, to make the page smaller:
// each language adds about 6 KB to the flash (Matter above weighs far
// more). The page starts in the browser's language when
// it is built in and falls back to the default: CHB_UI_DEFAULT_LANGUAGE,
// or "" for the registry's default when it is built in, else the first
// one listed. With one language the language button is hidden.

#define CHB_UI_LANGUAGES ""
#define CHB_UI_DEFAULT_LANGUAGE ""

// ---- Firmware updates -----------------------------------------------------
// Where "Check for Updates" looks. The answer must be a release in the
// shape of GitHub's API: only tag_name, body, assets[].name and
// assets[].browser_download_url are read. So the release.json each
// official release carries works (a fork changes the owner/repo part), as
// do a GitHub or Gitea/Forgejo API release URL and a static JSON file on
// any web server. The bridge installs the asset named
// chiribridge32-<version>-<build>.bin, only when it is newer than the
// running version.
//
// In a build with an address of your own, Official Versions Only on the
// bridge's Firmware page starts off, so the bridge installs your images
// whether they are signed or not. Then only https:// vouches for them: a
// URL starting with http:// is allowed (and then http:// images too), but
// nothing checks where those come from. With https:// every download must
// be https.

#define CHB_OTA_URL "https://chiribridge32.ctsite.cc/firmware/release.json"

// The Beta channel: a second address of the same shape. When set, the
// Firmware page offers a choice between Stable (CHB_OTA_URL) and Beta;
// "" offers Stable only. Beta releases must still be newer than the
// running version, so going back to Stable offers nothing until Stable
// passes the installed beta.
#define CHB_OTA_BETA_URL "https://chiribridge32.ctsite.cc/firmware/beta.json"

// A server with a self-signed certificate: the CA certificate (PEM) that
// signed it, or the server's own self-signed certificate, as a file name
// in config/ (or an absolute path). It is used only for the hosts of
// CHB_OTA_URL and CHB_OTA_BETA_URL; other hosts, such as a redirect
// elsewhere, are checked against the usual public certificate
// authorities, as with "".
#define CHB_OTA_CA_FILE ""

// The <build> part of the asset name; "" means the chip (esp32s3).
#define CHB_OTA_BUILD ""

// The name reported to the web installer, which offers an update without
// erase only when it matches its manifest. "" keeps the build's own.
#define CHB_FIRMWARE_NAME ""

// A private key to sign this build's images with, as an absolute path or a
// file in config/: RSA-3072 (the build checks it). "" uses the one in
// keys/ when there is one; without a key the images are unsigned, which is
// all a custom build needs. Bridges take the project's signature and no
// other for an official version (the public key's hash in config/certs/),
// so your own images need Official Versions Only off whether they are
// signed or not.
#define CHB_SIGNING_KEY ""

// ---- Usage statistics -------------------------------------------------------
// Where a bridge posts its small daily report once the person at its
// settings page chose Share: the project's relay, which passes the numbers
// on to Google Analytics (docs/usage-statistics.md, relay/usage/). Nothing
// is sent before that choice. Your own build asks too, and its reports say
// that it is not an official one. Change this to the address of your own
// copy of the relay, or to "" to leave the feature out; whoever publishes
// builds for other people should do one of the two.

#define CHB_USAGE_URL "https://chiribridge32.ctsite.cc/usage/v1"

// ---- MQTT -------------------------------------------------------------------
// A broker with a self-signed certificate: its CA certificate (PEM), as a
// file in config/ or an absolute path. With it, only brokers whose
// certificate that CA signed are accepted, and the certificate must name
// the broker the way the bridge is given it (host name or address). ""
// checks the broker against the usual public certificate authorities when
// "Use TLS" is on.

#define CHB_MQTT_CA_FILE ""

// ---- First-boot presets -----------------------------------------------------
// Wi-Fi: with an SSID, a new bridge joins this network right away, and
// setup continues at http://chiribridge32-xxxx.local on that network. The
// setup hotspot still comes up at once, so a preset that doesn't join can
// be corrected from a phone.

#define CHB_WIFI_SSID ""
#define CHB_WIFI_PASSWORD ""

// MQTT: with a host, a new bridge starts with MQTT on and these settings.
// Port 0 means 1883, or 8883 with TLS.

#define CHB_MQTT_HOST ""
#define CHB_MQTT_PORT 0
#define CHB_MQTT_TLS 0
#define CHB_MQTT_USER ""
#define CHB_MQTT_PASSWORD ""
#define CHB_MQTT_PREFIX ""        // device topic <prefix>_<bridge ID>; "" means chiri

// ---- Setup hotspot ------------------------------------------------------------
// "" leaves the ChiriBridge32-XXXX hotspot open. 8 to 63 characters protect
// it with WPA2; put the password on the bridge's label.

#define CHB_HOTSPOT_PASSWORD ""

// ---- Hardware -----------------------------------------------------------------

#define CHB_BUTTON_GPIO -1        // the reset button; -1: the board's boot button (GPIO 0)
