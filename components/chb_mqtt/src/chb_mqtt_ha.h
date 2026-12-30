// SPDX-License-Identifier: GPL-3.0-or-later
//
// Home Assistant's MQTT discovery: the retained configs that make a device
// of each robot and one of the bridge (docs/mqtt.md#home-assistant). Plain
// C, run by test/host/test_mqtt_rules.c.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cJSON.h"
#include "chb_core.h"

typedef struct {
    const char *id;       // the bridge ID, "7F3A"
    const char *topic;    // the device topic
    const char *version;  // the firmware's
    const char *page;     // "http://chiribridge32-7f3a.local"
    // Takes one config, or NULL to clear the topic, and frees it.
    void (*publish)(const char *topic, cJSON *config);
} mqh_bridge_t;

// The readings that only come with the robot's answers, one bit each: a
// part that wears out, a tank. Kept once seen, so that a restart or a
// reading that fails doesn't remove what Home Assistant already shows.
uint32_t mqh_seen(const chb_vac_t *v);
// Changes when a robot's configs do.
uint32_t mqh_signature(const chb_vac_t *v, uint32_t seen);

// Everything but the routines. What the robot can't do is cleared.
void mqh_robot(const mqh_bridge_t *b, const chb_vac_t *v, uint32_t seen);
void mqh_robot_clear(const mqh_bridge_t *b, const char *slug);

// The button for a routine.
void mqh_routine(const mqh_bridge_t *b, const chb_vac_t *v, const chb_scene_t *routine);
void mqh_routine_clear(const mqh_bridge_t *b, const char *slug, uint32_t id);

void mqh_bridge(const mqh_bridge_t *b);
void mqh_bridge_clear(const mqh_bridge_t *b);
