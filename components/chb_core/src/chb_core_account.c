// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Roborock account: signing in, its robots, rooms and routines. What
// the web API is asked for goes one at a time, by whoever holds s_api: a
// task that waits for its answer, or the worker of this file.
//
// Documents: a_rr has the address and region; t_rr the tokens and the
// robots' local keys, and stays out of backups.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "chb_core_priv.h"
#include "chb_identity.h"
#include "chb_settings.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "rr_cloud.h"

static const char *TAG = "account";

#define STACK 10240
#define REFRESH_MS (6 * 60 * 60000)
#define RETRY_MS 60000
#define RETRY_MAX_MS (60 * 60000)
#define FOUND_MAX 24
#define HOME_ROOMS_MAX 96
#define CODE_MS (30 * 60000)

typedef struct {
    chb_found_t f;
    char key[36], serial[32], firmware[24], more[132];
    uint64_t features;
} device_t;

typedef struct {
    char id[24], name[40];
} home_room_t;

typedef struct {
    enum { J_REFRESH, J_SCENE } what;
    uint32_t id;
} job_t;

// With core_lock()
static chb_account_t s_acc;
static rr_who_t s_who;
static rr_login_t s_login;
static uint32_t s_home;
static device_t *s_dev;
static int s_devs;
static home_room_t *s_room;
static int s_rooms;
static chb_scene_t *s_scene;
static int s_scenes;
static int64_t s_refresh_at = INT64_MAX;
static int s_fails;

// With s_api
static SemaphoreHandle_t s_api;
static rr_who_t s_pending; // a code was sent to
static int64_t s_pending_ms;

static QueueHandle_t s_jobs;

const char *account_room(const char *iot_id)
{
    for (int i = 0; iot_id[0] && i < s_rooms; i++) {
        if (strcmp(s_room[i].id, iot_id) == 0) {
            return s_room[i].name;
        }
    }
    return "";
}

// ---- Settings ---------------------------------------------------------------------

