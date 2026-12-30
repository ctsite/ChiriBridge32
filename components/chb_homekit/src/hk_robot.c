// SPDX-License-Identifier: GPL-3.0-or-later
//
// The part of the HomeKit bridge that needs no HomeKit (hk_robot.h).

#include "hk_robot.h"

#include <stdio.h>
#include <string.h>

#include "chb_identity.h"

#define PICK_MS 3000  // rooms switched on within this time are one clean
#define HOLD_MS 20000 // for the robot to follow
#define HOME_MS 1000  // another room may be switched on right after the last one went off
#define DONE_MS 60000

// ---- Services ----------------------------------------------------------------

static const char *const NAMES[CHB_SHOW_COUNT] = {
    [CHB_SHOW_IX_DOCK] = "Return to Dock",
    [CHB_SHOW_IX_LOCATE] = "Find Robot",
    [CHB_SHOW_IX_DUST] = "Empty Dustbin",
    [CHB_SHOW_IX_WASH] = "Wash Mop",
    [CHB_SHOW_IX_DRY] = "Dry Mop",
    [CHB_SHOW_IX_IS_CLEANING] = "Cleaning",
    [CHB_SHOW_IX_IS_DOCKED] = "On the Dock",
    [CHB_SHOW_IX_IS_DONE] = "Cleaning Finished",
    [CHB_SHOW_IX_IS_STUCK] = "Error or Stuck",
    [CHB_SHOW_IX_CARE] = "Filter",
};

static bool utf8_ok(const char *s)
{
    const uint8_t *p = (const uint8_t *)s;
    while (*p) {
        // Overlong forms, surrogates, and what lies beyond Unicode
        if ((*p >= 0x80 && *p < 0xC2) || *p > 0xF4 || (*p == 0xE0 && p[1] < 0xA0) || (*p == 0xED && p[1] > 0x9F) ||
            (*p == 0xF0 && p[1] < 0x90) || (*p == 0xF4 && p[1] > 0x8F)) {
            return false;
        }
        int more = *p < 0x80 ? 0 : *p < 0xE0 ? 1 : *p < 0xF0 ? 2 : 3;
        p++;
        while (more--) {
            if ((*p++ & 0xC0) != 0x80) {
                return false;
            }
        }
    }
    return true;
}

void hk_text(char *out, size_t n, const char *s, size_t least, const char *otherwise)
{
    chb_utf8_cut(out, n, strlen(s) >= least && utf8_ok(s) ? s : otherwise);
}

// Two routines whose IDs end alike must not share a number.
static uint32_t free_iid(const hk_plan_t *p, uint32_t iid)
{
    for (int i = 0; i < p->n; i++) {
        if (p->item[i].iid == iid) {
            iid += 8;
            i = -1;
        }
    }
    return iid;
}

static void add(hk_plan_t *p, int kind, uint32_t key, uint32_t iid, const char *name, const char *otherwise)
{
    if (p->n == HK_PARTS_MAX) {
        return;
    }
    hk_item_t *it = &p->item[p->n];
    it->kind = (uint8_t)kind;
    it->key = key;
    it->iid = free_iid(p, iid);
    hk_text(it->name, sizeof(it->name), name, 1, otherwise);
    p->n++;
}

static void add_rooms(hk_plan_t *p, const chb_rooms_t *rooms)
{
    char none[24];
    for (int last = -1;;) {
        const chb_room_t *next = NULL;
        for (int i = 0; i < rooms->n && i < CHB_ROOMS_MAX; i++) {
            if (rooms->room[i].id > last && (!next || rooms->room[i].id < next->id)) {
                next = &rooms->room[i];
            }
        }
        if (!next) {
            return;
        }
        last = next->id;
        snprintf(none, sizeof(none), "Room %u", next->id);
        add(p, CHB_SHOW_IX_ROOMS, next->id, HK_IID_ROOM + next->id % 12000u * 8, next->name, none);
    }
}

static void add_scenes(hk_plan_t *p, const chb_scene_t *scenes, int n, int index)
{
    char none[24];
    for (int64_t last = -1;;) {
        const chb_scene_t *next = NULL;
        for (int i = 0; i < n && i < CHB_SCENES_MAX; i++) {
            if ((scenes[i].vacs & 1u << index) && scenes[i].id > last && (!next || scenes[i].id < next->id)) {
                next = &scenes[i];
            }
        }
        if (!next) {
            return;
        }
        last = next->id;
        snprintf(none, sizeof(none), "Routine %lu", (unsigned long)next->id);
        add(p, CHB_SHOW_IX_SCENES, next->id, HK_IID_SCENE + next->id % 100000u * 8, next->name, none);
    }
}

