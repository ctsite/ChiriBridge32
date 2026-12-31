// SPDX-License-Identifier: GPL-3.0-or-later
//
// Copy this file to config/user_config_override.h (git ignores that name)
// and keep only the lines you need. Every option you change must be
// #undef'd first. The options and their meaning are in user_config.h;
// `python3 tools/chb_config.py show` prints what the next build will use.
//
// The examples below are commented out; remove the // in front of a pair
// to use it.

// HomeKit only, no Matter:
//
// #undef  CHB_MATTER
// #define CHB_MATTER 0

// Fewer web UI languages: list language codes from i18n/languages.json,
// separated by spaces. The first one is also the fallback here.
//
// #undef  CHB_UI_LANGUAGES
// #define CHB_UI_LANGUAGES "<code> <code>"

// Updates from your own server, with its own CA certificate in config/:
//
// #undef  CHB_OTA_URL
// #define CHB_OTA_URL "https://updates.example.net/chiribridge32/latest.json"
// #undef  CHB_OTA_BETA_URL
// #define CHB_OTA_BETA_URL "https://updates.example.net/chiribridge32/beta.json"
// #undef  CHB_OTA_CA_FILE
// #define CHB_OTA_CA_FILE "my_ca.pem"

// Sign the images with a key of your own. Custom builds don't need one: it
// is for forks that replace the public keys in config/certs/ too.
//
// #undef  CHB_SIGNING_KEY
// #define CHB_SIGNING_KEY "/path/to/my_signing_key.pem"

// Usage statistics to a relay of your own, or "" to leave them out:
//
// #undef  CHB_USAGE_URL
// #define CHB_USAGE_URL "https://usage.example.net/usage/v1"

// Skip the setup hotspot: join this network on first boot.
//
// #undef  CHB_WIFI_SSID
// #define CHB_WIFI_SSID "my network"
// #undef  CHB_WIFI_PASSWORD
// #define CHB_WIFI_PASSWORD "my password"

// Start with MQTT on, against a broker with a self-signed certificate:
//
// #undef  CHB_MQTT_HOST
// #define CHB_MQTT_HOST "broker.lan"
// #undef  CHB_MQTT_TLS
// #define CHB_MQTT_TLS 1
// #undef  CHB_MQTT_CA_FILE
// #define CHB_MQTT_CA_FILE "broker_ca.pem"

// A password on the setup hotspot:
//
// #undef  CHB_HOTSPOT_PASSWORD
// #define CHB_HOTSPOT_PASSWORD "at least 8 characters"
