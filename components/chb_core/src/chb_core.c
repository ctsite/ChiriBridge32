// SPDX-License-Identifier: GPL-3.0-or-later
//
// The robots and what they are doing. Everything here is driven by the link
// task's tick and answers; other tasks only read copies and leave wishes.

#include "chb_core.h"

#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chb_core_priv.h"
#include "chb_identity.h"
#include "chb_settings.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "core";

#define BUSY_LOCAL_MS 5000      // while it moves
#define IDLE_LOCAL_MS 30000
#define WATCHED_LOCAL_MS 10000  // idle, with a page open
#define BUSY_CLOUD_MS 10000
#define IDLE_CLOUD_MS 60000
#define LOST_MS 20000           // without a connection for so long: offline
#define PARTS_MS (60 * 60000)
#define ROOMS_MS (6 * 60 * 60000)
#define AGAIN_MS 60000          // after a read that failed
#define LISTENERS 6

vac_t *g_vac;
static SemaphoreHandle_t s_mx;
static struct {
    chb_event_cb cb;
    void *ctx;
} s_listener[LISTENERS];
static int s_listeners;
static volatile bool s_watched, s_started, s_network;
static volatile uint32_t s_failed_allocs;

void core_lock(void)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
}

void core_unlock(void)
{
    xSemaphoreGive(s_mx);
}

int64_t core_ms(void)
{
    return esp_timer_get_time() / 1000;
}

int core_find(const char *id)
{
    for (int i = 0; id && id[0] && i < CHB_VACS_MAX; i++) {
        if (g_vac[i].used && strcmp(g_vac[i].v.id, id) == 0) {
            return i;
        }
    }
    return -1;
}

void core_emit(chb_event_t ev, const char *id, const char *text)
{
    for (int i = 0; i < s_listeners; i++) {
        s_listener[i].cb(ev, id ? id : "", text ? text : "", s_listener[i].ctx);
    }
}

void chb_core_subscribe(chb_event_cb cb, void *ctx)
{
    if (s_listeners < LISTENERS) {
        s_listener[s_listeners].cb = cb;
        s_listener[s_listeners].ctx = ctx;
        s_listeners++;
    } else {
        ESP_LOGE(TAG, "Too many listeners");
    }
}

void *core_tag(int slot)
{
    return (void *)(uintptr_t)((uint32_t)g_vac[slot].gen << 8 | (uint32_t)slot);
}

int core_slot(void *tag)
{
    const uint32_t t = (uint32_t)(uintptr_t)tag;
    const int slot = (int)(t & 0xff);
    return g_vac[slot].used && g_vac[slot].gen == (uint16_t)(t >> 8) ? slot : -1;
}

bool core_moves(rr_phase_t p)
{
    return p == RR_CLEANING || p == RR_RETURNING || p == RR_MAPPING || p == RR_GOING || p == RR_DRIVEN;
}

void core_poll_soon(int slot, int ms)
{
    const int64_t at = core_ms() + ms;
    if (g_vac[slot].poll_at > at) {
        g_vac[slot].poll_at = at;
    }
}

// ---- What HomeKit shows ----------------------------------------------------------

static const char *const SHOW_NAMES[] = {
#define X(id, name) name,
    CHB_SHOWS(X)
#undef X
};

const char *chb_show_name(chb_show_ix_t i)
{
    return i < CHB_SHOW_COUNT ? SHOW_NAMES[i] : "";
}

uint32_t chb_show_possible(uint32_t caps)
{
    return CHB_SHOW_SCENES | CHB_SHOW_DOCK | CHB_SHOW_LOCATE | CHB_SHOW_IS_CLEANING | CHB_SHOW_IS_DOCKED |
           CHB_SHOW_IS_DONE | CHB_SHOW_IS_STUCK | CHB_SHOW_CARE | (caps & RR_CAP_ROOMS ? CHB_SHOW_ROOMS : 0) |
           (caps & RR_CAP_DUST ? CHB_SHOW_DUST : 0) | (caps & RR_CAP_WASH ? CHB_SHOW_WASH : 0) |
           (caps & RR_CAP_DRY ? CHB_SHOW_DRY : 0);
}