static void device_name(char out[24])
{
    uint8_t mac[6];
    esp_efuse_mac_get_default(mac);
    snprintf(out, 24, "chiri%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static void field(const cJSON *d, const char *name, char *out, size_t len)
{
    strlcpy(out, chb_json_str(d, name, ""), len);
}

static void save_keys(cJSON *t)
{
    cJSON *keys = cJSON_CreateObject();
    core_lock();
    for (int i = 0; i < CHB_VACS_MAX; i++) {
        if (g_vac[i].used) {
            cJSON_AddStringToObject(keys, g_vac[i].v.id, g_vac[i].local_key);
        }
    }
    core_unlock();
    chb_json_set_item(t, "keys", keys);
}

void account_keys_save(void)
{
    cJSON *t = chb_settings_load_obj("t_rr");
    if (t) {
        save_keys(t);
        chb_settings_save("t_rr", t);
        cJSON_Delete(t);
    }
}

static void save_account(void)
{
    core_lock();
    const rr_who_t who = s_who;
    const uint32_t home = s_home;
    rr_login_t *l = malloc(sizeof(*l));
    if (l) {
        *l = s_login;
    }
    core_unlock();
    cJSON *a = chb_settings_load_obj("a_rr"), *t = chb_settings_load_obj("t_rr");
    if (l && a && t) {
        chb_json_set_str(a, "email", who.email);
        chb_json_set_str(a, "host", who.host);
        chb_json_set_str(a, "country", who.country);
        chb_json_set_str(a, "calling_code", who.calling_code);
        chb_settings_save("a_rr", a);
        chb_json_set_str(t, "token", l->token);
        chb_json_set_str(t, "u", l->r.u);
        chb_json_set_str(t, "s", l->r.s);
        chb_json_set_str(t, "h", l->r.h);
        chb_json_set_str(t, "k", l->r.k);
        chb_json_set_str(t, "api", l->r.api);
        chb_json_set_str(t, "mqtt", l->r.mqtt);
        chb_json_set_num(t, "home", home);
        save_keys(t);
        chb_settings_save("t_rr", t);
    }
    cJSON_Delete(a);
    cJSON_Delete(t);
    if (l) {
        memset(l, 0, sizeof(*l));
        free(l);
    }
}

// Routines are kept, so that HomeKit shows the same switches at every start.
static void save_scenes(void)
{
    cJSON *a = chb_settings_load_obj("a_rr"), *list = cJSON_CreateArray();
    core_lock();
    for (int i = 0; i < s_scenes; i++) {
        cJSON *e = cJSON_CreateObject(), *vacs = cJSON_CreateArray();
        cJSON_AddNumberToObject(e, "id", s_scene[i].id);
        cJSON_AddStringToObject(e, "name", s_scene[i].name);
        for (int k = 0; k < CHB_VACS_MAX; k++) {
            if (s_scene[i].vacs & 1u << k) {
                cJSON_AddItemToArray(vacs, cJSON_CreateNumber(k));
            }
        }
        cJSON_AddItemToObject(e, "slots", vacs);
        cJSON_AddItemToArray(list, e);
    }
    core_unlock();
    if (a) {
        chb_json_set_item(a, "scenes", list);
        chb_settings_save("a_rr", a);
        cJSON_Delete(a);
    } else {
        cJSON_Delete(list);
    }
}

void account_init(void)
{
    s_api = xSemaphoreCreateMutex();
    s_jobs = xQueueCreate(8, sizeof(job_t));
    s_scene = calloc(CHB_SCENES_MAX, sizeof(*s_scene));
    cJSON *a = chb_settings_load("a_rr"), *t = chb_settings_load("t_rr");
    device_name(s_who.device);
    field(a, "email", s_who.email, sizeof(s_who.email));
    field(a, "host", s_who.host, sizeof(s_who.host));
    field(a, "country", s_who.country, sizeof(s_who.country));
    field(a, "calling_code", s_who.calling_code, sizeof(s_who.calling_code));
    field(t, "token", s_login.token, sizeof(s_login.token));
    field(t, "u", s_login.r.u, sizeof(s_login.r.u));
    field(t, "s", s_login.r.s, sizeof(s_login.r.s));
    field(t, "h", s_login.r.h, sizeof(s_login.r.h));
    field(t, "k", s_login.r.k, sizeof(s_login.r.k));
    field(t, "api", s_login.r.api, sizeof(s_login.r.api));
    field(t, "mqtt", s_login.r.mqtt, sizeof(s_login.r.mqtt));
    s_home = (uint32_t)chb_json_num(t, "home", 0);
    strlcpy(s_acc.email, s_who.email, sizeof(s_acc.email));
    strlcpy(s_acc.region, rr_cloud_region_of(s_who.host), sizeof(s_acc.region));
    // An address without tokens: the settings came from a backup.
    s_acc.state = !s_who.email[0] ? CHB_ACC_NONE : s_login.r.u[0] ? CHB_ACC_OK : CHB_ACC_EXPIRED;
    const cJSON *keys = cJSON_GetObjectItemCaseSensitive(t, "keys");
    for (int i = 0; i < CHB_VACS_MAX; i++) {
        if (g_vac[i].used) {
            field(keys, g_vac[i].v.id, g_vac[i].local_key, sizeof(g_vac[i].local_key));
        }
    }
    const cJSON *e, *k;
    cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(a, "scenes")) {
        if (!s_scene || s_scenes == CHB_SCENES_MAX) {
            break;
        }
        chb_scene_t *s = &s_scene[s_scenes++];
        s->id = (uint32_t)chb_json_num(e, "id", 0);
        chb_utf8_cut(s->name, sizeof(s->name), chb_json_str(e, "name", ""));
        cJSON_ArrayForEach(k, cJSON_GetObjectItemCaseSensitive(e, "slots")) {
            s->vacs |= cJSON_IsNumber(k) && k->valueint >= 0 && k->valueint < CHB_VACS_MAX ? 1u << k->valueint : 0;
        }
    }
    cJSON_Delete(a);
    cJSON_Delete(t);
}

// ---- What the account has ----------------------------------------------------------------

static const cJSON *product_of(const cJSON *home, const cJSON *dev)
{
    const char *id = chb_json_str(dev, "productId", "-");
    const cJSON *p;
    cJSON_ArrayForEach(p, cJSON_GetObjectItemCaseSensitive(home, "products")) {
        if (strcmp(chb_json_str(p, "id", ""), id) == 0) {
            return p;
        }
    }
    return NULL;
}

static void read_dev(const cJSON *home, const cJSON *j, bool shared, device_t *d)
{
    const cJSON *p = product_of(home, j);
    memset(d, 0, sizeof(*d));
    strlcpy(d->f.id, chb_json_str(j, "duid", ""), sizeof(d->f.id));
    chb_utf8_cut(d->f.name, sizeof(d->f.name), chb_json_str(j, "name", ""));
    strlcpy(d->f.model, chb_json_str(p, "model", ""), sizeof(d->f.model));
    d->f.shared = shared;
    d->f.online = chb_json_bool(j, "online", false);
    const char *category = chb_json_str(p, "category", "");
    const bool vacuum = category[0] ? strcmp(category, "robot.vacuum.cleaner") == 0
                                    : strncmp(d->f.model, "roborock.vacuum.", 16) == 0;
    d->f.fit = !vacuum                                          ? CHB_FIT_NOT_A_VACUUM
               : strcmp(chb_json_str(j, "pv", ""), "1.0") != 0  ? CHB_FIT_OTHER_PROTOCOL
                                                                : CHB_FIT_OK;
    strlcpy(d->key, chb_json_str(j, "localKey", ""), sizeof(d->key));
    strlcpy(d->serial, chb_json_str(j, "sn", ""), sizeof(d->serial));
    strlcpy(d->firmware, chb_json_str(j, "fv", ""), sizeof(d->firmware));
    const cJSON *f = cJSON_GetObjectItemCaseSensitive(j, "featureSet");
    d->features = cJSON_IsString(f) ? strtoull(f->valuestring, NULL, 10) : cJSON_IsNumber(f) ? (uint64_t)f->valuedouble : 0;
    const char *more = chb_json_str(j, "newFeatureSet", "");
    if (strlen(more) < sizeof(d->more)) {
        strcpy(d->more, more);
    }
}

// Takes over what changed for the bridge's own robots.
static void apply_home(const cJSON *home)
{
    device_t *dev = calloc(FOUND_MAX, sizeof(*dev));
    home_room_t *room = calloc(HOME_ROOMS_MAX, sizeof(*room));
    if (!dev || !room) {
        free(dev);
        free(room);
        return;
    }
    int n = 0, rooms = 0;
    const cJSON *e;
    for (int shared = 0; shared < 2; shared++) {
        cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(home, shared ? "receivedDevices" : "devices")) {
            if (n < FOUND_MAX && chb_json_str(e, "duid", "")[0]) {
                read_dev(home, e, shared, &dev[n++]);
            }
        }
    }
    cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(home, "rooms")) {
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(e, "id");
        const char *name = chb_json_str(e, "name", "");
        if (rooms == HOME_ROOMS_MAX || !name[0]) {
            continue;
        }
        if (cJSON_IsNumber(id)) {
            snprintf(room[rooms].id, sizeof(room[0].id), "%.0f", id->valuedouble);
        } else {
            strlcpy(room[rooms].id, chb_json_str(e, "id", ""), sizeof(room[0].id));
        }
        chb_utf8_cut(room[rooms++].name, sizeof(room[0].name), name);
    }
    bool info[CHB_VACS_MAX] = {0}, key[CHB_VACS_MAX] = {0}, any_key = false;
    core_lock();
    free(s_dev);
    free(s_room);
    s_dev = dev;
    s_devs = n;
    s_room = room;
    s_rooms = rooms;
    for (int i = 0; i < n; i++) {
        const int slot = core_find(dev[i].f.id);
        if (slot < 0) {
            continue;
        }
        vac_t *x = &g_vac[slot];
        const device_t *d = &dev[i];
        if (d->f.name[0] && strcmp(x->app_name, d->f.name) != 0) {
            strlcpy(x->app_name, d->f.name, sizeof(x->app_name));
            if (!x->renamed) {
                strlcpy(x->v.name, d->f.name, sizeof(x->v.name));
            }
            info[slot] = true;
        }
        if (d->firmware[0] && strcmp(x->v.firmware, d->firmware) != 0) {
            strlcpy(x->v.firmware, d->firmware, sizeof(x->v.firmware));
            x->init_at = 0; // it may be able to do more now
            info[slot] = true;
        }
        if (d->serial[0] && strcmp(x->v.serial, d->serial) != 0) {
            strlcpy(x->v.serial, d->serial, sizeof(x->v.serial));
            info[slot] = true;
        }
        if (d->key[0] && strcmp(x->local_key, d->key) != 0) {
            strlcpy(x->local_key, d->key, sizeof(x->local_key));
            key[slot] = any_key = true;
        }
        x->v.shared = d->f.shared;
        x->rooms_at = 0; // names may have changed
    }
    core_unlock();
    for (int i = 0; i < CHB_VACS_MAX; i++) {
        if (key[i]) {
            rr_link_robot(i, g_vac[i].v.id, g_vac[i].local_key, g_vac[i].v.ip);
        }
        if (info[i]) {
            core_save(i);
            core_emit(CHB_EV_INFO, g_vac[i].v.id, NULL);
        }
    }
    if (any_key) {
        account_keys_save();
    }
}

