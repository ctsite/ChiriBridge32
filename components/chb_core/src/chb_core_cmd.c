// SPDX-License-Identifier: GPL-3.0-or-later
//
// Commands, requests of the web page, and maps.

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chb_core_priv.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "core";

// A robot that is still stopping refuses to go home for a moment.
#define DOCK_AGAIN_MS 1500
#define DOCK_TRIES 3

#define MAP_MOVING_MS 5000
#define MAP_IDLE_MS 30000
#define MAP_WANTED_MS 30000
#define MAP_BUSY_MS 3000
#define MAP_RETRY_MS 5000
#define MAP_RETRY_MAX_MS 60000

// ---- Commands ----------------------------------------------------------------------

static const char *const DO_NAMES[CHB_DOS] = {"start",  "pause",     "resume", "stop",      "dock", "locate",  "spot",
                                              "dust",   "dust_stop", "wash",   "wash_stop", "dry",  "dry_stop"};

const char *chb_do_name(chb_do_t what)
{
    return what < CHB_DOS ? DO_NAMES[what] : "";
}

chb_do_t chb_do_from_name(const char *name)
{
    int i = 0;
    while (i < CHB_DOS && strcmp(DO_NAMES[i], name) != 0) {
        i++;
    }
    return (chb_do_t)i;
}

// Up to four requests, one after the other.
typedef struct {
    void *tag;
    const char *name;
    int slot, n, i;
    uint32_t turn; // vac_t's: another command came since when it differs
    enum {
        ALL,         // each must succeed
        FIRST_ELSE,  // the first does it all; robots that don't know it get the others
        FIRST_MAYBE, // the first may be refused
    } how;
    struct {
        const char *method;
        char params[200];
    } step[4];
} cmd_t;

static cmd_t *cmd_new(const char *name, int how)
{
    cmd_t *c = calloc(1, sizeof(*c));
    if (c) {
        c->name = name;
        c->how = how;
    }
    return c;
}