// ---- Settings ----------------------------------------------------------------------

void core_read_model(vac_t *x)
{
    const rr_features_t f = {.model = x->v.model, .features = x->features, .more = x->more, .ids = x->ids,
                             .n_ids = x->n_ids, .dock = x->dock};
    rr_model_read(&f, &x->v.can);
}

void core_save(int slot)
{
    vac_t *x = malloc(sizeof(*x));
    if (!x) {
        return;
    }
    core_lock();
    *x = g_vac[slot];
    core_unlock();
    char key[8], num[24];
    snprintf(key, sizeof(key), "u%02d", slot);
    cJSON *d = x->used ? chb_settings_load_obj(key) : NULL;
    if (d) {
        chb_json_set_str(d, "id", x->v.id);
        chb_json_set_str(d, "model", x->v.model);
        chb_json_set_str(d, "serial", x->v.serial);
        chb_json_set_str(d, "slug", x->v.slug);
        chb_json_set_num(d, "aid", x->v.aid);
        chb_json_set_str(d, "name", x->renamed ? x->v.name : NULL);
        chb_json_set_str(d, "app_name", x->app_name);
        chb_json_set_str(d, "firmware", x->v.firmware);
        chb_json_set_str(d, "ip", x->v.ip);
        chb_json_set_bool(d, "shared", x->v.shared);
        snprintf(num, sizeof(num), "%" PRIu64, x->features);
        chb_json_set_str(d, "features", num);
        chb_json_set_str(d, "more_features", x->more);
        cJSON *a = cJSON_CreateArray();
        for (int i = 0; i < x->n_ids; i++) {
            cJSON_AddItemToArray(a, cJSON_CreateNumber(x->ids[i]));
        }
        chb_json_set_item(d, "feature_ids", a);
        chb_json_set_num(d, "dock", x->dock);
        a = cJSON_CreateArray();
        for (int i = 0; i < CHB_SHOW_COUNT; i++) {
            if (x->v.show & 1u << i) {
                cJSON_AddItemToArray(a, cJSON_CreateString(SHOW_NAMES[i]));
            }
        }
        chb_json_set_item(d, "show", a);
        a = cJSON_CreateArray();
        for (int i = 0; i < x->rooms.n; i++) {
            cJSON *r = cJSON_CreateArray();
            cJSON_AddItemToArray(r, cJSON_CreateNumber(x->rooms.room[i].id));
            cJSON_AddItemToArray(r, cJSON_CreateString(x->rooms.room[i].name));
            cJSON_AddItemToArray(a, r);
        }
        chb_json_set_item(d, "rooms", a);
        chb_settings_save(key, d);
        cJSON_Delete(d);
    }
    memset(x->local_key, 0, sizeof(x->local_key));
    free(x);
}

static void reset_state(vac_t *x)
{
    memset(&x->v.st, 0, sizeof(x->v.st));
    x->v.st.phase = RR_OFFLINE;
    x->v.st.battery = x->v.st.fan = x->v.st.water = x->v.st.route = x->v.st.progress = x->v.st.map = -1;
    x->v.st.dock = x->dock;
    for (int i = 0; i < RR_PARTS; i++) {
        x->v.parts[i] = -1;
    }
}