static void apply_scenes(const cJSON *list)
{
    chb_scene_t *now = calloc(CHB_SCENES_MAX, sizeof(*now));
    if (!now) {
        return;
    }
    int n = 0;
    const cJSON *e, *item;
    cJSON_ArrayForEach(e, list) {
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(e, "id");
        if (n == CHB_SCENES_MAX || !cJSON_IsNumber(id) || !chb_json_bool(e, "enabled", true)) {
            continue;
        }
        cJSON *param = cJSON_Parse(chb_json_str(e, "param", "{}"));
        const cJSON *action = cJSON_GetObjectItemCaseSensitive(param, "action");
        now[n].id = (uint32_t)id->valuedouble;
        chb_utf8_cut(now[n].name, sizeof(now[n].name), chb_json_str(e, "name", ""));
        core_lock();
        cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(action, "items")) {
            const int slot = core_find(chb_json_str(item, "entityId", ""));
            now[n].vacs |= slot >= 0 ? 1u << slot : 0;
        }
        core_unlock();
        cJSON_Delete(param);
        n += now[n].vacs != 0; // one for robots the bridge doesn't have is of no use
        if (n < CHB_SCENES_MAX) {
            memset(&now[n], 0, sizeof(now[n]));
        }
    }
    core_lock();
    const bool changed = s_scene && (n != s_scenes || memcmp(now, s_scene, (size_t)n * sizeof(*now)) != 0);
    if (changed) {
        free(s_scene);
        s_scene = now;
        s_scenes = n;
    }
    core_unlock();
    if (changed) {
        save_scenes();
        core_emit(CHB_EV_SCENES, NULL, NULL);
    } else {
        free(now);
    }
}

