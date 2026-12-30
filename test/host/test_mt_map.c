// SPDX-License-Identifier: GPL-3.0-or-later

#include <cJSON.h>

#include "check.h"
#include "mt_map.h"

static rr_status_t status(int state, int cleaning, int error, int battery)
{
    char json[160];
    snprintf(json, sizeof(json), "[{\"state\":%d,\"in_cleaning\":%d,\"error_code\":%d,\"battery\":%d}]", state,
             cleaning, error, battery);
    rr_status_t st = {0};
    cJSON *o = cJSON_Parse(json);
    CHECK(rr_status_read(o, &st));
    cJSON_Delete(o);
    return st;
}

static void test_states(void)
{
    static const struct {
        int state, cleaning, error, battery;
        bool run;
        uint8_t op, charge;
    } T[] = {
        // Cleaning: everywhere, a zone, rooms, and mapping.
        {5, 1, 0, 80, true, MT_RUNNING, 3},
        {17, 2, 0, 80, true, MT_RUNNING, 3},
        {18, 3, 0, 80, true, MT_RUNNING, 3},
        {6301, 1, 0, 80, true, MT_RUNNING, 3},
        {29, 0, 0, 80, true, MT_RUNNING, 3},
        // Paused and on its way back: still cleaning while there is a job.
        {10, 1, 0, 80, true, MT_PAUSED, 3},
        {10, 0, 0, 80, false, MT_PAUSED, 3},
        {6, 0, 0, 80, false, MT_SEEKING, 3},
        {15, 1, 0, 20, true, MT_SEEKING, 3},
        {26, 1, 0, 80, true, MT_SEEKING, 3},
        {6310, 3, 0, 80, true, MT_SEEKING, 3},
        // On the dock: idle even with a job left.
        {8, 0, 0, 80, false, MT_CHARGING, 1},
        {8, 1, 0, 80, false, MT_CHARGING, 1},
        {8, 0, 0, 100, false, MT_DOCKED, 2},
        {100, 0, 0, 100, false, MT_DOCKED, 2},
        {202, 0, 0, 80, false, MT_CHARGING, 1},
        {202, 0, 0, 100, false, MT_DOCKED, 2},
        // The dock at work, after a clean or halfway through one.
        {22, 0, 0, 80, false, MT_EMPTYING, 3},
        {22, 1, 0, 80, true, MT_EMPTYING, 3},
        {23, 3, 0, 80, true, MT_WASHING, 3},
        {23, 0, 0, 100, false, MT_WASHING, 2},
        // Off the dock, doing nothing or something else.
        {3, 0, 0, 80, false, MT_STOPPED, 3},
        {2, 0, 0, 80, false, MT_STOPPED, 3},
        {16, 0, 0, 80, false, MT_RUNNING, 3},
        {7, 0, 0, 80, false, MT_RUNNING, 3},
        {1, 0, 0, 80, false, MT_RUNNING, 3},
        {14, 0, 0, 80, false, MT_STOPPED, 3},
        // In an error: idle, or no start would get through.
        {12, 1, 8, 80, false, MT_ERROR, 3},
        {12, 3, 5, 80, false, MT_ERROR, 3},
        {9, 0, 13, 80, false, MT_ERROR, 3},
    };
    for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++) {
        const rr_status_t st = status(T[i].state, T[i].cleaning, T[i].error, T[i].battery);
        const mt_view_t want = {.cleaning = T[i].run, .op = T[i].op, .error = T[i].op == MT_ERROR ? T[i].error : 0};
        mt_view_t v;
        const int before = check_failures;
        CHECK(mt_view(&st, &v));
        CHECK_INT(v.cleaning, want.cleaning);
        CHECK_INT(v.op, want.op);
        CHECK_INT(v.error, want.error);
        CHECK(mt_view_same(&v, &want));
        CHECK_INT(mt_charge_state(&st), T[i].charge);
        if (check_failures != before) {
            fprintf(stderr, "  in state %d, cleaning %d\n", T[i].state, T[i].cleaning);
        }
    }
    // Nothing is known of a robot that doesn't answer.
    const rr_status_t gone = status(101, 0, 0, 80);
    mt_view_t v;
    CHECK(!mt_view(&gone, &v));
}

