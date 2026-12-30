// SPDX-License-Identifier: GPL-3.0-or-later

#include "mt_map.h"

#include <stdio.h>

static bool charging(const rr_status_t *st)
{
    // The dock dries the mop while it charges the robot.
    return st->phase == RR_CHARGING || (st->phase == RR_DRYING && st->battery >= 0 && st->battery < 100);
}

bool mt_view(const rr_status_t *st, mt_view_t *out)
{
    // A job isn't over while the robot is paused or has its mop washed: the
    // run mode stays Cleaning, so that a controller can still stop it.
    const bool job = st->cleaning > 0;
    mt_view_t v = {.cleaning = false, .op = MT_STOPPED, .error = 0};
    switch (st->phase) {
    case RR_OFFLINE:
    case RR_PHASES:
        return false;
    case RR_IDLE:
        break;
    case RR_CLEANING:
    case RR_MAPPING:
        v.cleaning = true;
        v.op = MT_RUNNING;
        break;
    case RR_PAUSED:
        v.cleaning = job;
        v.op = MT_PAUSED;
        break;
    case RR_RETURNING:
        v.cleaning = job;
        v.op = MT_SEEKING;
        break;
    // A robot sent to the dock halfway may keep its job unfinished. It counts
    // as Idle there, or no controller could choose other rooms.
    case RR_CHARGING:
    case RR_CHARGED:
    case RR_DRYING:
        v.op = charging(st) ? MT_CHARGING : MT_DOCKED;
        break;
    case RR_EMPTYING:
        v.cleaning = job;
        v.op = MT_EMPTYING;
        break;
    case RR_WASHING:
        v.cleaning = job;
        v.op = MT_WASHING;
        break;
    case RR_GOING:
    case RR_DRIVEN:
        v.op = MT_RUNNING;
        break;
    case RR_BUSY: {
        // Starting, on patrol, or setting itself up; the others stand still.
        const int s = st->state;
        v.cleaning = job;
        v.op = job || s == 1 || s == 33 || s == 34 || s == 37 || s == 38 || s == 41 ? MT_RUNNING : MT_STOPPED;
        break;
    }
    // Idle, whatever the robot was doing: Matter refuses Resume in this
    // state, so that a start is the only way on.
    case RR_ERROR:
        v.op = MT_ERROR;
        v.error = st->error;
        break;
    }
    *out = v;
    return true;
}

mt_start_t mt_start(const rr_status_t *st, bool some, bool anew)
{
    const bool job = rr_can_resume(st);
    if (job && !anew) {
        return MT_GO_ON;
    }
    if (some) {
        return MT_SOME_ROOMS;
    }
    return job && st->cleaning > 1 ? MT_EVERY_ROOM : MT_EVERYWHERE;
}

// ---- Errors ------------------------------------------------------------------

enum {
    E_UNABLE = 0x02, // Unable To Complete Operation
    E_NO_DOCK = 0x40,
    E_STUCK = 0x41,
    E_NO_BIN = 0x42,
    E_BIN_FULL = 0x43,
    E_WATER_EMPTY = 0x44,
    E_BATTERY = 0x48,
    E_NO_WAY = 0x49, // Cannot Reach Target Area
    E_DIRTY_FULL = 0x4A,
    E_WHEELS = 0x4C,
    E_BRUSH = 0x4D,
    E_SENSOR = 0x4E, // Navigation Sensor Obscured
};

static const struct {
    uint8_t error, id;
    const char *text;
} ERRORS[] = {
    {1, E_SENSOR, "Laser sensor blocked"},
    {2, E_STUCK, "Bumper stuck"},
    {3, E_STUCK, "Wheels off the ground"},
    {4, E_SENSOR, "Cliff sensors dirty"},
    {5, E_BRUSH, "Main brush jammed"},
    {6, E_BRUSH, "Side brush jammed"},
    {7, E_WHEELS, "Wheels jammed"},
    {8, E_STUCK, "Trapped"},
    {9, E_NO_BIN, "Dustbin missing"},
    {10, E_UNABLE, "Filter wet or blocked"},
    {11, E_UNABLE, "Strong magnetic field"},
    {12, E_BATTERY, "Battery low"},
    {13, E_NO_DOCK, "Charging problem"},
    {14, E_UNABLE, "Battery problem"},
    {15, E_SENSOR, "Wall sensor dirty"},
    {16, E_STUCK, "Tilted"},
    {17, E_BRUSH, "Side brush problem"},
    {18, E_UNABLE, "Fan problem"},
    {19, E_NO_DOCK, "Dock without power"},
    {20, E_SENSOR, "Floor sensor dirty"},
    {21, E_STUCK, "Top of the bumper pressed"},
    {22, E_NO_DOCK, "Dock sensor dirty"},
    {23, E_NO_DOCK, "Dock not found"},
    {24, E_NO_WAY, "In a no-go zone"},
    {25, E_SENSOR, "Camera problem"},
    {26, E_SENSOR, "Wall sensor problem"},
    {27, E_UNABLE, "Mop lift jammed"},
    {28, E_UNABLE, "On a carpet"},
    {29, E_UNABLE, "Filter blocked"},
    {30, E_NO_WAY, "At an invisible wall"},
    {31, E_NO_WAY, "Can't cross the carpet"},
    {38, E_WATER_EMPTY, "Check the clean water tank"},
    {39, E_DIRTY_FULL, "Check the dirty water tank"},
    {41, E_WATER_EMPTY, "Clean water tank empty"},
    {254, E_BIN_FULL, "Dustbin full"},
};
#define N_ERRORS (sizeof(ERRORS) / sizeof(ERRORS[0]))

uint8_t mt_error_id(int error)
{
    for (size_t i = 0; i < N_ERRORS; i++) {
        if (ERRORS[i].error == error) {
            return ERRORS[i].id;
        }
    }
    return E_UNABLE;
}

void mt_error_text(int error, char *out, size_t len)
{
    for (size_t i = 0; i < N_ERRORS; i++) {
        if (ERRORS[i].error == error) {
            snprintf(out, len, "%s (Roborock error %d)", ERRORS[i].text, error);
            return;
        }
    }
    if (error) {
        snprintf(out, len, "Roborock error %d", error);
    } else {
        snprintf(out, len, "The robot gave no reason");
    }
}

uint8_t mt_start_refusal(int error)
{
    // Those the robot itself notices the end of. One that is stuck learns
    // that it is free from the start, so that one has to get through.
    const uint8_t id = mt_error_id(error);
    return id == E_NO_BIN || id == E_BIN_FULL || id == E_WATER_EMPTY || id == E_BATTERY ? id : 0;
}

// ---- Battery -------------------------------------------------------------------

uint8_t mt_charge_level(int percent)
{
    return percent < 20 ? 2 : percent < 40 ? 1 : 0;
}

uint8_t mt_charge_state(const rr_status_t *st)
{
    if (charging(st)) {
        return 1;
    }
    return st->phase == RR_CHARGED || (rr_phase_docked(st->phase) && st->battery >= 100) ? 2 : 3;
}
