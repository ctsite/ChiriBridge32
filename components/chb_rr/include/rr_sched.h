// SPDX-License-Identifier: GPL-3.0-or-later
//
// Schedules, the way robots and the cloud write them. There are two kinds:
//
// - Older robots keep the whole schedule (get/set/upd/del_timer).
// - Newer ones keep it too, but list only its name and whether it is on
//   (get/set/upd/del_server_timer). When and what is in a record in the
//   cloud, /user/devices/<id>/jobs, that names the robot's schedule. The
//   maker's app deletes a schedule without its record.
//
// Plain C, tested on the host.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RR_SCHEDS_MAX 24
#define RR_SCHED_ROOMS_MAX 32

typedef struct {
    char id[24];           // the name the robot knows it by
    char wire[96];         // what it wants to hear when it is turned on or off
    char job[24];          // the cloud's record of it; "" when it needs none
    bool on;
    bool other;            // a form that can be shown and deleted, not changed
    bool once;             // on day.month; else on `days`
    uint8_t h, m;
    uint8_t days;          // bit 0 is Sunday
    uint8_t day, month;
    int n_rooms;           // 0: everywhere
    uint16_t rooms[RR_SCHED_ROOMS_MAX];
    int fan, water, route, repeat; // -1: not said, as the robot is set then
    cJSON *more;           // all the settings as they were read; cJSON_Delete()
} rr_sched_t;

typedef struct {
    int n;
    rr_sched_t s[RR_SCHEDS_MAX];
} rr_scheds_t;

void rr_scheds_free(rr_scheds_t *l);

// "30 9 * * 1,2,3" into h, m and days, or day and month. False, with
// `other` set, for anything that says more than those.
bool rr_sched_cron_read(const char *cron, rr_sched_t *s);
// The other way: '*' for the robot, '?' where the cloud wants it.
void rr_sched_cron(const rr_sched_t *s, bool cloud, char *out, size_t out_len);

// An answer of get_timer. False when it isn't one.
bool rr_scheds_read(const cJSON *result, rr_scheds_t *out);
// The cloud's records; those that no schedule of the robot belongs to are
// left out. Then what the robot says of them: an answer of get_server_timer.
bool rr_scheds_read_jobs(const cJSON *result, rr_scheds_t *out);
bool rr_scheds_read_robot(const cJSON *result, rr_scheds_t *l);

// The params of set_timer and set_server_timer, and the cloud's record.
// `map` is the floor its rooms are on, RR_SCHED_SAME for the one `more` has.
// All to be freed by the caller.
#define RR_SCHED_SAME (-2)
cJSON *rr_sched_params(const rr_sched_t *s, bool newer, int map);
cJSON *rr_sched_job(const rr_sched_t *s, bool create, int map);
// The new record's ID in the cloud's answer. False when it holds none.
bool rr_sched_job_id(const cJSON *result, char *out, size_t out_len);

// Bit 0 of local_info.featureset in app_get_init_status: a newer robot.
// -1 when the answer doesn't say.
int rr_sched_newer(const cJSON *init_status);
// "timer type error": the robot wants the other kind.
bool rr_sched_wrong_kind(const cJSON *error);

#ifdef __cplusplus
}
#endif
