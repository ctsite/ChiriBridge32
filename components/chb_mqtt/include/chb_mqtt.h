// SPDX-License-Identifier: GPL-3.0-or-later
//
// chb_mqtt: optional MQTT client with Tasmota-style topics and Home
// Assistant discovery (docs/mqtt.md).

#pragma once

#include <stddef.h>

#include "cJSON.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CHB_MQTT_OFF = 0,
    CHB_MQTT_CONNECTING,
    CHB_MQTT_CONNECTED,
    CHB_MQTT_ERROR,
} chb_mqtt_state_t;

// Reads the settings and connects when MQTT is enabled.
esp_err_t chb_mqtt_start(void);

chb_mqtt_state_t chb_mqtt_state(void);
const char *chb_mqtt_state_name(chb_mqtt_state_t s);
const char *chb_mqtt_error(void); // stable code, or NULL

// GET /api/mqtt.
cJSON *chb_mqtt_config_json(void);
// PUT /api/mqtt: saves and reconnects. On a bad field, err gets the code.
esp_err_t chb_mqtt_config_put(const cJSON *body, char *err, size_t err_len);
// services.mqtt in /api/bridge.
cJSON *chb_mqtt_info_json(void);
// The device topic every topic starts from: the one set on the MQTT tab,
// or the default (docs/mqtt.md#topic-names).
void chb_mqtt_topic(char *out, size_t len);

typedef void (*chb_mqtt_listener_t)(void *ctx);
void chb_mqtt_set_listener(chb_mqtt_listener_t cb, void *ctx);

#ifdef __cplusplus
}
#endif