static void load_one(const char *key, void *ctx)
{
    (void)ctx;
    const int slot = chb_settings_is_vac_key(key) ? atoi(key + 1) : CHB_VACS_MAX;
    if (slot >= CHB_VACS_MAX) {
        return;
    }
    cJSON *d = chb_settings_load(key);
    const char *id = chb_json_str(d, "id", "");
    if (!id[0]) {
        cJSON_Delete(d);
        return;
    }
    vac_t *x = &g_vac[slot];
    x->used = true;
    x->gen = 1;
    strlcpy(x->v.id, id, sizeof(x->v.id));
    strlcpy(x->v.model, chb_json_str(d, "model", ""), sizeof(x->v.model));
    strlcpy(x->v.serial, chb_json_str(d, "serial", ""), sizeof(x->v.serial));
    strlcpy(x->v.slug, chb_json_str(d, "slug", id), sizeof(x->v.slug));
    x->v.aid = (uint16_t)chb_json_num(d, "aid", 0);
    strlcpy(x->app_name, chb_json_str(d, "app_name", ""), sizeof(x->app_name));
    const char *name = chb_json_str(d, "name", "");
    x->renamed = name[0];
    strlcpy(x->v.name, name[0] ? name : x->app_name, sizeof(x->v.name));
    strlcpy(x->v.firmware, chb_json_str(d, "firmware", ""), sizeof(x->v.firmware));
    strlcpy(x->v.ip, chb_json_str(d, "ip", ""), sizeof(x->v.ip));
    x->v.shared = chb_json_bool(d, "shared", false);
    x->features = strtoull(chb_json_str(d, "features", "0"), NULL, 10);
    strlcpy(x->more, chb_json_str(d, "more_features", ""), sizeof(x->more));
    const cJSON *e;
    cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(d, "feature_ids")) {
        if (cJSON_IsNumber(e) && x->n_ids < RR_FEATURE_IDS_MAX) {
            x->ids[x->n_ids++] = (uint16_t)e->valueint;
        }
    }
    x->dock = (int)chb_json_num(d, "dock", -1);
    cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(d, "show")) {
        for (int i = 0; cJSON_IsString(e) && i < CHB_SHOW_COUNT; i++) {
            x->v.show |= strcmp(e->valuestring, SHOW_NAMES[i]) == 0 ? 1u << i : 0;
        }
    }
    cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(d, "rooms")) {
        const cJSON *n = cJSON_GetArrayItem(e, 0), *s = cJSON_GetArrayItem(e, 1);
        if (cJSON_IsNumber(n) && cJSON_IsString(s) && x->rooms.n < CHB_ROOMS_MAX) {
            chb_room_t *r = &x->rooms.room[x->rooms.n++];
            r->id = (uint16_t)n->valueint;
            chb_utf8_cut(r->name, sizeof(r->name), s->valuestring);
        }
    }
    cJSON_Delete(d);
    core_read_model(x);
    reset_state(x);
}

// ---- Reading a robot ---------------------------------------------------------------------

static void set_phase_offline(int slot)
{
    core_lock();
    vac_t *x = &g_vac[slot];
    const bool was = x->used && x->v.st.phase != RR_OFFLINE;
    char id[CHB_ID_LEN];
    strlcpy(id, x->v.id, sizeof(id));
    if (was) {
        x->v.st.phase = RR_OFFLINE;
        x->v.room = 0;
        ESP_LOGW(TAG, "%s doesn't answer", x->v.slug);
    }
    core_unlock();
    if (was) {
        core_emit(CHB_EV_STATE, id, NULL);
    }
}

static bool ended_well(const vac_t *x, const rr_status_t *now)
{
    if (!x->v.st.cleaning || now->cleaning || x->stopped || now->error || !x->v.seen) {
        return false;
    }
    return now->phase == RR_RETURNING || rr_phase_docked(now->phase);
}

