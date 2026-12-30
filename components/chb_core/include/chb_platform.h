// SPDX-License-Identifier: GPL-3.0-or-later
//
// The smart-home platforms (HomeKit, Matter). At most one runs: the one
// chosen in settings, read at boot, or none when it is off. main registers the platforms the image
// carries; the web UI and others reach them only through this interface.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CHB_PAIRINGS_MAX 8

// Chosen in a platform's place: the web page alone, and MQTT if it is on.
#define CHB_PLATFORM_OFF "off"

// One Matter fabric: the ecosystem that commissioned the bridge.
typedef struct {
    uint8_t id;          // fabric index
    uint16_t vendor_id;  // the commissioner's vendor ID
    char label[33];      // the label it gave the fabric; may be empty
} chb_pairing_entry_t;

typedef struct {
    char code[24];       // HomeKit "XXX-XX-XXX", or the Matter manual code "XXXX-XXX-XXXX"
    char setup_uri[48];  // "X-HM://…" or "MT:…"
    bool factory;        // the codes come from the factory data
    bool paired;
    int controllers;     // HomeKit controllers, or Matter ecosystems (chb_matter)
    int n_list;          // Matter lists its fabrics; HomeKit lists none
    chb_pairing_entry_t list[CHB_PAIRINGS_MAX];
} chb_pairing_t;

typedef struct {
    const char *id;      // "homekit", "matter"
    esp_err_t (*start)(void);
    esp_err_t (*pairing)(chb_pairing_t *out);
    int (*controllers)(void);
    // Removes the pairing with an id from the list (ESP_ERR_NOT_FOUND when
    // there is none, ESP_ERR_NOT_SUPPORTED when the platform lists none), or
    // with id -1 every pairing (HomeKit controllers or Matter fabrics), so
    // the bridge can be added again from scratch. *removed is how many went;
    // *restarts is set when the bridge restarts to finish (HomeKit).
    esp_err_t (*unpair)(int id, int *removed, bool *restarts);
} chb_platform_t;

// The robot Matter shows: Apple Home, for one, wants each robot vacuum to
// be a Matter device of its own, and the bridge can be only one. "" while
// none was chosen; the first robot then. A change takes a restart.
void chb_platform_matter_vac(char *id, size_t len);
esp_err_t chb_platform_set_matter_vac(const char *id);

esp_err_t chb_platform_register(const chb_platform_t *platform);
int chb_platform_count(void);
const chb_platform_t *chb_platform_get(int index);
const chb_platform_t *chb_platform_find(const char *id);

// The platform chosen, or the image's only one, which counts as chosen, or
// CHB_PLATFORM_OFF; NULL before there is a choice. A platform that is off
// keeps its pairings for when it is chosen again.
const char *chb_platform_chosen(void);
bool chb_platform_stored(void); // the choice is in the settings, not only implied
esp_err_t chb_platform_choose(const char *id); // NULL clears the choice

// Start the chosen platform; does nothing when one already runs.
// ESP_ERR_NOT_FOUND when none is to run.
esp_err_t chb_platform_start(void);
const chb_platform_t *chb_platform_active(void);

#ifdef __cplusplus
}
#endif
