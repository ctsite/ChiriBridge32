# chb_mqtt

Optional MQTT client with Tasmota-style topics (`cmnd/`, `stat/`, `tele/`, LWT) and Home Assistant discovery: the state of each robot, its commands, rooms, routines, and requests passed on as they are.

| File | What |
|---|---|
| `src/chb_mqtt.c` | settings, the connection, the task that publishes and runs commands, and the one that waits for the robots' answers to `Rpc` |
| `src/chb_mqtt_rules.c` | topics, names of codes and errors, the state as JSON, payloads. Nothing of ESP-IDF in it |
| `src/chb_mqtt_ha.c` | the discovery configs. Nothing of ESP-IDF in it |

The last two are tested on the host: `make -C test/host test_mqtt_rules`. With `CHB_DUMP=1` the test also prints every config it makes, to be checked against Home Assistant's own schemas.

Everything about the robots comes from `chb_core.h`. A TLS connection keeps one of the slots of `chb_tls.h` while the client runs.

Depends on: `chb_base`, `chb_core`, `chb_net`, `chb_rr` (names only), `chb_settings`.

Spec: [mqtt.md](../../docs/mqtt.md)