static void on_status(void *ctx, rr_answer_t *a)
{
    core_lock();
    const int slot = core_slot(ctx);
    if (slot < 0) {
        core_unlock();
        return;
    }
    vac_t *x = &g_vac[slot];
    const int64_t now = core_ms();
    x->polling = false;
    rr_status_t st;
    if (a->result != RR_OK || !rr_status_read(a->json, &st)) {
        const bool gone = a->result == RR_NO_LINK || a->result == RR_TIMEOUT ? ++x->misses >= 2 : false;
        x->poll_at = now + (x->misses > 3 ? AGAIN_MS : BUSY_LOCAL_MS);
        core_unlock();
        if (gone) {
            set_phase_offline(slot);
        }
        return;
    }
    x->misses = 0;
    if (st.dock < 0) {
        st.dock = x->dock;
    }
    char id[CHB_ID_LEN];
    strlcpy(id, x->v.id, sizeof(id));
    const bool back = x->v.st.phase == RR_OFFLINE;
    const bool done = ended_well(x, &st);
    bool save = false, info = false;
    if (done) {
        x->v.done_s = (uint32_t)(now / 1000);
        x->parts_at = now + 5000;
        ESP_LOGI(TAG, "%s finished cleaning", x->v.slug);
    }
    if (st.cleaning && !x->v.st.cleaning) {
        x->stopped = false;
    }
    if (st.dock != x->dock) {
        x->dock = st.dock;
        core_read_model(x);
        save = info = true;
    }
    if (x->v.seen && st.map != x->v.st.map) {
        x->rooms_at = now + 2000; // another floor
        x->map_next = 0;
    }
    int room = x->v.room;
    if (st.cleaning == 3) {
        room = x->one_room;
    } else {
        room = 0;
        if (now > x->one_room_ms + 30000) {
            x->one_room = 0;
        }
    }
    const bool changed = back || done || !x->v.seen || room != x->v.room || a->local != x->v.local ||
                         memcmp(&st, &x->v.st, sizeof(st)) != 0;
    if (core_moves(st.phase) && !core_moves(x->v.st.phase)) {
        x->map_next = 0;
    }
    x->v.st = st;
    x->v.room = room;
    x->v.seen = true;
    x->v.local = a->local;
    x->v.seen_s = (uint32_t)(now / 1000);
    const bool busy = core_moves(st.phase) || st.phase == RR_BUSY;
    int next = a->local ? (busy ? BUSY_LOCAL_MS : s_watched ? WATCHED_LOCAL_MS : IDLE_LOCAL_MS)
                        : (busy ? BUSY_CLOUD_MS : IDLE_CLOUD_MS);
    // A wish for an earlier read that came in meanwhile stands, even one whose
    // time has passed: the answer may be older than what the wish was about.
    if (x->poll_at > now + next) {
        x->poll_at = now + next;
    }
    core_unlock();
    if (save) {
        core_save(slot);
    }
    if (info) {
        core_emit(CHB_EV_INFO, id, NULL);
    }
    if (changed) {
        core_emit(CHB_EV_STATE, id, NULL);
    }
}

static void on_parts(void *ctx, rr_answer_t *a)
{
    int left[RR_PARTS];
    core_lock();
    const int slot = core_slot(ctx);
    const bool ok = slot >= 0 && a->result == RR_OK && rr_parts_read(a->json, left);
    char id[CHB_ID_LEN] = "";
    if (slot >= 0) {
        vac_t *x = &g_vac[slot];
        x->parts_busy = false;
        x->parts_at = core_ms() + (ok || a->result == RR_UNKNOWN ? PARTS_MS : AGAIN_MS);
        if (ok && memcmp(left, x->v.parts, sizeof(left)) != 0) {
            memcpy(x->v.parts, left, sizeof(left));
            strlcpy(id, x->v.id, sizeof(id));
        }
    }
    core_unlock();
    if (id[0]) {
        core_emit(CHB_EV_STATE, id, NULL);
    }
}

// ---- Rooms

static const char *old_name(const chb_rooms_t *r, int id)
{
    char none[16];
    snprintf(none, sizeof(none), "Room %d", id);
    for (int i = 0; i < r->n; i++) {
        if (r->room[i].id == id && strcmp(r->room[i].name, none) != 0) {
            return r->room[i].name;
        }
    }
    return NULL;
}

static bool unnamed(const chb_room_t *r)
{
    char none[16];
    snprintf(none, sizeof(none), "Room %d", r->id);
    return strcmp(r->name, none) == 0;
}

