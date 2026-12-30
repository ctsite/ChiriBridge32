# chb_settings

Settings stored in NVS as JSON documents: Wi-Fi network (`net`), setup progress (`setup`), platform choice and ID counters (`plat`), UI language and time zone (`ui`), admin password hash (`admin`), MQTT (`mqtt`), the update channel (`ota`), one document per robot (`u00`, `u01`…), the Roborock account (`a_rr`) and its keys (`t_rr`), camera patterns (`t_cam`), and the names given to tiles in the Home app (`hk_names`). Callers load a document, edit the parsed tree, and save it. Keys this version doesn't know are kept when saving, so settings survive upgrades and downgrades. It also builds and restores the settings backup, which leaves the `t_` documents out. Secrets are write-only towards the API. It keeps the system records too (start count, restart reason, restarts by cause), outside the settings and backups. The pairing codes, which HomeKit and Matter make on first use, live in the separate `fctry` partition, which settings resets and restores never touch.

Depends on: no other project component (ESP-IDF's NVS and cJSON).

Spec: [architecture.md](../../docs/architecture.md#settings-chb_settings), [compatibility](../../docs/architecture.md#compatibility-across-versions), [settings backup](../../docs/settings-page.md#settings-backup)
