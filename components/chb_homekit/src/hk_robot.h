// SPDX-License-Identifier: GPL-3.0-or-later
//
// What HomeKit shows of a robot, and what a change in the Home app asks of
// it: the services with their numbers, and the state between a switch that
// was touched and the robot that follows. Plain C without HAP or FreeRTOS;
// times are milliseconds since the start, passed in.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "chb_core.h"

#ifdef __cplusplus
extern "C" {
#endif

// ---- Services ----------------------------------------------------------------
//
// Home keeps automations and scenes by instance ID, so each service has a
// number of its own, whichever others there are; its characteristics have
// the numbers after it, in the order they are added. Never change these,
// and never add a characteristic anywhere but at the end of a service.
//
//   16              the fan that is the robot
//   32              its battery
//   48 + 16 n       the choice with the number n in CHB_SHOWS
//   1024 + 8 n      the room the robot knows as n
//   100000 + 8 n    the routine with the ID n, its last five digits
//
// They stay short on purpose: the Home app asks for many at once, in one
// line of limited length.
#define HK_IID_MAIN 16u
#define HK_IID_BATTERY 32u
#define HK_IID_PART 48u
#define HK_IID_ROOM 1024u
#define HK_IID_SCENE 100000u

// Everything but the robot's fan, its battery and Accessory Information.
#define HK_PARTS_MAX (CHB_ROOMS_MAX + CHB_SCENES_MAX + CHB_SHOW_COUNT - 2)

typedef struct {
    uint8_t kind;             // CHB_SHOW_IX_*
    uint32_t key;             // the room or the routine, else 0
    uint32_t iid;
    char name[CHB_NAME_LEN];
} hk_item_t;

typedef struct {
    // Accessory Information
    char name[CHB_NAME_LEN];
    char model[40];
    char serial[CHB_ID_LEN];
    char firmware[24];
    // The rest in the order of CHB_SHOWS, rooms by number, routines by ID
    int n;
    hk_item_t item[HK_PARTS_MAX];
} hk_plan_t;

// The HAP library makes no characteristic of a text that isn't UTF-8:
// `otherwise` stands in for one, and for one of fewer bytes than `least`.
void hk_text(char *out, size_t n, const char *s, size_t least, const char *otherwise);

// `show` is what to show of CHB_SHOW_*; `index` the robot's place in
// chb_core_vacs(), which the routines name it by; `firmware` stands in for
// a robot's version HomeKit can't take.
void hk_plan(const chb_vac_t *v, uint32_t show, const chb_rooms_t *rooms, const chb_scene_t *scenes, int n_scenes,
             int index, const char *firmware, hk_plan_t *out);
// Changes with anything a controller reads once and keeps.
uint32_t hk_plan_hash(const hk_plan_t *p);

// ---- State ---------------------------------------------------------------------

// At work on a clean, also while it washes the mop or charges in the middle
// of one. Not while it is paused, stuck, or stands still away from the dock.
bool hk_cleaning(const rr_status_t *st);
bool hk_charging(const rr_status_t *st);

enum { HK_ACTIVE, HK_DUST, HK_WASH, HK_DRY, HK_SWITCHES };

typedef struct {
    bool on[HK_SWITCHES];     // as Home shows them
    int speed;                // the suction in percent; the last one while it has none
    // A robot takes seconds to follow. What was asked for shows until it
    // does, or until the time is up.
    struct {
        int8_t want;          // -1: nothing asked
        int64_t until;
    } hold[HK_SWITCHES];
    int want_fan;             // code, -1: nothing asked
    int64_t fan_until;
    // Rooms switched on but not sent yet, in that order
    uint16_t pick[CHB_ROOMS_MAX];
    int n_pick;
    int64_t pick_at;
    // Rooms of the clean under way. Before run_until the robot's state may
    // still be the one from before.
    uint16_t run[CHB_ROOMS_MAX];
    int n_run;
    int64_t run_until;
    int64_t home_at;          // the last room was switched off, 0: no
    uint32_t done_s;
    int64_t done_until;       // a clean ended within the last minute, 0: no
} hk_robot_t;

void hk_init(hk_robot_t *r, const chb_vac_t *v);
// Takes in the robot's state and the time.
void hk_look(hk_robot_t *r, const chb_vac_t *v, int64_t now);
// When hk_look() has to run again without news, INT64_MAX: never.
int64_t hk_next(const hk_robot_t *r, int64_t now);

// What has to be sent now, asked after each hk_look().
typedef enum { HK_NOTHING, HK_SEND_ROOMS, HK_SEND_HOME } hk_due_t;
hk_due_t hk_due(hk_robot_t *r, int64_t now);

// A switch was accepted, or a strength.
void hk_ask(hk_robot_t *r, int which, bool on, int64_t now);
void hk_ask_fan(hk_robot_t *r, const rr_model_t *can, int fan, int64_t now);
void hk_ask_room(hk_robot_t *r, uint16_t room, bool on, int64_t now);
bool hk_room(const hk_robot_t *r, uint16_t room);    // as Home shows it
bool hk_room_runs(const hk_robot_t *r, uint16_t room); // sent to the robot

void hk_sent_rooms(hk_robot_t *r, bool ok, int64_t now); // what pick holds
void hk_sent_home(hk_robot_t *r, int64_t now);
// The robot refused `what`, a name of CHB_EV_REFUSED.
void hk_refused(hk_robot_t *r, const char *what);

#ifdef __cplusplus
}
#endif