void hk_plan(const chb_vac_t *v, uint32_t show, const chb_rooms_t *rooms, const chb_scene_t *scenes, int n_scenes,
             int index, const char *firmware, hk_plan_t *out)
{
    memset(out, 0, sizeof(*out));
    const char *model = rr_model_name(v->model);
    hk_text(out->name, sizeof(out->name), v->name, 1, "Robot Vacuum");
    // HomeKit refuses a model or serial number of a single character.
    hk_text(out->model, sizeof(out->model), model ? model : v->model, 2, "Robot Vacuum");
    hk_text(out->serial, sizeof(out->serial), v->serial, 2, v->id);
    if (!chb_fw_numeric(v->firmware, out->firmware, sizeof(out->firmware))) {
        chb_utf8_cut(out->firmware, sizeof(out->firmware), firmware);
    }
    for (int i = 0; i < CHB_SHOW_COUNT; i++) {
        if (!(show & 1u << i)) {
            continue;
        }
        if (i == CHB_SHOW_IX_ROOMS) {
            add_rooms(out, rooms);
        } else if (i == CHB_SHOW_IX_SCENES) {
            add_scenes(out, scenes, n_scenes, index);
        } else {
            add(out, i, 0, HK_IID_PART + (uint32_t)i * 16, NAMES[i], "");
        }
    }
}

static uint32_t fnv(uint32_t h, const void *data, size_t n)
{
    const uint8_t *p = data;
    while (n--) {
        h = (h ^ *p++) * 16777619u;
    }
    return h;
}

uint32_t hk_plan_hash(const hk_plan_t *p)
{
    uint32_t h = 2166136261u;
    h = fnv(h, p->name, strlen(p->name) + 1);
    h = fnv(h, p->model, strlen(p->model) + 1);
    h = fnv(h, p->serial, strlen(p->serial) + 1);
    h = fnv(h, p->firmware, strlen(p->firmware) + 1);
    for (int i = 0; i < p->n; i++) {
        const hk_item_t *it = &p->item[i];
        h = fnv(h, &it->kind, sizeof(it->kind));
        h = fnv(h, &it->key, sizeof(it->key));
        h = fnv(h, &it->iid, sizeof(it->iid));
        h = fnv(h, it->name, strlen(it->name) + 1);
    }
    return h;
}

// ---- State ---------------------------------------------------------------------

bool hk_cleaning(const rr_status_t *st)
{
    switch (st->phase) {
    case RR_CLEANING:
        return true;
    case RR_PAUSED:
    case RR_ERROR:
    case RR_IDLE:
    case RR_OFFLINE:
        return false;
    default:
        return st->cleaning != 0;
    }
}

bool hk_charging(const rr_status_t *st)
{
    return rr_phase_docked(st->phase) && st->phase != RR_CHARGED && st->battery < 100;
}

static bool has(const uint16_t *list, int n, uint16_t room)
{
    for (int i = 0; i < n; i++) {
        if (list[i] == room) {
            return true;
        }
    }
    return false;
}

static bool take_out(uint16_t *list, int *n, uint16_t room)
{
    int k = 0;
    for (int i = 0; i < *n; i++) {
        if (list[i] != room) {
            list[k++] = list[i];
        }
    }
    const bool was = k < *n;
    *n = k;
    return was;
}

static void drop_holds(hk_robot_t *r)
{
    for (int i = 0; i < HK_SWITCHES; i++) {
        r->hold[i].want = -1;
    }
    r->want_fan = -1;
}

void hk_init(hk_robot_t *r, const chb_vac_t *v)
{
    memset(r, 0, sizeof(*r));
    drop_holds(r);
    r->speed = 50;
    r->done_s = v->done_s; // one that ended before is no news
    hk_look(r, v, 0);
}