// Newer firmware lists the names with the floors; for a robot someone
// shared they are nowhere else.
static void on_floors(void *ctx, rr_answer_t *a)
{
    bool changed = false;
    char id[CHB_ID_LEN] = "";
    core_lock();
    const int slot = core_slot(ctx);
    if (slot >= 0 && a->result == RR_OK) {
        vac_t *x = &g_vac[slot];
        strlcpy(id, x->v.id, sizeof(id));
        const cJSON *o = cJSON_IsArray(a->json) ? a->json->child : a->json, *m, *r;
        cJSON_ArrayForEach(m, cJSON_GetObjectItemCaseSensitive(o, "map_info")) {
            if ((int)chb_json_num(m, "mapFlag", -1) != x->v.st.map) {
                continue;
            }
            cJSON_ArrayForEach(r, cJSON_GetObjectItemCaseSensitive(m, "rooms")) {
                const int n = (int)chb_json_num(r, "id", -1);
                const char *name = chb_json_str(r, "iot_name", "");
                for (int i = 0; name[0] && i < x->rooms.n; i++) {
                    if (x->rooms.room[i].id == n && unnamed(&x->rooms.room[i])) {
                        chb_utf8_cut(x->rooms.room[i].name, sizeof(x->rooms.room[i].name), name);
                        changed = true;
                    }
                }
            }
        }
    }
    core_unlock();
    if (changed) {
        core_save(slot);
        core_emit(CHB_EV_ROOMS, id, NULL);
    }
}

static void on_rooms(void *ctx, rr_answer_t *a)
{
    chb_rooms_t *now = calloc(1, sizeof(*now));
    bool changed = false, ask = false;
    char id[CHB_ID_LEN] = "";
    core_lock();
    const int slot = core_slot(ctx);
    if (slot >= 0) {
        vac_t *x = &g_vac[slot];
        x->rooms_busy = false;
        const bool ok = now && a->result == RR_OK && cJSON_IsArray(a->json);
        x->rooms_at = core_ms() + (ok || a->result == RR_UNKNOWN ? ROOMS_MS : AGAIN_MS);
        strlcpy(id, x->v.id, sizeof(id));
        const cJSON *list = ok ? a->json : NULL, *e;
        cJSON_ArrayForEach(e, list) {
            const cJSON *n = cJSON_GetArrayItem(e, 0), *iot = cJSON_GetArrayItem(e, 1);
            if (!cJSON_IsNumber(n) || now->n == CHB_ROOMS_MAX) {
                continue;
            }
            char key[24] = "";
            if (cJSON_IsString(iot)) {
                strlcpy(key, iot->valuestring, sizeof(key));
            } else if (cJSON_IsNumber(iot)) {
                snprintf(key, sizeof(key), "%.0f", iot->valuedouble);
            }
            chb_room_t *r = &now->room[now->n++];
            r->id = (uint16_t)n->valueint;
            const char *name = account_room(key);
            name = name[0] ? name : old_name(&x->rooms, r->id);
            if (name) {
                chb_utf8_cut(r->name, sizeof(r->name), name);
            } else {
                snprintf(r->name, sizeof(r->name), "Room %u", r->id);
                ask = true;
            }
        }
        if (ok && memcmp(now, &x->rooms, sizeof(*now)) != 0) {
            x->rooms = *now;
            changed = true;
        }
    }
    core_unlock();
    free(now);
    if (changed) {
        core_save(slot);
        core_emit(CHB_EV_ROOMS, id, NULL);
    }
    if (ask) {
        rr_call(slot, "get_multi_maps_list", NULL, 0, on_floors, ctx);
    }
}

// ---- What it can do