static void test_start(void)
{
    const rr_status_t docked = status(8, 0, 0, 80), halfway = status(8, 3, 0, 80);
    const rr_status_t paused_all = status(10, 1, 0, 80), paused_rooms = status(10, 3, 0, 80);
    const rr_status_t paused_none = status(10, 0, 0, 80);
    const rr_status_t stuck = status(12, 0, 8, 80), stuck_all = status(12, 1, 8, 80);
    const rr_status_t stuck_zone = status(12, 2, 8, 80), stuck_rooms = status(12, 3, 8, 80);

    // Without a job to go on with, the choice of rooms decides.
    CHECK_INT(mt_start(&docked, false, false), MT_EVERYWHERE);
    CHECK_INT(mt_start(&docked, false, true), MT_EVERYWHERE);
    CHECK_INT(mt_start(&docked, true, false), MT_SOME_ROOMS);
    CHECK_INT(mt_start(&docked, true, true), MT_SOME_ROOMS);
    CHECK_INT(mt_start(&halfway, true, false), MT_SOME_ROOMS);
    CHECK_INT(mt_start(&halfway, false, false), MT_EVERYWHERE);
    CHECK_INT(mt_start(&stuck, true, false), MT_SOME_ROOMS);
    CHECK_INT(mt_start(&stuck, false, false), MT_EVERYWHERE);

    // Paused or stopped by a problem: on with it, whatever was chosen before.
    CHECK_INT(mt_start(&paused_all, true, false), MT_GO_ON);
    CHECK_INT(mt_start(&paused_rooms, true, false), MT_GO_ON);
    CHECK_INT(mt_start(&paused_none, true, false), MT_GO_ON);
    CHECK_INT(mt_start(&stuck_all, true, false), MT_GO_ON);
    CHECK_INT(mt_start(&stuck_all, false, false), MT_GO_ON);
    CHECK_INT(mt_start(&stuck_rooms, true, false), MT_GO_ON);
    CHECK_INT(mt_start(&stuck_rooms, false, false), MT_GO_ON);

    // Rooms chosen since count for more.
    CHECK_INT(mt_start(&stuck_all, true, true), MT_SOME_ROOMS);
    CHECK_INT(mt_start(&stuck_rooms, true, true), MT_SOME_ROOMS);
    CHECK_INT(mt_start(&paused_none, true, true), MT_SOME_ROOMS);

    // And so does the whole home, unless it is what the job is about.
    CHECK_INT(mt_start(&stuck_rooms, false, true), MT_EVERY_ROOM);
    CHECK_INT(mt_start(&stuck_zone, false, true), MT_EVERY_ROOM);
    CHECK_INT(mt_start(&stuck_all, false, true), MT_EVERYWHERE);
}

static const char *error_text(int error)
{
    static char out[64]; // what Matter allows
    mt_error_text(error, out, sizeof(out));
    return out;
}

static void test_errors(void)
{
    CHECK_INT(mt_error_id(23), 0x40);  // Failed To Find Charging Dock
    CHECK_INT(mt_error_id(8), 0x41);   // Stuck
    CHECK_INT(mt_error_id(9), 0x42);   // Dust Bin Missing
    CHECK_INT(mt_error_id(254), 0x43); // Dust Bin Full
    CHECK_INT(mt_error_id(41), 0x44);  // Water Tank Empty
    CHECK_INT(mt_error_id(12), 0x48);  // Low Battery
    CHECK_INT(mt_error_id(24), 0x49);  // Cannot Reach Target Area
    CHECK_INT(mt_error_id(39), 0x4A);  // Dirty Water Tank Full
    CHECK_INT(mt_error_id(7), 0x4C);   // Wheels Jammed
    CHECK_INT(mt_error_id(5), 0x4D);   // Brush Jammed
    CHECK_INT(mt_error_id(4), 0x4E);   // Navigation Sensor Obscured
    CHECK_INT(mt_error_id(0), 0x02);   // Unable To Complete Operation
    CHECK_INT(mt_error_id(777), 0x02);

    CHECK_STR(error_text(5), "Main brush jammed (Roborock error 5)");
    CHECK_STR(error_text(777), "Roborock error 777");
    CHECK_STR(error_text(0), "The robot gave no reason");
    for (int e = 0; e < 300; e++) {
        char all[200];
        mt_error_text(e, all, sizeof(all));
        CHECK_STR(error_text(e), all); // none is cut off
    }

    // A start only waits for what the robot notices the end of by itself.
    CHECK_INT(mt_start_refusal(9), 0x42);
    CHECK_INT(mt_start_refusal(254), 0x43);
    CHECK_INT(mt_start_refusal(38), 0x44);
    CHECK_INT(mt_start_refusal(12), 0x48);
    CHECK_INT(mt_start_refusal(8), 0);
    CHECK_INT(mt_start_refusal(39), 0);
    CHECK_INT(mt_start_refusal(0), 0);
}

static void test_battery(void)
{
    CHECK_INT(mt_charge_level(19), 2);
    CHECK_INT(mt_charge_level(20), 1);
    CHECK_INT(mt_charge_level(39), 1);
    CHECK_INT(mt_charge_level(40), 0);
}

int main(void)
{
    test_states();
    test_start();
    test_errors();
    test_battery();
    return check_done();
}