void hk_look(hk_robot_t *r, const chb_vac_t *v, int64_t now)
{
    const rr_status_t *st = &v->st;
    if (v->done_s != r->done_s) {
        r->done_s = v->done_s;
        r->done_until = v->done_s ? now + DONE_MS : 0;
    }
    if (r->done_until && now >= r->done_until) {
        r->done_until = 0;
    }
    // One that doesn't answer keeps what it showed last; only the time a
    // wish may take runs on.
    const bool there = st->phase != RR_OFFLINE;
    const bool is[HK_SWITCHES] = {
        [HK_ACTIVE] = hk_cleaning(st),
        [HK_DUST] = st->phase == RR_EMPTYING,
        [HK_WASH] = st->phase == RR_WASHING,
        [HK_DRY] = st->phase == RR_DRYING,
    };
    for (int i = 0; i < HK_SWITCHES; i++) {
        if (r->hold[i].want >= 0 && (now >= r->hold[i].until || (there && is[i] == (r->hold[i].want == 1)))) {
            r->hold[i].want = -1;
            r->on[i] = is[i];
        } else if (r->hold[i].want < 0 && there) {
            r->on[i] = is[i];
        }
    }
    if (r->want_fan >= 0 && (now >= r->fan_until || (there && st->fan == r->want_fan))) {
        r->want_fan = -1;
    }
    if (r->want_fan < 0 && there) {
        const int speed = rr_fan_percent(&v->can, st->fan);
        r->speed = speed > 0 ? speed : r->speed;
    }
    if (there && now >= r->run_until) {
        if (st->cleaning != 3) {
            r->n_run = 0;
        } else if (v->room > 0 && !has(r->run, r->n_run, (uint16_t)v->room)) {
            // Asked for from the page or over MQTT
            r->run[0] = (uint16_t)v->room;
            r->n_run = 1;
        }
    }
}

int64_t hk_next(const hk_robot_t *r, int64_t now)
{
    int64_t next = INT64_MAX;
#define SOONER(cond, at)                                                                                              \
    do {                                                                                                              \
        if ((cond) && (at) < next) {                                                                                  \
            next = (at);                                                                                              \
        }                                                                                                             \
    } while (0)
    for (int i = 0; i < HK_SWITCHES; i++) {
        SOONER(r->hold[i].want >= 0, r->hold[i].until);
    }
    SOONER(r->want_fan >= 0, r->fan_until);
    SOONER(r->n_pick, r->pick_at);
    SOONER(r->run_until > now, r->run_until);
    SOONER(r->home_at, r->home_at);
    SOONER(r->done_until, r->done_until);
#undef SOONER
    return next;
}

hk_due_t hk_due(hk_robot_t *r, int64_t now)
{
    if (r->home_at && now >= r->home_at) {
        r->home_at = 0;
        if (!r->n_pick) {
            return HK_SEND_HOME;
        }
    }
    return r->n_pick && now >= r->pick_at ? HK_SEND_ROOMS : HK_NOTHING;
}

void hk_ask(hk_robot_t *r, int which, bool on, int64_t now)
{
    r->hold[which].want = on;
    r->hold[which].until = now + HOLD_MS;
    r->on[which] = on;
}

void hk_ask_fan(hk_robot_t *r, const rr_model_t *can, int fan, int64_t now)
{
    r->want_fan = fan;
    r->fan_until = now + HOLD_MS;
    const int speed = rr_fan_percent(can, fan);
    r->speed = speed > 0 ? speed : r->speed;
}

bool hk_room(const hk_robot_t *r, uint16_t room)
{
    return has(r->pick, r->n_pick, room) || has(r->run, r->n_run, room);
}

bool hk_room_runs(const hk_robot_t *r, uint16_t room)
{
    return has(r->run, r->n_run, room);
}

void hk_ask_room(hk_robot_t *r, uint16_t room, bool on, int64_t now)
{
    if (on) {
        if (!hk_room(r, room) && r->n_pick < CHB_ROOMS_MAX) {
            r->pick[r->n_pick++] = room;
            r->pick_at = now + PICK_MS;
        }
        return;
    }
    take_out(r->pick, &r->n_pick, room);
    if (take_out(r->run, &r->n_run, room) && !r->n_run) {
        r->home_at = now + HOME_MS;
        r->run_until = now + HOLD_MS;
    }
}

void hk_sent_rooms(hk_robot_t *r, bool ok, int64_t now)
{
    if (ok) {
        memcpy(r->run, r->pick, sizeof(r->run));
        r->n_run = r->n_pick;
        r->run_until = now + HOLD_MS;
        r->home_at = 0;
        hk_ask(r, HK_ACTIVE, true, now);
    } else {
        r->hold[HK_ACTIVE].want = -1;
    }
    r->n_pick = 0;
}

void hk_sent_home(hk_robot_t *r, int64_t now)
{
    // Rooms switched on in the last seconds stay: a scene may switch the
    // robot off and a room on, in either order.
    r->n_run = 0;
    r->run_until = now + HOLD_MS;
    r->home_at = 0;
    hk_ask(r, HK_ACTIVE, false, now);
}

void hk_refused(hk_robot_t *r, const char *what)
{
    drop_holds(r);
    if (strcmp(what, "clean_rooms") == 0) {
        r->n_run = 0;
        r->run_until = 0;
    }
}
