// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a robot can do and what it is doing, read from its model, its
// feature bits, its dock and get_status. Plain C, tested on the host.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

// ---- What it can do ------------------------------------------------------

#define RR_CAPS(X)                                                                                  \
    X(ROOMS, "rooms")           /* cleans chosen rooms */                                           \
    X(MOP, "mop")               /* sets the water itself */                                         \
    X(MOP_ONLY, "mop_only")     /* mops without vacuuming */                                        \
    X(ROUTE, "route")           /* mops along chosen routes */                                      \
    X(CUSTOM, "custom")         /* keeps settings for each room */                                  \
    X(SMART, "smart")           /* chooses everything itself */                                     \
    X(SLIDER, "slider")         /* water in 30 steps, 221-250 */                                    \
    X(SEQUENCE, "sequence")     /* vacuums first, then mops */                                      \
    X(CAMERA, "camera")         /* live video */                                                    \
    X(DUST, "dust")             /* its dock empties the dustbin */                                  \
    X(WASH, "wash")             /* its dock washes the mop */                                       \
    X(DRY, "dry")               /* its dock dries the mop */                                        \
    X(CARPET, "carpet")         /* more suction on carpet */                                        \
    X(CHILD_LOCK, "child_lock")                                                                     \
    X(LED, "led")                                                                                   \
    X(FLOW_LED, "flow_led")                                                                         \
    X(COLLISION, "collision")   /* touches furniture less */                                        \
    X(VALLEY, "valley")         /* charges when power is cheap */                                   \
    X(PROGRESS, "progress")     /* reports how much is done */                                      \
    X(SUPER_WASH, "super_wash") /* one more strength of washing */                                  \
    X(SMART_WASH, "smart_wash") /* chooses the strength itself */                                   \
    X(REMOTE, "remote")

typedef enum {
#define X(id, name) RR_CAP_IX_##id,
    RR_CAPS(X)
#undef X
    RR_CAP_COUNT
} rr_cap_ix_t;

enum {
#define X(id, name) RR_CAP_##id = 1u << RR_CAP_IX_##id,
    RR_CAPS(X)
#undef X
};

const char *rr_cap_name(rr_cap_ix_t i);

#define RR_CODES_MAX 12
#define RR_FEATURE_IDS_MAX 24

typedef struct {
    uint32_t caps;
    // The codes the robot takes, in the order to show them.
    uint8_t n_fan, n_water, n_route;
    uint16_t fan[RR_CODES_MAX], water[RR_CODES_MAX], route[RR_CODES_MAX];
} rr_model_t;

typedef struct {
    const char *model;    // "roborock.vacuum.a27"
    uint64_t features;    // new_feature_info, or the account's featureSet
    const char *more;     // new_feature_info_str: a hex number, any length
    const uint16_t *ids;  // feature_info
    int n_ids;
    int dock;             // dock_type, -1 before it is known
} rr_features_t;

void rr_model_read(const rr_features_t *f, rr_model_t *out);

// "S7 MaxV" of a model number, or NULL.
const char *rr_model_name(const char *model);

// ---- How it cleans ----------------------------------------------------------

typedef enum { RR_VACUUM, RR_VACUUM_MOP, RR_MOP, RR_CUSTOM, RR_SMART, RR_MODES, RR_MODE_UNKNOWN = RR_MODES } rr_mode_t;
const char *rr_mode_name(rr_mode_t m); // "vacuum", "vacuum_mop", "mop", "custom", "smart", ""
rr_mode_t rr_mode_from_name(const char *name);
bool rr_mode_has(const rr_model_t *m, rr_mode_t mode);
rr_mode_t rr_mode_of(const rr_model_t *m, int fan, int water, int route);
// The codes that select a mode, keeping what fits of the current ones.
void rr_mode_codes(const rr_model_t *m, rr_mode_t mode, int *fan, int *water, int *route);

// Suction as a share of 100 for sliders, and back; -1 for the settings
// that are no strength (off, custom, smart).
int rr_fan_percent(const rr_model_t *m, int fan);
int rr_fan_from_percent(const rr_model_t *m, int percent);

// ---- What it is doing ----------------------------------------------------------

typedef enum {
    RR_OFFLINE,   // it doesn't answer
    RR_IDLE,      // away from the dock, doing nothing
    RR_CLEANING,
    RR_PAUSED,
    RR_RETURNING,
    RR_CHARGING,  // on the dock
    RR_CHARGED,
    RR_EMPTYING,  // the dock at work: the dustbin,
    RR_WASHING,   // the mop,
    RR_DRYING,    // or the mop after washing
    RR_MAPPING,
    RR_GOING,     // to a point on the map
    RR_DRIVEN,    // by remote control
    RR_BUSY,      // anything else: starting, updating, on patrol
    RR_ERROR,
    RR_PHASES
} rr_phase_t;
const char *rr_phase_name(rr_phase_t p); // "offline", "idle", "cleaning" ...
bool rr_phase_docked(rr_phase_t p);

typedef enum { RR_TANK_UNKNOWN, RR_TANK_OK, RR_TANK_CHECK } rr_tank_t; // missing, empty or full: look at it

typedef struct {
    rr_phase_t phase;
    int state;            // as the robot says it
    int battery;          // percent, -1 unknown
    int error, dock_error; // 0: none
    int fan, water, route; // codes, -1 unknown
    int cleaning;         // 0 none, 1 everything, 2 zones, 3 rooms
    int dock;             // dock_type, -1 unknown
    int map;              // -1: none
    int progress;         // percent, -1 unknown
    uint32_t area_cm2, time_s; // of the current clean, or the last one
    rr_tank_t clean_water, dirty_water, dust_bag, fluid;
    bool mop_on;          // the mop is attached
    bool locked;          // child lock
} rr_status_t;

// The result of get_status: a list of one object, or the object. False for
// anything else.
bool rr_status_read(const cJSON *result, rr_status_t *out);

// Whether there is a job to go on with: a paused one, or one that a problem
// stopped halfway.
static inline bool rr_can_resume(const rr_status_t *s)
{
    return s->phase == RR_PAUSED || (s->phase == RR_ERROR && s->cleaning != 0);
}

// ---- Parts that wear out -----------------------------------------------------------

// The dust bag isn't one: the robot only counts how often the dock emptied it,
// which says nothing about how full the bag is. The dock tells when it is full,
// rr_status_t.dust_bag.

typedef enum {
    RR_PART_MAIN_BRUSH, RR_PART_SIDE_BRUSH, RR_PART_FILTER, RR_PART_SENSORS,
    RR_PART_STRAINER, RR_PART_DOCK_BRUSH, RR_PART_ROLLER,
    RR_PARTS
} rr_part_t;

typedef struct {
    const char *name;    // "main_brush"
    const char *key;     // in get_consumable and reset_consumable
    uint32_t life;       // seconds, or times used
    bool times;
} rr_part_info_t;
const rr_part_info_t *rr_part_info(rr_part_t p);

// The share left in percent for each part, -1 for those the robot doesn't
// report. False when `result` isn't an answer of get_consumable.
bool rr_parts_read(const cJSON *result, int left[RR_PARTS]);

// ---- Commands the bridge never passes on --------------------------------------------

// Those that delete maps, the Wi-Fi network or passwords, or change what
// the robot's own app depends on: nothing here could bring it back.
bool rr_method_ok(const char *method);
// Those that go unanswered often and must not be sent twice.
bool rr_method_once(const char *method);
// Belongs to a live video. Robots say "ok" to these on the home network too,
// but some then never get their side of it ready.
bool rr_method_video(const char *method);

#ifdef __cplusplus
}
#endif
