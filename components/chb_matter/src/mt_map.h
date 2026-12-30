// SPDX-License-Identifier: GPL-3.0-or-later
//
// A robot's state in Matter's terms. Plain C without the Matter SDK, so that
// test/host/test_mt_map.c can test it; mt_vac.cpp checks the numbers against
// the SDK's.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "rr_model.h"

#ifdef __cplusplus
extern "C" {
#endif

// Operational states of a robot vacuum.
enum {
    MT_STOPPED = 0x00,
    MT_RUNNING = 0x01,
    MT_PAUSED = 0x02,
    MT_ERROR = 0x03,
    MT_SEEKING = 0x40, // on its way to the dock
    MT_CHARGING = 0x41,
    MT_DOCKED = 0x42,
    MT_EMPTYING = 0x43,
    MT_WASHING = 0x44,
};

typedef struct {
    bool cleaning; // the run mode: Cleaning, else Idle
    uint8_t op;    // MT_*
    int error;     // with MT_ERROR, as the robot numbers it; 0 when it gave none
} mt_view_t;

// False while the robot doesn't answer: nothing is known then.
bool mt_view(const rr_status_t *st, mt_view_t *out);

static inline bool mt_view_same(const mt_view_t *a, const mt_view_t *b)
{
    return a->cleaning == b->cleaning && a->op == b->op && a->error == b->error;
}

// Matter's number for a robot's error, and a line about it with the robot's
// own number: "Main brush jammed (Roborock error 5)". Matter allows 64 bytes.
uint8_t mt_error_id(int error);
void mt_error_text(int error, char *out, size_t len);

// What a start leads to.
typedef enum {
    MT_GO_ON,      // with the job the robot has
    MT_EVERYWHERE, // the whole home; also with a job that covers it, which goes on
    MT_SOME_ROOMS, // those chosen
    MT_EVERY_ROOM, // one by one, or the robot would go on with a job for a part of the home
} mt_start_t;

// `some`: rooms are chosen, but not all of them. `anew`: they were chosen
// since the robot last cleaned, so they count for more than a job it has left.
mt_start_t mt_start(const rr_status_t *st, bool some, bool anew);

// The status of the answer to a start that can't succeed because of this
// error (ChangeToModeResponse), 0 when starting is worth a try.
uint8_t mt_start_refusal(int error);

// Power Source: 0 fine, 1 low, 2 critical.
uint8_t mt_charge_level(int percent);
// 1 charging, 2 full, 3 not charging.
uint8_t mt_charge_state(const rr_status_t *st);

#ifdef __cplusplus
}
#endif
