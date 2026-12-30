// SPDX-License-Identifier: GPL-3.0-or-later
//
// Topics, names, payloads and the state of a robot, with nothing of ESP-IDF
// in them: test/host/test_mqtt_rules.c runs them (docs/mqtt.md).

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "chb_core.h"
#include "rr_model.h"

// ---- Topics -----------------------------------------------------------------

// The longest device topic. It is also the client ID and Home Assistant's
// node ID.
#define MQR_TOPIC_MAX 32
// The longest prefix a build option may set.
#define MQR_PREFIX_MAX 16
#define MQR_SLUG_LEN sizeof(((chb_vac_t *)0)->slug)

// 1 to max ASCII letters, digits, '_' or '-': what a topic level and a
// Home Assistant node ID both accept.
bool mqr_name_ok(const char *s, size_t max);

// The stored prefix of the default device topic, or "chiri".
const char *mqr_prefix(const char *stored);

// The device topic: the stored one when valid, else <prefix>_<bridge ID>.
void mqr_topic(const char *stored, const char *prefix, const char *bridge_id, char *out, size_t len);

// Splits a command topic, cmnd/<device topic>/<robot>/<Command>, or
// cmnd/<device topic>/<Command> for the bridge itself, where robot becomes
// "". True when it belongs to this device topic; *cmd then points at the
// command's name inside topic.
bool mqr_split_cmnd(const char *topic, const char *device, char *robot, size_t robot_len, const char **cmd);

// ---- Names ------------------------------------------------------------------

typedef enum { MQR_FAN, MQR_WATER, MQR_ROUTE } mqr_kind_t;

#define MQR_NAME_LEN 32
#define MQR_CODES_MAX 32

// "turbo" for the suction 103, "15" for the water step 235. A code without
// a name is its number. `buf` holds the names that aren't constants.
const char *mqr_code_name(mqr_kind_t kind, uint32_t caps, int code, char buf[MQR_NAME_LEN]);
// The code of a name, in any case, or of a number; -1 for neither.
int mqr_code_from_name(mqr_kind_t kind, const char *name);
// The codes a robot takes, in the order to show them.
int mqr_codes(const rr_model_t *can, mqr_kind_t kind, uint16_t out[MQR_CODES_MAX]);
bool mqr_takes_code(const rr_model_t *can, mqr_kind_t kind, int code);

// "none" for 0, "error_77" for one without a name.
const char *mqr_error_name(int error, char buf[MQR_NAME_LEN]);
const char *mqr_dock_error_name(int error, char buf[MQR_NAME_LEN]);

// The state Home Assistant's vacuum entity knows it by, NULL for unknown.
const char *mqr_ha_state(rr_phase_t phase);

// ---- What a robot is doing ------------------------------------------------------

// tele/<robot>/STATE: only what the robot has and the bridge knows. Parts
// and Tanks are always there, empty before the first reading.
cJSON *mqr_state(const chb_vac_t *v, const chb_rooms_t *rooms);

// What Home Assistant's vacuum entity reads, which takes no template: its
// own state, the suction, and the rooms by number.
cJSON *mqr_ha_vacuum(const chb_vac_t *v, const chb_rooms_t *rooms);

// ---- Payloads ----------------------------------------------------------------------

typedef struct {
    int n;
    uint16_t id[CHB_ROOMS_MAX];
    int repeat; // 0: the robot's own
} mqr_rooms_t;

// Rooms by number or name: "16,Kitchen", ["16", "Kitchen"], or
// {"rooms": [16, "Kitchen"], "repeat": 2}. Returns NULL, or why it was
// refused: "bad_value", "unknown_room".
const char *mqr_rooms_parse(const char *text, const chb_rooms_t *have, mqr_rooms_t *out);

// A routine by its ID or name, among those with a bit of `vacs`; its place
// in the list, or -1.
int mqr_routine_find(const char *text, const chb_scene_t *list, int n, uint8_t vacs);

// A request to pass on: get_status, {"method": "get_status", "params": []},
// or what Home Assistant's send_command makes, {"command": "get_status"}
// with the parameters' own keys beside it. *params is JSON text for
// cJSON_free(), NULL for none.
bool mqr_rpc_parse(const char *text, char *method, size_t method_len, char **params);

// ---- Small helpers --------------------------------------------------------------------

// FNV-1a over more data; begin with MQR_HASH.
#define MQR_HASH 2166136261u
uint32_t mqr_hash(uint32_t h, const void *data, size_t len);
void mqr_lower(char *out, size_t len, const char *in); // ASCII only