static void set_expired(void)
{
    core_lock();
    const bool was = s_acc.state == CHB_ACC_OK;
    if (was) {
        s_acc.state = CHB_ACC_EXPIRED;
    }
    core_unlock();
    if (was) {
        ESP_LOGW(TAG, "The cloud no longer takes the sign-in; robots at home go on without it");
        core_emit(CHB_EV_ACCOUNT, NULL, NULL);
    }
}

// The account's robots, rooms and routines. With s_api.
static rr_cloud_t refresh(void)
{
    rr_login_t *l = malloc(sizeof(*l));
    if (!l) {
        return RR_CLOUD_NO_MEMORY;
    }
    core_lock();
    *l = s_login;
    const rr_who_t who = s_who;
    uint32_t home = s_home;
    const bool ok = s_acc.state == CHB_ACC_OK;
    core_unlock();
    rr_cloud_t r = ok ? RR_CLOUD_OK : RR_CLOUD_EXPIRED;
    if (r == RR_CLOUD_OK && !home) {
        r = rr_cloud_home_id(&who, l->token, &home);
        if (r == RR_CLOUD_OK) {
            core_lock();
            s_home = home;
            core_unlock();
            save_account();
        }
    }
    cJSON *j = NULL;
    if (r == RR_CLOUD_OK) {
        r = rr_cloud_home(&l->r, home, &j);
    }
    if (r == RR_CLOUD_OK) {
        apply_home(j);
        cJSON_Delete(j);
        j = NULL;
        if (rr_cloud_scenes(&l->r, home, &j) == RR_CLOUD_OK) {
            apply_scenes(j);
            cJSON_Delete(j);
        }
    } else if (r == RR_CLOUD_EXPIRED && ok) {
        set_expired();
    }
    memset(l, 0, sizeof(*l));
    free(l);
    core_lock();
    if (r == RR_CLOUD_OK) {
        s_fails = 0;
        s_refresh_at = core_ms() + REFRESH_MS;
    } else {
        const int64_t wait = (int64_t)RETRY_MS << (s_fails < 6 ? s_fails : 6);
        s_fails++;
        s_refresh_at = r == RR_CLOUD_EXPIRED ? INT64_MAX : core_ms() + (wait > RETRY_MAX_MS ? RETRY_MAX_MS : wait);
    }
    core_unlock();
    return r;
}