static void cmd_step(cmd_t *c, const char *method, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void cmd_step(cmd_t *c, const char *method, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    c->step[c->n].method = method;
    vsnprintf(c->step[c->n].params, sizeof(c->step[0].params), fmt, ap);
    va_end(ap);
    c->n++;
}

static void cmd_answer(void *ctx, rr_answer_t *a);

static bool cmd_next(cmd_t *c)
{
    const char *m = c->step[c->i].method, *p = c->step[c->i].params;
    return rr_call(c->slot, m, p[0] ? p : NULL, rr_method_once(m) ? RR_CALL_ONCE : 0, cmd_answer, c);
}

static void cmd_answer(void *ctx, rr_answer_t *a)
{
    cmd_t *c = ctx;
    const bool ok = a->result == RR_OK;
    bool more = c->i + 1 < c->n;
    bool refused = false;
    if (ok) {
        more = more && !(c->how == FIRST_ELSE && c->i == 0);
    } else if (a->result == RR_TIMEOUT && rr_method_once(c->step[c->i].method)) {
        more = false; // it may have heard: the state will tell
    } else if (!(c->i == 0 && c->how != ALL && (a->result == RR_REFUSED || a->result == RR_UNKNOWN))) {
        more = false;
        refused = true;
    } else {
        refused = !more;
    }
    char id[CHB_ID_LEN] = "", name[24];
    strlcpy(name, c->name, sizeof(name));
    core_lock();
    const int slot = core_slot(c->tag);
    if (slot >= 0) {
        strlcpy(id, g_vac[slot].v.id, sizeof(id));
        core_poll_soon(slot, 700);
        vac_t *x = &g_vac[slot];
        if (refused && a->result == RR_REFUSED && strcmp(c->step[c->i].method, "app_charge") == 0 &&
            c->turn == x->turn && x->dock_tries < DOCK_TRIES) {
            x->dock_tries++;
            x->dock_at = core_ms() + DOCK_AGAIN_MS;
            refused = false;
        }
        if (refused) {
            char *text = a->json ? cJSON_PrintUnformatted(a->json) : NULL;
            ESP_LOGW(TAG, "%s: %s failed (%s)", g_vac[slot].v.slug, c->step[c->i].method,
                     text                         ? text
                     : a->result == RR_TIMEOUT    ? "no answer"
                     : a->result == RR_UNKNOWN    ? "not known to the robot"
                     : a->result == RR_NO_LINK    ? "no connection"
                                                  : "not enough memory");
            cJSON_free(text);
        }
    }
    core_unlock();
    if (slot >= 0 && more) {
        c->i++;
        if (cmd_next(c)) {
            return;
        }
        refused = true;
    }
    free(c);
    if (id[0] && refused) {
        core_emit(CHB_EV_REFUSED, id, name);
    }
}

// Sends it to a robot found with the lock held; frees it when that fails.
static bool cmd_run(cmd_t *c, int slot)
{
    c->slot = slot;
    c->tag = core_tag(slot);
    c->turn = ++g_vac[slot].turn;
    g_vac[slot].dock_at = 0;
    // The first look comes soon, one more when it had time to act.
    g_vac[slot].poll_at = core_ms() + 1500;
    if (c->n && cmd_next(c)) {
        return true;
    }
    free(c);
    return false;
}

void core_dock_again(int slot)
{
    core_lock();
    vac_t *x = &g_vac[slot];
    const rr_phase_t p = x->v.st.phase;
    x->dock_at = 0;
    if (x->used && (p == RR_IDLE || p == RR_PAUSED || core_moves(p)) && p != RR_RETURNING) {
        cmd_t *c = cmd_new("dock", ALL);
        if (c) {
            cmd_step(c, "app_charge", "%s", "");
            cmd_run(c, slot);
        }
    }
    core_unlock();
}

static bool answers(int slot)
{
    return slot >= 0 && g_vac[slot].v.st.phase != RR_OFFLINE;
}

bool chb_core_do(const char *id, chb_do_t what)
{
    cmd_t *c = what < CHB_DOS ? cmd_new(DO_NAMES[what], ALL) : NULL;
    if (!c) {
        return false;
    }
    core_lock();
    const int slot = core_find(id);
    if (!answers(slot)) {
        core_unlock();
        free(c);
        return false;
    }
    vac_t *x = &g_vac[slot];
    const rr_status_t *st = &x->v.st;
    const uint32_t caps = x->v.can.caps;
    bool can = true;
    switch (what) {
    case CHB_DO_START:
    case CHB_DO_RESUME:
        x->stopped = false;
        if (rr_can_resume(st)) {
            cmd_step(c, st->cleaning == 3   ? "resume_segment_clean"
                        : st->cleaning == 2 ? "resume_zoned_clean"
                                            : "app_start", "%s", "");
        } else if (what == CHB_DO_START) {
            cmd_step(c, "app_start", "%s", "");
        } else {
            can = false;
        }
        break;
    case CHB_DO_PAUSE:
        cmd_step(c, "app_pause", "%s", "");
        break;
    case CHB_DO_STOP:
        x->stopped = true;
        cmd_step(c, "app_stop", "%s", "");
        break;
    case CHB_DO_DOCK:
        x->stopped = true;
        x->dock_tries = 0;
        // On its way back, or washing the mop there, it ends the clean only when told to.
        if (st->phase == RR_RETURNING || st->phase == RR_WASHING ? st->cleaning != 0 : core_moves(st->phase)) {
            c->how = FIRST_MAYBE;
            cmd_step(c, "app_stop", "%s", "");
        }
        cmd_step(c, "app_charge", "%s", "");
        break;
    case CHB_DO_LOCATE:
        cmd_step(c, "find_me", "%s", "");
        break;
    case CHB_DO_SPOT:
        cmd_step(c, "app_spot", "%s", "");
        break;
    case CHB_DO_DUST:
    case CHB_DO_DUST_STOP:
        can = caps & RR_CAP_DUST;
        cmd_step(c, what == CHB_DO_DUST ? "app_start_collect_dust" : "app_stop_collect_dust", "%s", "");
        break;
    case CHB_DO_WASH:
    case CHB_DO_WASH_STOP:
        can = caps & RR_CAP_WASH;
        cmd_step(c, what == CHB_DO_WASH ? "app_start_wash" : "app_stop_wash", "%s", "");
        break;
    case CHB_DO_DRY:
    case CHB_DO_DRY_STOP:
        can = caps & RR_CAP_DRY;
        cmd_step(c, "app_set_dryer_status", "{\"status\":%d}", what == CHB_DO_DRY);
        break;
    case CHB_DOS:
        can = false;
        break;
    }
    if (can) {
        can = cmd_run(c, slot);
    } else {
        free(c);
    }
    core_unlock();
    return can;
}

bool chb_core_clean_rooms(const char *id, const uint16_t *rooms, int n, int repeat)
{
    char list[160] = "";
    size_t len = 0;
    for (int i = 0; i < n && i < CHB_ROOMS_MAX; i++) {
        len += (size_t)snprintf(list + len, sizeof(list) - len, "%s%u", i ? "," : "", rooms[i]);
        if (len >= sizeof(list)) {
            return false;
        }
    }
    cmd_t *c = n > 0 ? cmd_new("clean_rooms", ALL) : NULL;
    if (!c) {
        return false;
    }
    core_lock();
    const int slot = core_find(id);
    bool ok = answers(slot) && (g_vac[slot].v.can.caps & RR_CAP_ROOMS);
    if (ok) {
        vac_t *x = &g_vac[slot];
        x->stopped = false;
        x->one_room = n == 1 ? rooms[0] : 0;
        x->one_room_ms = core_ms();
        // A clean under way, or paused, would go on instead.
        if (x->v.st.cleaning) {
            c->how = FIRST_MAYBE;
            cmd_step(c, "app_stop", "%s", "");
        }
        if (repeat > 0) {
            cmd_step(c, "app_segment_clean", "[{\"segments\":[%s],\"repeat\":%d}]", list, repeat > 3 ? 3 : repeat);
        } else {
            cmd_step(c, "app_segment_clean", "[{\"segments\":[%s]}]", list);
        }
        ok = cmd_run(c, slot);
    } else {
        free(c);
    }
    core_unlock();
    return ok;
}

static void codes_steps(cmd_t *c, uint32_t caps, int fan, int water, int route)
{
    if (fan >= 0) {
        cmd_step(c, "set_custom_mode", "[%d]", fan);
    }
    if (water >= 0) {
        cmd_step(c, "set_water_box_custom_mode", "[%d]", water);
    }
    if (route >= 0 && (caps & RR_CAP_ROUTE)) {
        cmd_step(c, "set_mop_mode", "[%d]", route);
    }
}

bool chb_core_set_mode(const char *id, rr_mode_t mode)
{
    cmd_t *c = cmd_new("mode", ALL);
    if (!c) {
        return false;
    }
    core_lock();
    const int slot = core_find(id);
    bool ok = answers(slot) && rr_mode_has(&g_vac[slot].v.can, mode);
    if (ok) {
        const vac_t *x = &g_vac[slot];
        int fan = x->v.st.fan, water = x->v.st.water, route = x->v.st.route;
        rr_mode_codes(&x->v.can, mode, &fan, &water, &route);
        if (fan >= 0 && water >= 0 && route >= 0) {
            // At once, or the robot would pass through a combination that
            // it changes on its own.
            c->how = FIRST_ELSE;
            cmd_step(c, "set_clean_motor_mode", "[{\"fan_power\":%d,\"water_box_mode\":%d,\"mop_mode\":%d}]", fan,
                     water, route);
        }
        codes_steps(c, x->v.can.caps, fan, water, route);
        ok = cmd_run(c, slot);
    } else {
        free(c);
    }
    core_unlock();
    return ok;
}

static bool in_codes(const uint16_t *list, int n, int code)
{
    for (int i = 0; i < n; i++) {
        if (list[i] == code) {
            return true;
        }
    }
    return false;
}

bool chb_core_set_codes(const char *id, int fan, int water, int route)
{
    cmd_t *c = cmd_new("codes", ALL);
    if (!c) {
        return false;
    }
    core_lock();
    const int slot = core_find(id);
    bool ok = answers(slot);
    if (ok) {
        const rr_model_t *m = &g_vac[slot].v.can;
        const bool slider = (m->caps & RR_CAP_SLIDER) && water >= 221 && water <= 250;
        ok = (fan < 0 || in_codes(m->fan, m->n_fan, fan)) &&
             (water < 0 || slider || in_codes(m->water, m->n_water, water)) &&
             (route < 0 || in_codes(m->route, m->n_route, route));
        codes_steps(c, m->caps, fan, water, route);
        ok = ok && c->n;
    }
    if (ok) {
        ok = cmd_run(c, slot);
    } else {
        free(c);
    }
    core_unlock();
    return ok;
}

// ---- Requests that wait -----------------------------------------------------------------

static const char *const RPC_NAMES[] = {"ok",      "refused", "unknown",  "timeout",
                                        "offline", "blocked", "no_robot", "no_memory"};

const char *chb_rpc_name(chb_rpc_t r)
{
    return RPC_NAMES[r];
}

typedef struct {
    SemaphoreHandle_t done;
    chb_rpc_t result;
    cJSON *json;
    uint8_t *map;
    size_t map_len;
} wait_t;

static void on_waited(void *ctx, rr_answer_t *a)
{
    static const chb_rpc_t MEANS[] = {
        [RR_OK] = CHB_RPC_OK,           [RR_REFUSED] = CHB_RPC_REFUSED, [RR_UNKNOWN] = CHB_RPC_UNKNOWN,
        [RR_TIMEOUT] = CHB_RPC_TIMEOUT, [RR_NO_LINK] = CHB_RPC_OFFLINE, [RR_NO_MEMORY] = CHB_RPC_NO_MEMORY,
    };
    wait_t *w = ctx;
    w->result = MEANS[a->result];
    w->json = a->json;
    w->map = a->map;
    w->map_len = a->map_len;
    a->json = NULL;
    a->map = NULL;
    xSemaphoreGive(w->done); // the last thing: the waiting task owns *w
}

static chb_rpc_t wait_for(const char *id, const char *method, const char *params, unsigned flags, wait_t *w)
{
    memset(w, 0, sizeof(*w));
    core_lock();
    const int slot = core_find(id);
    core_unlock();
    if (slot < 0) {
        return CHB_RPC_NO_ROBOT;
    }
    w->done = xSemaphoreCreateBinary();
    if (!w->done) {
        return CHB_RPC_NO_MEMORY;
    }
    if (rr_method_once(method)) {
        flags |= RR_CALL_ONCE;
    }
    if (rr_method_video(method)) {
        flags |= RR_CALL_CLOUD_FIRST;
    }
    if (rr_call(slot, method, params, flags, on_waited, w)) {
        // Every call ends: with an answer, or when its time is up.
        xSemaphoreTake(w->done, portMAX_DELAY);
    } else {
        w->result = CHB_RPC_NO_MEMORY;
    }
    vSemaphoreDelete(w->done);
    return w->result;
}

chb_rpc_t chb_core_rpc(const char *id, const char *method, const char *params, cJSON **out)
{
    *out = NULL;
    if (!rr_method_ok(method)) {
        return CHB_RPC_BLOCKED;
    }
    wait_t w;
    const chb_rpc_t r = wait_for(id, method, params, 0, &w);
    *out = w.json;
    free(w.map);
    if (strncmp(method, "get_", 4) == 0) {
        return r;
    }
    // It may have changed something that is read rarely.
    core_lock();
    const int slot = core_find(id);
    if (slot >= 0) {
        core_poll_soon(slot, 700);
        if (strcmp(method, "reset_consumable") == 0) {
            g_vac[slot].parts_at = core_ms() + 1000;
        } else if (strcmp(method, "load_multi_map") == 0) {
            g_vac[slot].map_next = core_ms() + 3000;
        }
    }
    core_unlock();
    return r;
}

// ---- Maps ------------------------------------------------------------------------------------

static uint32_t s_map_seq;

static void on_map(void *ctx, rr_answer_t *a)
{
    char id[CHB_ID_LEN] = "";
    core_lock();
    const int slot = core_slot(ctx);
    if (slot >= 0) {
        vac_t *x = &g_vac[slot];
        const int64_t now = core_ms();
        const chb_map_state_t was = x->map_state;
        x->map_reading = false;
        if (a->result == RR_OK && a->map) {
            free(x->gz);
            x->gz = a->map;
            x->gz_len = a->map_len;
            a->map = NULL;
            x->map_seq = ++s_map_seq;
            x->map_ms = now;
            x->map_fails = 0;
            x->map_state = CHB_MAP_OK;
            x->map_next = now + (core_moves(x->v.st.phase) ? MAP_MOVING_MS : MAP_IDLE_MS);
            strlcpy(id, x->v.id, sizeof(id));
        } else {
            int wait = MAP_RETRY_MS << (x->map_fails < 4 ? x->map_fails : 4);
            x->map_fails++;
            if (a->result == RR_REFUSED) {
                x->map_state = CHB_MAP_BUSY;
                wait = MAP_BUSY_MS;
            } else {
                x->map_state = a->result == RR_NO_LINK ? CHB_MAP_OFFLINE : CHB_MAP_READING;
            }
            x->map_next = now + (wait > MAP_RETRY_MAX_MS ? MAP_RETRY_MAX_MS : wait);
            if (x->map_state != was) {
                strlcpy(id, x->v.id, sizeof(id));
            }
        }
    }
    core_unlock();
    if (id[0]) {
        core_emit(CHB_EV_MAP, id, NULL);
    }
}

void map_tick(int64_t now)
{
    for (int i = 0; i < CHB_VACS_MAX; i++) {
        core_lock();
        vac_t *x = &g_vac[i];
        const bool read = x->used && !x->map_reading && now < x->map_until && now >= x->map_next;
        void *tag = core_tag(i);
        x->map_reading |= read;
        core_unlock();
        if (read && !rr_call(i, "get_map_v1", NULL, RR_CALL_MAP, on_map, tag)) {
            rr_answer_t a = {.result = RR_NO_MEMORY};
            on_map(tag, &a);
        }
    }
}

bool chb_core_map(const char *id, uint32_t have, chb_map_t *out, chb_map_state_t *state)
{
    memset(out, 0, sizeof(*out));
    *state = CHB_MAP_NONE;
    core_lock();
    const int slot = core_find(id);
    if (slot >= 0) {
        vac_t *x = &g_vac[slot];
        const int64_t now = core_ms();
        if (now >= x->map_until && x->map_next > now + 1000) {
            x->map_next = now; // nobody looked for a while
        }
        x->map_until = now + MAP_WANTED_MS;
        *state = !x->map_state ? CHB_MAP_READING : x->map_state;
        if (x->gz && x->map_seq != have && (out->gz = malloc(x->gz_len))) {
            memcpy(out->gz, x->gz, x->gz_len);
            out->len = x->gz_len;
        }
        out->seq = x->map_seq;
        out->age_s = x->gz ? (uint32_t)((now - x->map_ms) / 1000) : 0;
    }
    core_unlock();
    return out->gz;
}

chb_rpc_t chb_core_record_map(const char *id, uint32_t begin, chb_map_t *out)
{
    memset(out, 0, sizeof(*out));
    // Firmware differs in how it wants the time.
    static const char *const FORMS[] = {"{\"start_time\":%lu}", "[%lu]"};
    wait_t w;
    chb_rpc_t r = CHB_RPC_REFUSED;
    for (int i = 0; i < 2 && r == CHB_RPC_REFUSED; i++) {
        char params[40];
        snprintf(params, sizeof(params), FORMS[i], (unsigned long)begin);
        r = wait_for(id, "get_clean_record_map", params, RR_CALL_MAP, &w);
        if (r == CHB_RPC_REFUSED) {
            cJSON_Delete(w.json);
            w.json = NULL;
        }
    }
    cJSON_Delete(w.json);
    out->gz = w.map;
    out->len = w.map_len;
    return r;
}