static void on_init_status(void *ctx, rr_answer_t *a)
{
    char id[CHB_ID_LEN] = "";
    core_lock();
    const int slot = core_slot(ctx);
    if (slot >= 0) {
        vac_t *x = &g_vac[slot];
        x->init_busy = false;
        const cJSON *o = cJSON_IsArray(a->json) ? a->json->child : a->json;
        const bool ok = a->result == RR_OK && cJSON_IsObject(o);
        x->init_at = ok || a->result == RR_UNKNOWN ? INT64_MAX : core_ms() + AGAIN_MS;
        if (ok) {
            const rr_model_t was = x->v.can;
            // cJSON keeps numbers as doubles: enough for the 53 low bits.
            const double f = chb_json_num(o, "new_feature_info", 0);
            if (f > 0) {
                x->features = (uint64_t)f;
            }
            const int newer = rr_sched_newer(o);
            x->sched = newer < 0 ? x->sched : newer ? SCHED_NEWER : SCHED_OLDER;
            const char *more = chb_json_str(o, "new_feature_info_str", "");
            if (more[0] && strlen(more) < sizeof(x->more)) {
                strcpy(x->more, more);
            }
            const cJSON *list = cJSON_GetObjectItemCaseSensitive(o, "feature_info"), *e;
            if (cJSON_IsArray(list)) {
                x->n_ids = 0;
                cJSON_ArrayForEach(e, list) {
                    if (cJSON_IsNumber(e) && x->n_ids < RR_FEATURE_IDS_MAX) {
                        x->ids[x->n_ids++] = (uint16_t)e->valueint;
                    }
                }
            }
            core_read_model(x);
            if (memcmp(&was, &x->v.can, sizeof(was)) != 0) {
                strlcpy(id, x->v.id, sizeof(id));
            }
        }
    }
    core_unlock();
    if (id[0]) {
        core_save(slot);
        core_emit(CHB_EV_INFO, id, NULL);
    }
}

// ---- The link's events -----------------------------------------------------------------------

static void on_link(void *ctx, int slot, bool local)
{
    (void)ctx;
    core_lock();
    vac_t *x = &g_vac[slot];
    if (x->used && local) {
        x->misses = 0;
        core_poll_soon(slot, 0);
    }
    core_unlock();
}

static void on_said(void *ctx, int slot, const cJSON *dps)
{
    (void)ctx;
    (void)dps; // the whole state is read instead: these say too little
    core_lock();
    if (g_vac[slot].used) {
        core_poll_soon(slot, 300);
    }
    core_unlock();
}

static void on_address(void *ctx, int slot, const char *ip, const cJSON *info)
{
    (void)ctx;
    (void)info;
    char id[CHB_ID_LEN] = "";
    core_lock();
    vac_t *x = &g_vac[slot];
    if (x->used && strcmp(x->v.ip, ip) != 0) {
        strlcpy(x->v.ip, ip, sizeof(x->v.ip));
        strlcpy(id, x->v.id, sizeof(id));
    }
    core_unlock();
    if (id[0]) {
        core_save(slot);
        core_emit(CHB_EV_INFO, id, NULL);
    }
}

static void on_cloud(void *ctx, bool connected, bool refused)
{
    (void)ctx;
    if (connected) {
        core_lock();
        for (int i = 0; i < CHB_VACS_MAX; i++) {
            if (g_vac[i].used && g_vac[i].v.st.phase == RR_OFFLINE) {
                core_poll_soon(i, 0);
            }
        }
        core_unlock();
    }
    account_cloud(connected, refused);
}

static void ask(int slot, const char *method, rr_answer_cb cb)
{
    void *tag = core_tag(slot);
    if (!rr_call(slot, method, NULL, 0, cb, tag)) {
        rr_answer_t a = {.result = RR_NO_MEMORY};
        cb(tag, &a);
    }
}

static void on_tick(void *ctx)
{
    (void)ctx;
    const int64_t now = core_ms();
    for (int i = 0; i < CHB_VACS_MAX; i++) {
        core_lock();
        vac_t *x = &g_vac[i];
        const bool link = rr_link_local(i) || rr_link_cloud();
        if (!x->used) {
            core_unlock();
            continue;
        }
        if (link) {
            x->lost_at = 0;
        } else if (!x->lost_at) {
            x->lost_at = now + LOST_MS;
        }
        const bool lost = x->lost_at && now >= x->lost_at;
        const bool poll = link && !x->polling && now >= x->poll_at;
        // The rest waits until it answers, and asks one thing at a time.
        const bool there = link && x->v.st.phase != RR_OFFLINE;
        const bool init = there && !x->init_busy && now >= x->init_at;
        const bool rooms = there && !init && !x->rooms_busy && now >= x->rooms_at && (x->v.can.caps & RR_CAP_ROOMS);
        const bool parts = there && !init && !rooms && !x->parts_busy && now >= x->parts_at;
        const bool dock = x->dock_at && now >= x->dock_at;
        x->polling |= poll;
        if (poll) {
            x->poll_at = INT64_MAX; // a wish that comes in before the answer sets it again
        }
        x->init_busy |= init;
        x->rooms_busy |= rooms;
        x->parts_busy |= parts;
        core_unlock();
        if (lost) {
            set_phase_offline(i);
        }
        if (dock) {
            core_dock_again(i);
        }
        if (poll) {
            ask(i, "get_status", on_status);
        }
        if (init) {
            ask(i, "app_get_init_status", on_init_status);
        }
        if (rooms) {
            ask(i, "get_room_mapping", on_rooms);
        }
        if (parts) {
            ask(i, "get_consumable", on_parts);
        }
    }
    map_tick(now);
    account_tick(now);
}

