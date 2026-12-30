// SPDX-License-Identifier: GPL-3.0-or-later
//
// The HAP bridge. HomeKit has no robot vacuum, so each robot is a bridged
// accessory made of what HomeKit does have, under the accessory ID the core
// gave it:
//
//   always    Fanv2: Active cleans and sends home, Rotation Speed is the
//             suction. Battery.
//   chosen    CHB_SHOW_*, all linked to that fan: Fanv2 for each room,
//             Switch for each routine and for what the robot and its dock
//             can do, sensors, and the filter's life.
//
// hk_robot.c decides which services there are, their numbers, and what they
// show; this file is their HAP side. An accessory whose services or texts
// change is built anew under the same ID, without a restart.
//
// HAP's server calls the read and write callbacks from its own task; the
// robots' news and everything that takes time are handled in hap_task.
// s_lock guards what both use. The core's functions that don't wait may be
// called with it held: the core calls on_core without a lock of its own,
// and on_core takes none here.

#include "chb_homekit.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hap.h"
#include "hap_apple_chars.h"
#include "hap_apple_servs.h"
#include "hap_platform_httpd.h"
#include "chb_core.h"
#include "chb_identity.h"
#include "chb_net.h"
#include "chb_ota.h"
#include "chb_settings.h"
#include "hk_robot.h"

static const char *TAG = "hap";

// The name Home shows for one of several services; the SDK has no name for it.
#define CHAR_UUID_CONFIGURED_NAME "E3"

// Part of what tells one database from another: raise it when an accessory
// gets other services or characteristics from the same choices.
#define LAYOUT 1

#define NEVER INT64_MAX
#define SETTLE_MS 1500                 // rooms, their names and routines often change together
#define UNSEEN_MS 30000                // a robot not heard of since the start may still come
#define MOMENT_MS 1000                 // how long a switch without a state stays on
#define RETRY_GAP_MS (5 * 60 * 1000)   // before an accessory there was no memory for is tried again
#define FILTER_DUE 5                   // percent left, as on the web page
#define BATTERY_LOW 20

// HAP keeps changed values in a queue and drops what doesn't fit, and one
// message to a controller holds 1024 bytes, about 24 values. So values go
// out a few at a time; the rest of the queue is for writes from the Home app.
#define EVENTS_MAX 20
#define EVENTS_ROUND 8
#define EVENTS_GAP_MS 100

typedef struct {
    hap_serv_t *serv;
    uint8_t kind;    // CHB_SHOW_IX_*
    uint32_t key;    // the room or the routine
    int64_t off_at;  // a switch that goes off by itself, 0: it isn't on
} hk_part_t;

// What HAP has of a robot; made anew when it changes.
typedef struct {
    hap_acc_t *acc;
    hap_serv_t *main, *battery;
    int n;
    hk_part_t part[HK_PARTS_MAX];
    bool failed;     // something couldn't be created (no memory)
} hk_acc_t;

typedef struct {
    char id[CHB_ID_LEN];
    uint16_t aid;
    hk_acc_t *a;
    uint32_t shape;  // of the plan it was built from
    uint32_t show;   // the choices in it
    chb_rooms_t rooms;
    bool offline, seen;
    hk_robot_t r;
} hk_vac_t;

static hk_vac_t *s_vacs[CHB_VACS_MAX];
static int s_n;
static chb_vac_t *s_look;            // with s_lock: a fresh copy of a robot
static cJSON *s_names;               // with s_lock: "aid.iid" of a service, the name it got in Home
static bool s_names_changed;
static SemaphoreHandle_t s_lock;
static TaskHandle_t s_task;
static bool s_started;
static int64_t s_start_ms;
static bool s_hap_init;              // hap_init ran: HAP can't be set up a second time
static volatile bool s_pairing_shut; // HAP closed pairing mode: 10 minutes passed unpaired

// What hap_task is told
#define EV_LOOK 1u    // a state changed
#define EV_LIST 2u    // robots, names, choices, rooms or routines may have
#define EV_REFUSED 4u // s_refused
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static struct {
    char id[CHB_ID_LEN];
    char what[24];
} s_refused;

// Internal RAM HomeKit takes: its tasks, sockets and the bridge accessory,
// with some room on top; then the names of a robot's services, the only
// part of an accessory that isn't in PSRAM.
#define HK_MEM_BASE (36 * 1024)
#define HK_MEM_PER_VAC 2048
static char s_code[11];
static char s_setup_id[5];
static bool s_factory;

_Static_assert(HK_PARTS_MAX + 3 <= 100, "HomeKit allows 100 services for an accessory");
_Static_assert(CHB_VACS_MAX + 1 <= 150, "HomeKit allows 150 accessories on a bridge");

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