static bool clock_set(void)
{
    // Signatures carry the time. It comes a moment after the network.
    for (int i = 0; i < 60 && time(NULL) < 1750000000; i++) {
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    return time(NULL) >= 1750000000;
}

static void worker(void *arg)
{
    (void)arg;
    job_t j;
    for (;;) {
        if (xQueueReceive(s_jobs, &j, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        clock_set();
        xSemaphoreTake(s_api, portMAX_DELAY);
        if (j.what == J_REFRESH) {
            refresh();
        } else {
            core_lock();
            const rr_rriot_t r = s_login.r;
            const bool ok = s_acc.state == CHB_ACC_OK;
            char name[CHB_NAME_LEN] = "";
            for (int i = 0; i < s_scenes; i++) {
                if (s_scene[i].id == j.id) {
                    strlcpy(name, s_scene[i].name, sizeof(name));
                }
            }
            core_unlock();
            const rr_cloud_t res = ok ? rr_cloud_scene_run(&r, j.id) : RR_CLOUD_EXPIRED;
            ESP_LOGI(TAG, "Routine %s: %s", name, res == RR_CLOUD_OK ? "started" : "failed");
            if (res != RR_CLOUD_OK) {
                core_emit(CHB_EV_REFUSED, NULL, "scene");
            }
            core_lock();
            for (int i = 0; i < CHB_VACS_MAX; i++) {
                if (g_vac[i].used) {
                    core_poll_soon(i, 2000);
                }
            }
            core_unlock();
        }
        xSemaphoreGive(s_api);
    }
}

bool account_take(rr_rriot_t *out)
{
    xSemaphoreTake(s_api, portMAX_DELAY);
    core_lock();
    const bool ok = s_acc.state == CHB_ACC_OK;
    *out = s_login.r;
    core_unlock();
    if (ok && clock_set()) {
        return true;
    }
    account_give(out);
    return false;
}

void account_give(rr_rriot_t *r)
{
    memset(r, 0, sizeof(*r));
    xSemaphoreGive(s_api);
}

void account_start(void)
{
    if (xTaskCreate(worker, "chb_account", STACK, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Not enough memory for the account's task");
    }
    if (s_acc.state == CHB_ACC_OK) {
        rr_link_account(&s_login.r);
    }
}

void account_refresh_soon(void)
{
    core_lock();
    if (s_acc.state == CHB_ACC_OK) {
        s_refresh_at = 0;
    }
    core_unlock();
}

void account_network_up(void)
{
    core_lock();
    if (s_acc.state == CHB_ACC_OK && !s_dev) {
        s_refresh_at = core_ms() + 3000;
    }
    core_unlock();
}

void account_tick(int64_t now)
{
    core_lock();
    const bool due = now >= s_refresh_at;
    if (due) {
        s_refresh_at = INT64_MAX; // set again when it is done
    }
    core_unlock();
    if (due) {
        const job_t j = {.what = J_REFRESH};
        xQueueSend(s_jobs, &j, 0);
    }
}

void account_cloud(bool connected, bool refused)
{
    core_lock();
    s_acc.cloud = connected;
    core_unlock();
    if (refused) {
        // The web API tells whether the sign-in is over, or the server only busy.
        core_lock();
        const int64_t soon = core_ms() + 5000;
        if (s_acc.state == CHB_ACC_OK && s_refresh_at > soon && s_fails == 0) {
            s_fails = 1;
            s_refresh_at = soon;
        }
        core_unlock();
    }
    core_emit(CHB_EV_ACCOUNT, NULL, NULL);
}

// ---- Signing in ---------------------------------------------------------------------------------

static const char *const SIGN_NAMES[] = {"ok",    "code_sent",   "rejected", "code_wrong", "too_many",
                                         "terms", "unreachable", "failed",   "no_memory"};

const char *chb_sign_name(chb_sign_t r)
{
    return SIGN_NAMES[r];
}

static chb_sign_t sign_of(rr_cloud_t r)
{
    static const chb_sign_t MEANS[] = {
        [RR_CLOUD_OK] = CHB_SIGN_OK,
        [RR_CLOUD_REJECTED] = CHB_SIGN_REJECTED,
        [RR_CLOUD_CODE_WRONG] = CHB_SIGN_CODE_WRONG,
        [RR_CLOUD_TOO_MANY] = CHB_SIGN_TOO_MANY,
        [RR_CLOUD_TERMS] = CHB_SIGN_TERMS,
        [RR_CLOUD_EXPIRED] = CHB_SIGN_REJECTED,
        [RR_CLOUD_UNREACHABLE] = CHB_SIGN_UNREACHABLE,
        [RR_CLOUD_FAILED] = CHB_SIGN_FAILED,
        [RR_CLOUD_NO_MEMORY] = CHB_SIGN_NO_MEMORY,
    };
    return MEANS[r];
}

static bool who_is(rr_who_t *who, const char *email)
{
    memset(who, 0, sizeof(*who));
    device_name(who->device);
    while (*email == ' ') {
        email++;
    }
    strlcpy(who->email, email, sizeof(who->email));
    for (size_t n = strlen(who->email); n && who->email[n - 1] == ' '; n--) {
        who->email[n - 1] = '\0';
    }
    return strchr(who->email, '@');
}

static chb_sign_t signed_in(const rr_who_t *who, const rr_login_t *l)
{
    core_lock();
    s_who = *who;
    s_login = *l;
    s_home = 0;
    s_fails = 0;
    s_acc.state = CHB_ACC_OK;
    s_acc.cloud = false;
    strlcpy(s_acc.email, who->email, sizeof(s_acc.email));
    strlcpy(s_acc.region, rr_cloud_region_of(who->host), sizeof(s_acc.region));
    core_unlock();
    save_account();
    rr_link_account(&l->r);
    ESP_LOGI(TAG, "Signed in (%s)", who->host);
    const rr_cloud_t r = refresh();
    if (r != RR_CLOUD_OK) {
        ESP_LOGW(TAG, "The account's robots couldn't be read yet");
    }
    core_emit(CHB_EV_ACCOUNT, NULL, NULL);
    return CHB_SIGN_OK;
}

chb_sign_t chb_core_send_code(const char *email, const char *region, char *detail, size_t detail_len)
{
    detail[0] = '\0';
    xSemaphoreTake(s_api, portMAX_DELAY);
    rr_who_t who;
    rr_cloud_t r = who_is(&who, email) ? rr_cloud_region(&who, region ? region : "") : RR_CLOUD_REJECTED;
    if (r == RR_CLOUD_OK) {
        r = rr_cloud_send_code(&who, detail, detail_len);
    }
    if (r == RR_CLOUD_OK) {
        s_pending = who;
        s_pending_ms = core_ms();
    }
    xSemaphoreGive(s_api);
    return r == RR_CLOUD_OK ? CHB_SIGN_CODE_SENT : sign_of(r);
}

chb_sign_t chb_core_sign_in_code(const char *email, const char *code, char *detail, size_t detail_len)
{
    detail[0] = '\0';
    rr_who_t who;
    if (!who_is(&who, email)) {
        return CHB_SIGN_REJECTED;
    }
    rr_login_t *l = calloc(1, sizeof(*l));
    if (!l) {
        return CHB_SIGN_NO_MEMORY;
    }
    chb_sign_t res = CHB_SIGN_CODE_WRONG; // also: no code was sent, or long ago
    xSemaphoreTake(s_api, portMAX_DELAY);
    if (strcasecmp(who.email, s_pending.email) == 0 && core_ms() < s_pending_ms + CODE_MS) {
        clock_set();
        const rr_cloud_t r = rr_cloud_sign_in_code(&s_pending, code, l, detail, detail_len);
        res = r == RR_CLOUD_OK ? signed_in(&s_pending, l) : sign_of(r);
        if (r == RR_CLOUD_OK) {
            memset(&s_pending, 0, sizeof(s_pending));
        }
    }
    xSemaphoreGive(s_api);
    memset(l, 0, sizeof(*l));
    free(l);
    return res;
}

chb_sign_t chb_core_sign_in_password(const char *email, const char *password, const char *region, char *detail,
                                     size_t detail_len)
{
    detail[0] = '\0';
    rr_login_t *l = calloc(1, sizeof(*l));
    if (!l) {
        return CHB_SIGN_NO_MEMORY;
    }
    xSemaphoreTake(s_api, portMAX_DELAY);
    rr_who_t who;
    rr_cloud_t r = who_is(&who, email) ? rr_cloud_region(&who, region ? region : "") : RR_CLOUD_REJECTED;
    if (r == RR_CLOUD_OK) {
        clock_set();
        r = rr_cloud_sign_in_password(&who, password, l, detail, detail_len);
    }
    const chb_sign_t res = r == RR_CLOUD_OK ? signed_in(&who, l) : sign_of(r);
    xSemaphoreGive(s_api);
    memset(l, 0, sizeof(*l));
    free(l);
    return res;
}

void chb_core_sign_out(bool forget_vacs)
{
    xSemaphoreTake(s_api, portMAX_DELAY);
    rr_link_account(NULL);
    core_lock();
    memset(&s_login, 0, sizeof(s_login));
    memset(&s_acc, 0, sizeof(s_acc));
    s_who.email[0] = s_who.host[0] = '\0';
    s_home = 0;
    s_refresh_at = INT64_MAX;
    free(s_dev);
    s_dev = NULL;
    s_devs = 0;
    s_scenes = 0;
    core_unlock();
    chb_settings_erase("a_rr");
    chb_settings_erase("t_rr");
    if (forget_vacs) {
        char(*ids)[CHB_ID_LEN] = malloc(CHB_VACS_MAX * CHB_ID_LEN);
        const int n = ids ? chb_core_vacs(ids) : 0;
        for (int i = 0; i < n; i++) {
            chb_core_remove(ids[i]);
        }
        free(ids);
    } else {
        account_keys_save(); // they go on over the home network
    }
    xSemaphoreGive(s_api);
    ESP_LOGI(TAG, "Signed out");
    core_emit(CHB_EV_SCENES, NULL, NULL);
    core_emit(CHB_EV_ACCOUNT, NULL, NULL);
}

void chb_core_account(chb_account_t *out)
{
    core_lock();
    *out = s_acc;
    core_unlock();
}

// ---- Its robots and routines ----------------------------------------------------------------------

int chb_core_found(chb_found_t *out, int max, bool again)
{
    core_lock();
    const bool none = !s_dev;
    core_unlock();
    if (again || none) {
        xSemaphoreTake(s_api, portMAX_DELAY);
        const rr_cloud_t r = refresh();
        xSemaphoreGive(s_api);
        if (r != RR_CLOUD_OK) {
            return -1;
        }
    }
    int n = 0;
    core_lock();
    for (int i = 0; i < s_devs && n < max; i++) {
        out[n] = s_dev[i].f;
        out[n].added = core_find(out[n].id) >= 0;
        n++;
    }
    core_unlock();
    return n;
}

esp_err_t chb_core_add(const char *id)
{
    vac_t *x = calloc(1, sizeof(*x));
    cJSON *plat = chb_settings_load_obj("plat");
    int aid = (int)chb_json_num(plat, "next_aid", 2);
    aid = aid < 2 ? 2 : aid;
    if (!x || !plat) {
        free(x);
        cJSON_Delete(plat);
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = ESP_ERR_NOT_FOUND;
    int slot = -1;
    core_lock();
    for (int i = 0; i < s_devs; i++) {
        const device_t *d = &s_dev[i];
        if (strcmp(d->f.id, id) != 0) {
            continue;
        }
        if (d->f.fit != CHB_FIT_OK) {
            err = ESP_ERR_NOT_SUPPORTED;
        } else if (core_find(id) >= 0) {
            err = ESP_ERR_INVALID_STATE;
        } else {
            strlcpy(x->v.id, id, sizeof(x->v.id));
            strlcpy(x->v.model, d->f.model, sizeof(x->v.model));
            strlcpy(x->v.serial, d->serial, sizeof(x->v.serial));
            strlcpy(x->v.firmware, d->firmware, sizeof(x->v.firmware));
            strlcpy(x->app_name, d->f.name[0] ? d->f.name : "Robot", sizeof(x->app_name));
            strlcpy(x->v.name, x->app_name, sizeof(x->v.name));
            strlcpy(x->local_key, d->key, sizeof(x->local_key));
            strcpy(x->more, d->more);
            x->features = d->features;
            x->dock = -1;
            x->v.shared = d->f.shared;
            x->v.aid = (uint16_t)aid;
            // Useful to most, and few enough to keep the Home app tidy. The
            // routines are the person's own, made to be started by hand.
            x->v.show = CHB_SHOW_SCENES | CHB_SHOW_DOCK | CHB_SHOW_IS_STUCK | CHB_SHOW_IS_DONE;
            err = core_adopt(x, &slot);
        }
        break;
    }
    core_unlock();
    if (err == ESP_OK) {
        chb_json_set_num(plat, "next_aid", aid + 1);
        chb_settings_save("plat", plat);
        core_save(slot);
        account_keys_save();
        rr_link_robot(slot, id, x->local_key, NULL);
        ESP_LOGI(TAG, "%s was added", g_vac[slot].v.slug);
        account_refresh_soon(); // its routines
        core_emit(CHB_EV_LIST, NULL, NULL);
    }
    memset(x, 0, sizeof(*x));
    free(x);
    cJSON_Delete(plat);
    return err;
}

int chb_core_scenes(chb_scene_t out[CHB_SCENES_MAX])
{
    // Bits by slot inside, by the list's order outside.
    char(*ids)[CHB_ID_LEN] = malloc(CHB_VACS_MAX * CHB_ID_LEN);
    const int vacs = ids ? chb_core_vacs(ids) : 0;
    core_lock();
    const int n = s_scene ? s_scenes : 0;
    for (int i = 0; i < n; i++) {
        out[i] = s_scene[i];
        out[i].vacs = 0;
        for (int k = 0; k < vacs; k++) {
            const int slot = core_find(ids[k]);
            out[i].vacs |= slot >= 0 && (s_scene[i].vacs & 1u << slot) ? 1u << k : 0;
        }
    }
    core_unlock();
    free(ids);
    return n;
}

bool chb_core_scene_run(uint32_t id)
{
    bool known = false;
    core_lock();
    for (int i = 0; i < s_scenes; i++) {
        known |= s_scene[i].id == id;
    }
    const bool ok = known && s_acc.state == CHB_ACC_OK;
    core_unlock();
    const job_t j = {.what = J_SCENE, .id = id};
    return ok && xQueueSend(s_jobs, &j, 0) == pdTRUE;
}