// ---- What the others ask ---------------------------------------------------------------------------

int chb_core_vacs(char ids[CHB_VACS_MAX][CHB_ID_LEN])
{
    int n = 0;
    uint32_t last = 0;
    core_lock();
    for (;;) {
        // The accessory ID grows with every robot added.
        int next = -1;
        for (int i = 0; i < CHB_VACS_MAX; i++) {
            if (g_vac[i].used && g_vac[i].v.aid > last && (next < 0 || g_vac[i].v.aid < g_vac[next].v.aid)) {
                next = i;
            }
        }
        if (next < 0) {
            break;
        }
        last = g_vac[next].v.aid;
        strlcpy(ids[n++], g_vac[next].v.id, CHB_ID_LEN);
    }
    core_unlock();
    return n;
}

bool chb_core_vac(const char *id, chb_vac_t *out)
{
    core_lock();
    const int i = core_find(id);
    if (i >= 0) {
        *out = g_vac[i].v;
    }
    core_unlock();
    return i >= 0;
}

bool chb_core_vac_by_slug(const char *slug, chb_vac_t *out)
{
    bool found = false;
    core_lock();
    for (int i = 0; i < CHB_VACS_MAX && !found; i++) {
        if (g_vac[i].used && strcmp(g_vac[i].v.slug, slug) == 0) {
            *out = g_vac[i].v;
            found = true;
        }
    }
    core_unlock();
    return found;
}

void chb_core_rooms(const char *id, chb_rooms_t *out)
{
    memset(out, 0, sizeof(*out));
    core_lock();
    const int i = core_find(id);
    if (i >= 0) {
        *out = g_vac[i].rooms;
    }
    core_unlock();
}

esp_err_t chb_core_rename(const char *id, const char *name)
{
    core_lock();
    const int i = core_find(id);
    if (i >= 0) {
        vac_t *x = &g_vac[i];
        x->renamed = name[0];
        chb_utf8_cut(x->v.name, sizeof(x->v.name), name[0] ? name : x->app_name);
    }
    core_unlock();
    if (i < 0) {
        return ESP_ERR_NOT_FOUND;
    }
    core_save(i);
    core_emit(CHB_EV_INFO, id, NULL);
    return ESP_OK;
}

esp_err_t chb_core_set_show(const char *id, uint32_t show)
{
    core_lock();
    const int i = core_find(id);
    if (i >= 0) {
        g_vac[i].v.show = show & chb_show_possible(g_vac[i].v.can.caps);
    }
    core_unlock();
    if (i < 0) {
        return ESP_ERR_NOT_FOUND;
    }
    core_save(i);
    core_emit(CHB_EV_INFO, id, NULL);
    return ESP_OK;
}

esp_err_t chb_core_remove(const char *id)
{
    char key[8];
    core_lock();
    const int i = core_find(id);
    if (i >= 0) {
        vac_t *x = &g_vac[i];
        ESP_LOGI(TAG, "%s was removed", x->v.slug);
        free(x->gz);
        const uint16_t gen = x->gen;
        memset(x, 0, sizeof(*x));
        x->gen = gen;
    }
    core_unlock();
    if (i < 0) {
        return ESP_ERR_NOT_FOUND;
    }
    rr_link_robot(i, NULL, NULL, NULL);
    snprintf(key, sizeof(key), "u%02d", i);
    chb_settings_erase(key);
    account_keys_save();
    core_emit(CHB_EV_LIST, NULL, NULL);
    return ESP_OK;
}