// The HAP library takes a block of about 100 bytes for each characteristic,
// and malloc() puts blocks that small into internal RAM; a robot with many
// rooms and routines has hundreds. The linker sends its allocations here
// (CMakeLists.txt): PSRAM first, internal RAM when there is none.
void *__wrap_hap_platform_memory_malloc(size_t size)
{
    return heap_caps_malloc_prefer(size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

void *__wrap_hap_platform_memory_calloc(size_t n, size_t size)
{
    return heap_caps_calloc_prefer(n, size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                   MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

static void *big_calloc(size_t size)
{
    return __wrap_hap_platform_memory_calloc(1, size);
}

static void lock(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGive(s_lock);
}

static void tell(uint32_t what)
{
    if (s_task) {
        xTaskNotify(s_task, what, eSetBits);
    }
}

// ---- Setup code -------------------------------------------------------------------

// HAP's Firmware Revision is "x[.y[.z]]", numbers only, so a beta
// ("0.5.0-beta.1") reports its release numbers ("0.5.0").
static char *fw_rev(void)
{
    static char rev[24];
    if (!rev[0]) {
        const char *v = chb_ota_version();
        size_t n = strcspn(v, "-+");
        snprintf(rev, sizeof(rev), "%.*s", (int)(n < sizeof(rev) ? n : sizeof(rev) - 1), v);
    }
    return rev;
}

static bool code_ok(const char d[8])
{
    bool same = true;
    for (int i = 1; i < 8; i++) {
        same &= d[i] == d[0];
    }
    return !same && memcmp(d, "12345678", 8) != 0 && memcmp(d, "87654321", 8) != 0;
}

static void load_codes(void)
{
    char src[8] = "";
    if (chb_fctry_get_str("hk_code", s_code, sizeof(s_code)) && strlen(s_code) == 10 &&
        chb_fctry_get_str("hk_id", s_setup_id, sizeof(s_setup_id)) && strlen(s_setup_id) == 4) {
        s_factory = !(chb_fctry_get_str("hk_src", src, sizeof(src)) && strcmp(src, "gen") == 0);
        return;
    }
    char d[8];
    do {
        for (int i = 0; i < 8; i++) {
            d[i] = (char)('0' + esp_random() % 10);
        }
    } while (!code_ok(d));
    snprintf(s_code, sizeof(s_code), "%.3s-%.2s-%.3s", d, d + 3, d + 5);
    static const char alnum[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    for (int i = 0; i < 4; i++) {
        s_setup_id[i] = alnum[esp_random() % 36];
    }
    s_setup_id[4] = '\0';
    if (chb_fctry_set_str("hk_code", s_code) != ESP_OK || chb_fctry_set_str("hk_id", s_setup_id) != ESP_OK ||
        chb_fctry_set_str("hk_src", "gen") != ESP_OK) {
        ESP_LOGE(TAG, "HomeKit setup code could not be stored; it will change at the next start");
    }
    s_factory = false;
    ESP_LOGI(TAG, "New HomeKit setup code made for this bridge");
}

// ---- Names given in the Home app ----------------------------------------------------
//
// Home writes a service's new name to the accessory and shows what it reads
// there later, so the name has to outlast a restart. Kept by accessory and
// instance ID, which are never used for anything else.

#define NAMES_DOC "hk_names"
#define NAMES_MAX 200

static void name_key(char key[24], uint16_t aid, uint32_t iid)
{
    snprintf(key, 24, "%u.%lu", aid, (unsigned long)iid);
}

// With s_lock. "" or the name it has anyway takes the given one back.
static void give_name(uint16_t aid, hap_serv_t *s, const char *name)
{
    hap_char_t *own = hap_serv_get_char_by_uuid(s, HAP_CHAR_UUID_NAME);
    const char *without = own ? hap_char_get_val(own)->s : NULL;
    if (!s_names || !name) {
        return;
    }
    char key[24], cut[CHB_NAME_LEN];
    name_key(key, aid, hap_serv_get_iid(s));
    chb_utf8_cut(cut, sizeof(cut), name);
    const char *was = chb_json_str(s_names, key, "");
    const char *now = without && strcmp(cut, without) == 0 ? "" : cut;
    if (strcmp(was, now) != 0 && (was[0] || cJSON_GetArraySize(s_names) < NAMES_MAX)) {
        chb_json_set_str(s_names, key, now[0] ? now : NULL);
        s_names_changed = true;
    }
}

// With s_lock. The names of an accessory that is gone.
static void forget_names(uint16_t aid)
{
    char start[8];
    const size_t n = (size_t)snprintf(start, sizeof(start), "%u.", aid);
    for (cJSON *it = s_names ? s_names->child : NULL, *next; it; it = next) {
        next = it->next;
        if (strncmp(it->string, start, n) == 0) {
            cJSON_Delete(cJSON_DetachItemViaPointer(s_names, it));
            s_names_changed = true;
        }
    }
}

static void save_names(void)
{
    lock();
    cJSON *copy = s_names_changed ? cJSON_Duplicate(s_names, true) : NULL;
    s_names_changed = s_names_changed && !copy;
    unlock();
    if (copy) {
        chb_settings_save(NAMES_DOC, copy); // it logs what goes wrong
        cJSON_Delete(copy);
    }
}

// ---- Values ---------------------------------------------------------------------------
//
// Each sets a value only when it differs, so a round that ran out of room
// for events is finished by the next.

static int s_events; // that still fit in this round
static bool s_more;

static bool may_change(void)
{
    if (s_events > 0) {
        s_events--;
        return true;
    }
    s_more = true;
    return false;
}

static void set_float(hap_serv_t *s, const char *uuid, float v)
{
    hap_char_t *hc = hap_serv_get_char_by_uuid(s, uuid);
    if (hc && fabsf(hap_char_get_val(hc)->f - v) >= 0.01f && may_change()) {
        hap_char_update_val(hc, &(hap_val_t){.f = v});
    }
}

static void set_u8(hap_serv_t *s, const char *uuid, uint8_t v)
{
    hap_char_t *hc = hap_serv_get_char_by_uuid(s, uuid);
    if (hc && hap_char_get_val(hc)->u != v && may_change()) {
        hap_char_update_val(hc, &(hap_val_t){.u = v});
    }
}

static void set_bool(hap_serv_t *s, const char *uuid, bool v)
{
    hap_char_t *hc = hap_serv_get_char_by_uuid(s, uuid);
    if (hc && hap_char_get_val(hc)->b != v && may_change()) {
        hap_char_update_val(hc, &(hap_val_t){.b = v});
    }
}

// 0 inactive, 1 idle, 2 blowing air. Idle: washing the mop, charging before
// it goes on, paused, or not there yet.
static uint8_t fan_state(bool active, const rr_status_t *st)
{
    return !active ? 0 : st->phase == RR_CLEANING ? 2 : 1;
}

static void show_part(const hk_vac_t *h, hk_part_t *p, const chb_vac_t *v, int64_t now)
{
    const rr_status_t *st = &v->st;
    hap_serv_t *s = p->serv;
    switch (p->kind) {
    case CHB_SHOW_IX_ROOMS: {
        const bool on = hk_room(&h->r, (uint16_t)p->key);
        set_u8(s, HAP_CHAR_UUID_ACTIVE, on);
        set_u8(s, HAP_CHAR_UUID_CURRENT_FAN_STATE,
               on && !hk_room_runs(&h->r, (uint16_t)p->key) ? 1 : fan_state(on, st));
        break;
    }
    case CHB_SHOW_IX_SCENES:
    case CHB_SHOW_IX_DOCK:
    case CHB_SHOW_IX_LOCATE:
        if (now >= p->off_at) {
            p->off_at = 0;
            set_bool(s, HAP_CHAR_UUID_ON, false);
        }
        break;
    case CHB_SHOW_IX_DUST:
        set_bool(s, HAP_CHAR_UUID_ON, h->r.on[HK_DUST]);
        break;
    case CHB_SHOW_IX_WASH:
        set_bool(s, HAP_CHAR_UUID_ON, h->r.on[HK_WASH]);
        break;
    case CHB_SHOW_IX_DRY:
        set_bool(s, HAP_CHAR_UUID_ON, h->r.on[HK_DRY]);
        break;
    case CHB_SHOW_IX_IS_DONE:
        set_bool(s, HAP_CHAR_UUID_MOTION_DETECTED, h->r.done_until != 0);
        break;
    default:
        break;
    }
    if (st->phase == RR_OFFLINE) {
        return; // the sensors keep what they said last
    }
    switch (p->kind) {
    case CHB_SHOW_IX_IS_CLEANING:
        set_u8(s, HAP_CHAR_UUID_OCCUPANCY_DETECTED, hk_cleaning(st));
        break;
    case CHB_SHOW_IX_IS_DOCKED:
        set_u8(s, HAP_CHAR_UUID_OCCUPANCY_DETECTED, rr_phase_docked(st->phase));
        break;
    case CHB_SHOW_IX_IS_STUCK:
        set_u8(s, HAP_CHAR_UUID_CONTACT_SENSOR_STATE, st->error != 0 || st->phase == RR_ERROR);
        break;
    case CHB_SHOW_IX_CARE: {
        const int left = v->parts[RR_PART_FILTER];
        if (left >= 0) {
            set_u8(s, HAP_CHAR_UUID_FILTER_CHANGE_INDICATION, left <= FILTER_DUE);
            set_float(s, HAP_CHAR_UUID_FILTER_LIFE_LEVEL, (float)left);
        }
        break;
    }
    default:
        break;
    }
}

// With s_lock.
static void show(hk_vac_t *h, const chb_vac_t *v, int64_t now)
{
    const rr_status_t *st = &v->st;
    const bool active = h->r.on[HK_ACTIVE];
    set_u8(h->a->main, HAP_CHAR_UUID_ACTIVE, active);
    set_u8(h->a->main, HAP_CHAR_UUID_CURRENT_FAN_STATE, fan_state(active, st));
    set_float(h->a->main, HAP_CHAR_UUID_ROTATION_SPEED, (float)h->r.speed);
    if (st->phase != RR_OFFLINE) {
        if (st->battery >= 0) {
            set_u8(h->a->battery, HAP_CHAR_UUID_BATTERY_LEVEL, (uint8_t)(st->battery > 100 ? 100 : st->battery));
            set_u8(h->a->battery, HAP_CHAR_UUID_STATUS_LOW_BATTERY, st->battery < BATTERY_LOW);
        }
        set_u8(h->a->battery, HAP_CHAR_UUID_CHARGING_STATE, hk_charging(st));
    }
    for (int i = 0; i < h->a->n; i++) {
        show_part(h, &h->a->part[i], v, now);
    }
}

// ---- Callbacks ------------------------------------------------------------------------------
//
// They run in HAP's task while hap_task may take the robot off the bridge
// or build its accessory anew, so what they are given is only a key to look
// up, with s_lock.

static hk_vac_t *listed(const void *priv)
{
    for (int i = 0; i < s_n; i++) {
        if (s_vacs[i] == priv) {
            return s_vacs[i];
        }
    }
    return NULL;
}

static int bridge_identify(hap_acc_t *ha)
{
    (void)ha;
    ESP_LOGI(TAG, "Identify requested");
    return HAP_SUCCESS;
}

// The robot says where it is, so several can be told apart while they are
// added to Home.
static int vac_identify(hap_acc_t *ha)
{
    const uint32_t aid = hap_acc_get_aid(ha);
    lock();
    for (int i = 0; i < s_n; i++) {
        if (s_vacs[i]->aid == aid) {
            chb_core_do(s_vacs[i]->id, CHB_DO_LOCATE);
        }
    }
    unlock();
    return HAP_SUCCESS;
}

static int finish_writes(hap_write_data_t w[], int count, esp_err_t err)
{
    for (int i = 0; i < count; i++) {
        if (err == ESP_OK) {
            hap_char_update_val(w[i].hc, &w[i].val);
            *(w[i].status) = HAP_STATUS_SUCCESS;
        } else {
            *(w[i].status) = HAP_STATUS_COMM_ERR;
        }
    }
    return err == ESP_OK ? HAP_SUCCESS : HAP_FAIL;
}

// The rest are called with s_lock.

static bool go_home(hk_vac_t *h, const chb_vac_t *v, int64_t now)
{
    const rr_status_t *st = &v->st;
    const bool starting = h->r.hold[HK_ACTIVE].want == 1;
    bool ok = true;
    if (rr_phase_docked(st->phase) && !starting) {
        // It is there: washing the mop or charging in the middle of a clean
        // it only has to stop, and otherwise its dock is left to its work.
        ok = !st->cleaning || chb_core_do(h->id, CHB_DO_STOP);
    } else if (st->phase != RR_RETURNING || st->cleaning || starting) {
        ok = chb_core_do(h->id, CHB_DO_DOCK);
    }
    if (ok) {
        hk_sent_home(&h->r, now);
    }
    return ok;
}

static bool start(hk_vac_t *h, int64_t now)
{
    if (h->r.on[HK_ACTIVE]) {
        return true; // Home repeats Active with each new speed
    }
    // Rooms about to be sent are the clean that was meant.
    if (!h->r.n_pick && !chb_core_do(h->id, CHB_DO_START)) {
        return false;
    }
    hk_ask(&h->r, HK_ACTIVE, true, now);
    return true;
}

static bool set_suction(hk_vac_t *h, const chb_vac_t *v, int percent, bool starts, int64_t now)
{
    if (starts && rr_fan_percent(&v->can, v->st.fan) < 0 && percent == h->r.speed) {
        // Switched on with the speed Home shows: it stays with only mopping,
        // the rooms' own settings or its own choice, which have no strength.
        return true;
    }
    const int fan = rr_fan_from_percent(&v->can, percent);
    if (fan != (h->r.want_fan >= 0 ? h->r.want_fan : v->st.fan)) {
        if (!chb_core_set_codes(h->id, fan, -1, -1)) {
            return false;
        }
        hk_ask_fan(&h->r, &v->can, fan, now);
    }
    return true;
}

static int write_main(hap_write_data_t w[], int count, void *serv_priv, void *write_priv)
{
    (void)write_priv;
    const int64_t now = now_ms();
    int active = -1, speed = -1;
    for (int i = 0; i < count; i++) {
        const char *uuid = hap_char_get_type_uuid(w[i].hc);
        if (!strcmp(uuid, HAP_CHAR_UUID_ACTIVE)) {
            active = w[i].val.u == 1;
        } else if (!strcmp(uuid, HAP_CHAR_UUID_ROTATION_SPEED)) {
            speed = (int)lroundf(w[i].val.f);
        }
    }
    lock();
    hk_vac_t *h = listed(serv_priv);
    bool ok = h && chb_core_vac(h->id, s_look) && s_look->st.phase != RR_OFFLINE;
    if (ok && (active == 0 || speed == 0)) {
        ok = go_home(h, s_look, now);
    } else if (ok) {
        // A speed alone never starts it. A strength it doesn't take must
        // not keep it from starting; Home gets the real one back.
        const bool set = speed < 0 || set_suction(h, s_look, speed, active == 1, now);
        ok = active == 1 ? start(h, now) : set;
    }
    const int ret = finish_writes(w, count, ok ? ESP_OK : ESP_FAIL);
    unlock();
    tell(EV_LOOK);
    return ret;
}

static bool dock_switch(hk_vac_t *h, int which, bool on, chb_do_t begin, chb_do_t end, int64_t now)
{
    if (h->r.on[which] != on) {
        if (!chb_core_do(h->id, on ? begin : end)) {
            return false;
        }
        hk_ask(&h->r, which, on, now);
    }
    return true;
}

static bool switch_part(hk_vac_t *h, hk_part_t *p, bool on, int64_t now)
{
    bool ok = true;
    if (p->kind == CHB_SHOW_IX_SCENES) {
        // Through the cloud, whether or not the robot answers here
        ok = !on || chb_core_scene_run(p->key);
    } else if (!chb_core_vac(h->id, s_look) || s_look->st.phase == RR_OFFLINE) {
        return false;
    }
    switch (p->kind) {
    case CHB_SHOW_IX_ROOMS:
        hk_ask_room(&h->r, (uint16_t)p->key, on, now);
        return true;
    case CHB_SHOW_IX_DUST:
        return dock_switch(h, HK_DUST, on, CHB_DO_DUST, CHB_DO_DUST_STOP, now);
    case CHB_SHOW_IX_WASH:
        return dock_switch(h, HK_WASH, on, CHB_DO_WASH, CHB_DO_WASH_STOP, now);
    case CHB_SHOW_IX_DRY:
        return dock_switch(h, HK_DRY, on, CHB_DO_DRY, CHB_DO_DRY_STOP, now);
    case CHB_SHOW_IX_DOCK:
        h->r.n_pick = on ? 0 : h->r.n_pick;
        ok = !on || go_home(h, s_look, now);
        break;
    case CHB_SHOW_IX_LOCATE:
        ok = !on || chb_core_do(h->id, CHB_DO_LOCATE);
        break;
    default:
        break;
    }
    if (on && ok) {
        p->off_at = now + MOMENT_MS;
    }
    return ok;
}

static int write_part(hap_write_data_t w[], int count, void *serv_priv, void *write_priv)
{
    (void)write_priv;
    const int64_t now = now_ms();
    hap_serv_t *s = hap_char_get_parent(w[0].hc);
    lock();
    hk_vac_t *h = listed(serv_priv);
    hk_part_t *p = NULL;
    for (int i = 0; h && i < h->a->n && !p; i++) {
        p = h->a->part[i].serv == s ? &h->a->part[i] : NULL;
    }
    bool ok = p != NULL;
    for (int i = 0; p && i < count; i++) {
        const char *uuid = hap_char_get_type_uuid(w[i].hc);
        if (!strcmp(uuid, CHAR_UUID_CONFIGURED_NAME)) {
            give_name(h->aid, s, w[i].val.s);
        } else if (!strcmp(uuid, HAP_CHAR_UUID_ACTIVE)) {
            ok &= switch_part(h, p, w[i].val.u == 1, now);
        } else if (!strcmp(uuid, HAP_CHAR_UUID_ON)) {
            ok &= switch_part(h, p, w[i].val.b, now);
        }
    }
    const int ret = finish_writes(w, count, ok ? ESP_OK : ESP_FAIL);
    unlock();
    tell(EV_LOOK);
    return ret;
}

// Values are pushed as they change; a robot that doesn't answer shows as
// "No Response".
static int read_all(hap_read_data_t r[], int count, void *serv_priv, void *read_priv)
{
    (void)read_priv;
    lock();
    const hk_vac_t *h = listed(serv_priv);
    const bool gone = !h || (h->offline && (h->seen || now_ms() - s_start_ms > UNSEEN_MS));
    unlock();
    for (int i = 0; i < count; i++) {
        *(r[i].status) = gone ? HAP_STATUS_COMM_ERR : HAP_STATUS_SUCCESS;
    }
    return gone ? HAP_FAIL : HAP_SUCCESS;
}

// ---- Building accessories ----------------------------------------------------------------------
//
// The SDK stops in an endless loop (ESP_MFI_ASSERT) on a NULL characteristic
// or service, which only a failed allocation produces. These note it
// instead, and build() then gives the accessory up.

static hap_char_t *add_char(hk_acc_t *a, hap_serv_t *s, hap_char_t *hc)
{
    if (!s || !hc) {
        if (hc) {
            hap_char_delete(hc);
        }
        a->failed = true;
        return NULL;
    }
    hap_serv_add_char(s, hc);
    return hc;
}

static void add_name(hk_acc_t *a, hap_serv_t *s, char *uuid, uint16_t perms, const char *name)
{
    hap_char_t *hc = add_char(a, s, hap_char_string_create(uuid, perms, (char *)name));
    a->failed |= hc && !hap_char_get_val(hc)->s;
}

// Puts a finished service into the accessory, with its number and those
// after it for its characteristics (hk_robot.h).
static void add_serv(hk_acc_t *a, hap_serv_t *s, uint32_t iid, hk_vac_t *h, hap_serv_write_t write)
{
    if (!s) {
        a->failed = true;
        return;
    }
    hap_serv_set_priv(s, h);
    hap_serv_set_bulk_read_cb(s, read_all);
    hap_serv_set_write_cb(s, write);
    hap_acc_add_serv(a->acc, s);
    hap_serv_set_iid(s, (int32_t)iid);
    for (hap_char_t *hc = hap_serv_get_first_char(s); hc; hc = hap_char_get_next(hc)) {
        hap_char_set_iid(hc, (int32_t)++iid);
    }
    if (a->main && s != a->main) {
        a->failed |= hap_serv_link_serv(a->main, s) != HAP_SUCCESS;
    }
}

// The values are show()'s to fill in. Until a robot has answered they are
// the most likely ones, so that a restart of the bridge sets off no
// automation: it is on its dock, and all is well.
static hap_serv_t *part_serv(hk_acc_t *a, int kind, bool on_dock)
{
    hap_serv_t *s;
    switch (kind) {
    case CHB_SHOW_IX_ROOMS:
        s = hap_serv_fan_v2_create(0);
        add_char(a, s, hap_char_current_fan_state_create(0));
        return s;
    case CHB_SHOW_IX_IS_CLEANING:
        return hap_serv_occupancy_sensor_create(0);
    case CHB_SHOW_IX_IS_DOCKED:
        return hap_serv_occupancy_sensor_create(on_dock);
    case CHB_SHOW_IX_IS_DONE:
        return hap_serv_motion_sensor_create(false);
    case CHB_SHOW_IX_IS_STUCK:
        return hap_serv_contact_sensor_create(0);
    case CHB_SHOW_IX_CARE:
        s = hap_serv_filter_maintenance_create(0);
        add_char(a, s, hap_char_filter_life_level_create(100));
        return s;
    default:
        return hap_serv_switch_create(false);
    }
}

static hk_acc_t *build(hk_vac_t *h, const hk_plan_t *p, const chb_vac_t *v)
{
    hap_acc_cfg_t cfg = {
        .name = (char *)p->name,
        .manufacturer = "Roborock",
        .model = (char *)p->model,
        .serial_num = (char *)p->serial,
        .fw_rev = (char *)p->firmware,
        .hw_rev = NULL,
        .pv = "1.1.0",
        .cid = HAP_CID_FAN,
        .identify_routine = vac_identify,
    };
    hk_acc_t *a = big_calloc(sizeof(*a));
    if (!a) {
        return NULL;
    }
    a->acc = hap_acc_create(&cfg);
    if (!a->acc) {
        free(a);
        return NULL;
    }
    const bool active = h->r.on[HK_ACTIVE];
    hap_serv_t *s = hap_serv_fan_v2_create(active);
    add_char(a, s, hap_char_current_fan_state_create(fan_state(active, &v->st)));
    add_name(a, s, HAP_CHAR_UUID_NAME, HAP_CHAR_PERM_PR, p->name);
    add_char(a, s, hap_char_rotation_speed_create((float)h->r.speed));
    hap_serv_mark_primary(s);
    a->main = s;
    add_serv(a, s, HK_IID_MAIN, h, write_main);

    const int level = v->st.battery >= 0 && v->st.battery <= 100 ? v->st.battery : 100;
    a->battery = hap_serv_battery_service_create((uint8_t)level, hk_charging(&v->st), level < BATTERY_LOW);
    add_name(a, a->battery, HAP_CHAR_UUID_NAME, HAP_CHAR_PERM_PR, "Battery");
    add_serv(a, a->battery, HK_IID_BATTERY, h, NULL);

    const bool on_dock = v->st.phase == RR_OFFLINE || rr_phase_docked(v->st.phase);
    for (int i = 0; i < p->n && !a->failed; i++) {
        const hk_item_t *it = &p->item[i];
        s = part_serv(a, it->kind, on_dock);
        add_name(a, s, HAP_CHAR_UUID_NAME, HAP_CHAR_PERM_PR, it->name);
        char key[24], name[CHB_NAME_LEN];
        name_key(key, h->aid, it->iid);
        lock();
        hk_text(name, sizeof(name), s_names ? chb_json_str(s_names, key, "") : "", 1, it->name);
        unlock();
        add_name(a, s, CHAR_UUID_CONFIGURED_NAME, HAP_CHAR_PERM_PR | HAP_CHAR_PERM_PW | HAP_CHAR_PERM_EV, name);
        add_serv(a, s, it->iid, h, write_part);
        a->part[a->n++] = (hk_part_t){.serv = s, .kind = it->kind, .key = it->key};
    }
    if (a->failed) {
        hap_acc_delete(a->acc);
        free(a);
        return NULL;
    }
    return a;
}

// HAP sends a changed value from its server's task a moment later, through
// a queue of characteristic pointers, so an accessory taken off the bridge
// is held until that has surely started, and then deleted by that same
// task: a controller that went away can keep it busy for much longer than
// any time held here. hap_task only.
#define DEAD_HOLD_MS 10000
#define DEAD_MAX CHB_VACS_MAX // a sign-out can remove every robot at once
static struct {
    hap_acc_t *acc;
    int64_t at_ms;
} s_dead[DEAD_MAX];
static int s_n_dead;

static void delete_acc(void *acc)
{
    hap_acc_delete(acc);
}

static bool delete_on_server(hap_acc_t *acc)
{
    httpd_handle_t *srv = hap_platform_httpd_get_handle();
    return srv && *srv && httpd_queue_work(*srv, delete_acc, acc) == ESP_OK;
}

static void reap(int64_t now)
{
    for (int i = 0; i < DEAD_MAX; i++) {
        if (s_dead[i].acc && now - s_dead[i].at_ms >= DEAD_HOLD_MS && delete_on_server(s_dead[i].acc)) {
            s_dead[i].acc = NULL;
            s_n_dead--;
        }
    }
}

static void delete_later(hap_acc_t *acc)
{
    int slot = 0;
    for (int i = 0; i < DEAD_MAX; i++) {
        if (!s_dead[i].acc) {
            slot = i;
            break;
        }
        if (s_dead[i].at_ms < s_dead[slot].at_ms) {
            slot = i; // all held: the one held longest goes now
        }
    }
    if (s_dead[slot].acc) {
        if (!delete_on_server(s_dead[slot].acc)) {
            ESP_LOGW(TAG, "An old accessory's memory is lost"); // rather than used after it is freed
        }
        s_n_dead--;
    }
    s_dead[slot].acc = acc;
    s_dead[slot].at_ms = now_ms();
    s_n_dead++;
}

// ---- The robots on the bridge ------------------------------------------------------------------

static hk_vac_t *find(const char *id)
{
    for (int i = 0; i < s_n; i++) {
        if (strcmp(s_vacs[i]->id, id) == 0) {
            return s_vacs[i];
        }
    }
    return NULL;
}

static void remove_vac(hk_vac_t *h)
{
    ESP_LOGI(TAG, "Accessory %u removed", h->aid);
    lock();
    for (int i = 0; i < s_n; i++) {
        if (s_vacs[i] == h) {
            s_vacs[i] = s_vacs[--s_n];
        }
    }
    forget_names(h->aid);
    unlock();
    hap_remove_bridged_accessory(h->a->acc);
    delete_later(h->a->acc);
    free(h->a);
    free(h);
}

// Everything the accessories are made of; about 10 KB.
typedef struct {
    char ids[CHB_VACS_MAX][CHB_ID_LEN];
    int n;
    chb_vac_t v;
    chb_rooms_t rooms;
    chb_scene_t scene[CHB_SCENES_MAX];
    int n_scenes;
    hk_plan_t plan;
} hk_scan_t;

// Robot i of k->ids. False when its accessory can't be made.
static bool sync_vac(hk_scan_t *k, int i, bool *changed)
{
    if (!chb_core_vac(k->ids[i], &k->v) || !k->v.aid) {
        return true;
    }
    hk_vac_t *h = find(k->ids[i]);
    if (h && h->aid != k->v.aid) {
        remove_vac(h); // removed and added again at once: another accessory
        *changed = true;
        h = NULL;
    }
    const bool fresh = !h;
    if (fresh) {
        h = s_n < CHB_VACS_MAX ? big_calloc(sizeof(*h)) : NULL;
        if (!h) {
            return false;
        }
        strlcpy(h->id, k->v.id, sizeof(h->id));
        h->aid = k->v.aid;
        h->offline = k->v.st.phase == RR_OFFLINE;
        h->seen = k->v.seen;
        hk_init(&h->r, &k->v);
    }
    chb_core_rooms(h->id, &k->rooms);
    if (!k->rooms.n) {
        k->rooms = h->rooms; // one that names no rooms for a moment keeps them
    }
    // A choice stays while the robot doesn't say it can do that, as when
    // its dock has no power: Home forgets a service that goes, with its
    // automations.
    const uint32_t shows = k->v.show & (chb_show_possible(k->v.can.caps) | h->show);
    hk_plan(&k->v, shows, &k->rooms, k->scene, k->n_scenes, i, fw_rev(), &k->plan);
    const uint32_t shape = hk_plan_hash(&k->plan);
    if (!fresh && shape == h->shape) {
        return true;
    }
    // The new one first: without the memory for it the old one stays, as a
    // home that finds the accessory gone forgets its room and automations.
    hk_acc_t *a = build(h, &k->plan, &k->v), *old = h->a;
    if (!a) {
        ESP_LOGW(TAG, "%s: no memory for its accessory", k->v.slug);
        if (fresh) {
            free(h);
        }
        return false;
    }
    lock();
    h->a = a;
    h->shape = shape;
    h->show = shows;
    h->rooms = k->rooms;
    if (fresh) {
        s_vacs[s_n++] = h;
    }
    unlock();
    if (old) {
        hap_remove_bridged_accessory(old->acc);
        delete_later(old->acc);
        free(old);
    }
    hap_add_bridged_accessory(a->acc, h->aid);
    ESP_LOGI(TAG, "%s: accessory %u %s, model %s, firmware %s, %d services", k->v.slug, h->aid,
             fresh ? "added" : "updated", k->plan.model, k->plan.firmware, a->n + 3);
    *changed = true;
    return true;
}

// Brings the accessories in line with the robots, and their names, choices,
// rooms and routines. False when that has to be tried again.
static bool sync(bool *changed)
{
    hk_scan_t *k = big_calloc(sizeof(*k));
    if (!k) {
        return false;
    }
    bool ok = true;
    k->n = chb_core_vacs(k->ids);
    k->n_scenes = chb_core_scenes(k->scene);
    for (int i = s_n - 1; i >= 0; i--) {
        bool there = false;
        for (int j = 0; j < k->n; j++) {
            there |= strcmp(k->ids[j], s_vacs[i]->id) == 0;
        }
        if (!there) {
            remove_vac(s_vacs[i]);
            *changed = true;
        }
    }
    for (int i = 0; i < k->n; i++) {
        ok &= sync_vac(k, i, changed);
    }
    free(k);
    return ok;
}

// Controllers read the accessories again when HAP's config number grows. A
// hash of all of them is kept, so it also grows for what changed while
// HomeKit wasn't running, and once for changes that came together.
static void note_database(void)
{
    uint32_t h = LAYOUT;
    for (int i = 0; i < s_n; i++) {
        h += (s_vacs[i]->shape ^ s_vacs[i]->aid * 2654435761u) * 16777619u; // in any order
    }
    char now[12], was[12];
    snprintf(now, sizeof(now), "%08lx", (unsigned long)h);
    if (chb_sys_get_str("hk_db", was, sizeof(was)) && strcmp(was, now) == 0) {
        return;
    }
    if (hap_update_config_number() == HAP_SUCCESS) {
        chb_sys_set_str("hk_db", now);
    }
}

// ---- The task ----------------------------------------------------------------------------------

// With s_lock. Returns when to look again without news.
static int64_t look(hk_vac_t *h, int64_t now)
{
    chb_vac_t *v = s_look;
    if (!chb_core_vac(h->id, v)) {
        return NEVER; // removed: CHB_EV_LIST follows
    }
    h->offline = v->st.phase == RR_OFFLINE;
    h->seen = v->seen;
    hk_look(&h->r, v, now);
    switch (hk_due(&h->r, now)) {
    case HK_SEND_ROOMS: {
        const bool ok = chb_core_clean_rooms(h->id, h->r.pick, h->r.n_pick, 0);
        ESP_LOGI(TAG, "%s: %d room%s from HomeKit%s", v->slug, h->r.n_pick, h->r.n_pick == 1 ? "" : "s",
                 ok ? "" : ", but it doesn't take them");
        hk_sent_rooms(&h->r, ok, now);
        break;
    }
    case HK_SEND_HOME:
        go_home(h, v, now);
        break;
    default:
        break;
    }
    show(h, v, now);
    int64_t next = hk_next(&h->r, now);
    for (int i = 0; i < h->a->n; i++) {
        const int64_t at = h->a->part[i].off_at;
        next = at && at < next ? at : next;
    }
    return next;
}

static void take_refusal(void)
{
    char id[CHB_ID_LEN], what[sizeof(s_refused.what)];
    portENTER_CRITICAL(&s_mux);
    memcpy(id, s_refused.id, sizeof(id));
    memcpy(what, s_refused.what, sizeof(what));
    portEXIT_CRITICAL(&s_mux);
    lock();
    hk_vac_t *h = find(id);
    if (h) {
        hk_refused(&h->r, what);
    }
    unlock();
}

static void hap_task(void *arg)
{
    (void)arg;
    // The first round comes at once: a robot may have answered while its
    // accessory was being made.
    int64_t wake = 0, sync_at = NEVER;
    for (;;) {
        uint32_t told = 0;
        const int64_t wait = wake - now_ms();
        xTaskNotifyWait(0, UINT32_MAX, &told,
                        wake == NEVER ? portMAX_DELAY : wait > 0 ? pdMS_TO_TICKS((uint32_t)wait) + 1 : 0);
        const int64_t now = now_ms();
        if (told & EV_REFUSED) {
            take_refusal();
        }
        if ((told & EV_LIST) && sync_at > now + SETTLE_MS) {
            sync_at = now + SETTLE_MS;
        }
        if (now >= sync_at) {
            bool changed = false;
            sync_at = sync(&changed) ? NEVER : now + RETRY_GAP_MS;
            if (changed) {
                note_database();
            }
        }
        reap(now);
        save_names();
        wake = s_n_dead ? now + 1000 : NEVER;
        wake = sync_at < wake ? sync_at : wake;
        s_events = EVENTS_ROUND;
        s_more = false;
        lock();
        for (int i = 0; i < s_n; i++) {
            const int64_t next = look(s_vacs[i], now);
            wake = next < wake ? next : wake;
        }
        unlock();
        wake = s_more && now + EVENTS_GAP_MS < wake ? now + EVENTS_GAP_MS : wake;
    }
}

static void on_core(chb_event_t ev, const char *id, const char *what, void *ctx)
{
    (void)ctx;
    switch (ev) {
    case CHB_EV_STATE:
        tell(EV_LOOK);
        break;
    case CHB_EV_LIST:
    case CHB_EV_INFO:
    case CHB_EV_ROOMS:
    case CHB_EV_SCENES:
        tell(EV_LIST);
        break;
    case CHB_EV_REFUSED:
        if (id && id[0] && what) {
            portENTER_CRITICAL(&s_mux);
            strlcpy(s_refused.id, id, sizeof(s_refused.id));
            strlcpy(s_refused.what, what, sizeof(s_refused.what));
            portEXIT_CRITICAL(&s_mux);
            tell(EV_REFUSED);
        }
        break;
    default:
        break;
    }
}

static void mdns_again(void *arg)
{
    (void)arg;
    chb_net_mdns_refresh();
}

// HAP accepts pair setup for 10 minutes after it starts, as its spec
// asks, then stops announcing itself. The pairing code shown again opens
// it again (hk_pairing).
static void on_hap_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)data;
    if (id == HAP_EVENT_PAIRING_MODE_TIMED_OUT) {
        s_pairing_shut = true;
        ESP_LOGI(TAG, "HomeKit pairing closed after 10 minutes; showing the pairing code opens it again");
    }
}

// ---- Platform ----------------------------------------------------------------------------------------

static esp_err_t hk_start(void)
{
    if (s_started) {
        return ESP_OK;
    }
    if (s_hap_init) {
        // An earlier start failed after HAP was set up; only a restart
        // gives it a clean state.
        ESP_LOGE(TAG, "HomeKit can start again only after a restart");
        return ESP_ERR_INVALID_STATE;
    }
    char(*ids)[CHB_ID_LEN] = malloc(CHB_VACS_MAX * CHB_ID_LEN);
    size_t need = HK_MEM_BASE + HK_MEM_PER_VAC * (size_t)(ids ? chb_core_vacs(ids) : 0);
    free(ids);
    size_t free_now = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (free_now < need) {
        ESP_LOGE(TAG, "Not enough memory to start HomeKit (%u bytes free, %u needed)", (unsigned)free_now,
                 (unsigned)need);
        return ESP_ERR_NO_MEM;
    }
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    if (!s_look) {
        s_look = big_calloc(sizeof(*s_look));
    }
    if (!s_lock || !s_look) {
        return ESP_ERR_NO_MEM;
    }
    load_codes();
    if (!s_names) {
        s_names = chb_settings_load_obj(NAMES_DOC);
    }

    hap_cfg_t cfg;
    hap_get_config(&cfg);
    cfg.unique_param = UNIQUE_NONE;
    cfg.max_event_notif_chars = EVENTS_MAX;
    cfg.task_stack_size = 6144;
    cfg.disable_config_num_update = true; // told once per change, not at each step of it
    hap_set_config(&cfg);
    s_hap_init = true;
    if (hap_init(HAP_TRANSPORT_WIFI) != HAP_SUCCESS) {
        ESP_LOGE(TAG, "HomeKit failed to start");
        return ESP_FAIL;
    }

    static char serial[13];
    uint8_t mac[6];
    chb_net_base_mac(mac);
    snprintf(serial, sizeof(serial), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    hap_acc_cfg_t bridge = {
        .name = (char *)chb_net_display_name(),
        .manufacturer = "ChiriBridge32",
        .model = "ChiriBridge32",
        .serial_num = serial,
        .fw_rev = fw_rev(),
        .hw_rev = NULL,
        .pv = "1.1.0",
        .cid = HAP_CID_BRIDGE,
        .identify_routine = bridge_identify,
    };
    hap_acc_t *acc = hap_acc_create(&bridge);
    if (!acc) {
        return ESP_ERR_NO_MEM;
    }
    hap_add_accessory(acc);

    s_start_ms = now_ms();
    bool changed = false;
    sync(&changed);

    hap_set_setup_code(s_code);
    hap_set_setup_id(s_setup_id);
    if (hap_start() != HAP_SUCCESS) {
        ESP_LOGE(TAG, "HomeKit failed to start");
        return ESP_FAIL;
    }
    s_started = true;
    note_database();
    chb_net_mdns_refresh();
    // HAP renames the mDNS host as its services come up; take it back
    // once more after they settle.
    // One timer, kept: HomeKit starts once per boot.
    static esp_timer_handle_t timer;
    const esp_timer_create_args_t t = {.callback = mdns_again, .name = "chb_hap_mdns"};
    if (timer || esp_timer_create(&t, &timer) == ESP_OK) {
        esp_timer_start_once(timer, 3000000);
    }
    if (xTaskCreate(hap_task, "chb_hap", 5120, NULL, 4, &s_task) != pdPASS) {
        ESP_LOGE(TAG, "Not enough memory for HomeKit's task");
        return ESP_ERR_NO_MEM;
    }
    esp_event_handler_register(HAP_EVENT, HAP_EVENT_PAIRING_MODE_TIMED_OUT, on_hap_event, NULL);
    chb_core_subscribe(on_core, NULL);
    tell(EV_LIST); // for what changed since, or found no memory
    ESP_LOGI(TAG, "HomeKit bridge started with %d robot%s, %d controllers paired", s_n, s_n == 1 ? "" : "s",
             hap_get_paired_controller_count());
    return ESP_OK;
}

static esp_err_t hk_pairing(chb_pairing_t *out)
{
    if (!s_code[0]) {
        load_codes();
    }
    strlcpy(out->code, s_code, sizeof(out->code));
    char *uri = esp_hap_get_setup_payload(s_code, s_setup_id, false, HAP_CID_BRIDGE);
    if (uri) {
        strlcpy(out->setup_uri, uri, sizeof(out->setup_uri));
        free(uri);
    }
    out->factory = s_factory;
    out->controllers = s_started ? hap_get_paired_controller_count() : 0;
    out->paired = out->controllers > 0;
    if (s_started && s_pairing_shut && !out->paired) {
        s_pairing_shut = false;
        hap_pair_setup_re_enable();
        ESP_LOGI(TAG, "HomeKit pairing open again for 10 minutes");
    }
    return ESP_OK;
}

static int hk_controllers(void)
{
    return s_started ? hap_get_paired_controller_count() : 0;
}

// The HomeKit core forgets every controller and the bridge's own pairing
// identity, so no controller still takes it for paired, then restarts the
// bridge about a second later. HomeKit lists no pairings to remove one by
// one: its controllers are the people of the home, which the Home app
// manages.
static esp_err_t hk_unpair(int id, int *removed, bool *restarts)
{
    *removed = 0;
    *restarts = false;
    if (id >= 0) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (!s_started) {
        return ESP_ERR_INVALID_STATE;
    }
    *removed = hap_get_paired_controller_count();
    *restarts = true;
    ESP_LOGW(TAG, "Removing %d HomeKit pairings from the settings page; the bridge restarts", *removed);
    return hap_reset_pairings() == HAP_SUCCESS ? ESP_OK : ESP_FAIL;
}

static const chb_platform_t s_platform = {
    .id = "homekit",
    .start = hk_start,
    .pairing = hk_pairing,
    .controllers = hk_controllers,
    .unpair = hk_unpair,
};

const chb_platform_t *chb_homekit_platform(void)
{
    return &s_platform;
}