// Puts a robot of the account into a free slot; its fields are set. With
// the lock, by chb_core_add().
esp_err_t core_adopt(const vac_t *from, int *slot)
{
    int i = 0;
    while (i < CHB_VACS_MAX && g_vac[i].used) {
        i++;
    }
    if (i == CHB_VACS_MAX) {
        return ESP_ERR_NO_MEM;
    }
    vac_t *x = &g_vac[i];
    const uint16_t gen = (uint16_t)(x->gen + 1);
    *x = *from;
    x->used = true;
    x->gen = gen;
    // Other robots may have the same name.
    char slug[sizeof(x->v.slug)];
    chb_slug(x->v.id, x->v.name, slug, sizeof(slug) - 3);
    strcpy(x->v.slug, slug);
    for (unsigned n = 2, k = 0; k < CHB_VACS_MAX; k++) {
        if (k != (unsigned)i && g_vac[k].used && strcmp(g_vac[k].v.slug, x->v.slug) == 0) {
            snprintf(x->v.slug, sizeof(x->v.slug), "%.29s_%u", slug, n++ % 10);
            k = UINT_MAX;
        }
    }
    core_read_model(x);
    reset_state(x);
    *slot = i;
    return ESP_OK;
}

void chb_core_watch(bool watching)
{
    if (watching && !s_watched) {
        core_lock();
        for (int i = 0; i < CHB_VACS_MAX; i++) {
            if (g_vac[i].used) {
                core_poll_soon(i, 0);
            }
        }
        core_unlock();
    }
    s_watched = watching;
}

void chb_core_alloc_failed(void)
{
    s_failed_allocs++;
}

void chb_core_local_ids(char *out, size_t len)
{
    out[0] = '\0';
    core_lock();
    for (int i = 0; i < CHB_VACS_MAX; i++) {
        if (g_vac[i].used && rr_link_local(i)) {
            if (out[0]) {
                strlcat(out, ",", len);
            }
            strlcat(out, g_vac[i].v.id, len);
        }
    }
    core_unlock();
}

esp_err_t chb_core_init(void)
{
    s_mx = xSemaphoreCreateMutex();
    g_vac = calloc(CHB_VACS_MAX, sizeof(*g_vac));
    if (!s_mx || !g_vac) {
        return ESP_ERR_NO_MEM;
    }
    chb_settings_foreach("u", load_one, NULL);
    account_init();
    int n = 0;
    for (int i = 0; i < CHB_VACS_MAX; i++) {
        n += g_vac[i].used;
    }
    ESP_LOGI(TAG, "%d robot%s", n, n == 1 ? "" : "s");
    return ESP_OK;
}

esp_err_t chb_core_start(void)
{
    if (!heap_caps_get_total_size(MALLOC_CAP_SPIRAM)) {
        ESP_LOGE(TAG, "This board has no PSRAM that works: no robots");
        return ESP_OK; // the page says so
    }
    const rr_link_events_t ev = {.link = on_link, .said = on_said, .address = on_address, .cloud = on_cloud,
                                 .tick = on_tick};
    esp_err_t err = rr_link_start(&ev, NULL);
    if (err != ESP_OK) {
        return err;
    }
    for (int i = 0; i < CHB_VACS_MAX; i++) {
        if (g_vac[i].used) {
            rr_link_robot(i, g_vac[i].v.id, g_vac[i].local_key, g_vac[i].v.ip);
        }
    }
    account_start();
    s_started = true;
    if (s_network) {
        chb_core_network_up();
    }
    return ESP_OK;
}

void chb_core_network_up(void)
{
    s_network = true; // it may come before chb_core_start()
    if (s_started) {
        rr_link_network_up();
        account_network_up();
    }
}
