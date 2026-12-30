// SPDX-License-Identifier: GPL-3.0-or-later

#include "rr_sched.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void rr_scheds_free(rr_scheds_t *l)
{
    for (int i = 0; l && i < l->n; i++) {
        cJSON_Delete(l->s[i].more);
        l->s[i].more = NULL;
    }
    if (l) {
        l->n = 0;
    }
}

static const cJSON *get(const cJSON *o, const char *name)
{
    return cJSON_GetObjectItemCaseSensitive(o, name);
}

// Text, or a whole number as text: IDs come as either.
static bool text_of(const cJSON *v, char *out, size_t len)
{
    int n = -1;
    if (cJSON_IsString(v)) {
        n = snprintf(out, len, "%s", v->valuestring);
    } else if (cJSON_IsNumber(v)) {
        n = snprintf(out, len, "%.0f", v->valuedouble);
    }
    if (n <= 0 || (size_t)n >= len) {
        out[0] = '\0';
        return false;
    }
    return true;
}

static int num_of(const cJSON *o, const char *name)
{
    const cJSON *v = get(o, name);
    if (cJSON_IsNumber(v)) {
        return v->valueint;
    }
    if (cJSON_IsString(v) && v->valuestring[0]) {
        char *end;
        const long n = strtol(v->valuestring, &end, 10);
        return *end ? -1 : (int)n;
    }
    return -1;
}

// ---- When --------------------------------------------------------------------

static bool whole(const char *s, int min, int max, uint8_t *out)
{
    char *end;
    if (s[0] < '0' || s[0] > '9') {
        return false;
    }
    const long n = strtol(s, &end, 10);
    if (*end || n < min || n > max) {
        return false;
    }
    *out = (uint8_t)n;
    return true;
}

static bool any(const char *s)
{
    return strcmp(s, "*") == 0 || strcmp(s, "?") == 0;
}

// "1,2,5-7"; 7 is Sunday too
static bool days_of(const char *s, uint8_t *days)
{
    *days = 0;
    if (any(s)) {
        *days = 0x7f;
        return true;
    }
    while (*s) {
        if (*s < '0' || *s > '7') {
            return false;
        }
        int from = *s++ - '0', to = from;
        if (*s == '-') {
            s++;
            if (*s < '0' || *s > '7') {
                return false;
            }
            to = *s++ - '0';
        }
        if (to < from || (*s && *s != ',') || (*s == ',' && !s[1])) {
            return false;
        }
        for (; from <= to; from++) {
            *days |= (uint8_t)(1u << from % 7);
        }
        s += *s == ',';
    }
    return *days != 0;
}

bool rr_sched_cron_read(const char *cron, rr_sched_t *s)
{
    char f[5][20], extra;
    s->other = true;
    if (!cron ||
        sscanf(cron, "%19s %19s %19s %19s %19s %c", f[0], f[1], f[2], f[3], f[4], &extra) != 5 ||
        !whole(f[0], 0, 59, &s->m) || !whole(f[1], 0, 23, &s->h)) {
        return false;
    }
    if (any(f[2]) && any(f[3])) {
        s->once = false;
        s->other = !days_of(f[4], &s->days);
    } else {
        s->once = whole(f[2], 1, 31, &s->day) && whole(f[3], 1, 12, &s->month) && any(f[4]);
        s->other = !s->once;
    }
    return !s->other;
}

void rr_sched_cron(const rr_sched_t *s, bool cloud, char *out, size_t out_len)
{
    if (s->once) {
        snprintf(out, out_len, "%u %u %u %u %s", s->m, s->h, s->day, s->month, cloud ? "?" : "*");
        return;
    }
    int n = snprintf(out, out_len, "%u %u %s * ", s->m, s->h, cloud ? "?" : "*");
    for (int d = 0, k = 0; d < 7 && n > 0 && (size_t)n < out_len; d++) {
        if (s->days & 1u << d) {
            n += snprintf(out + n, out_len - (size_t)n, "%s%d", k++ ? "," : "", d);
        }
    }
}

// ---- What ----------------------------------------------------------------------

// "16,17"; "0" or nothing for everywhere
static void rooms_of(const cJSON *v, rr_sched_t *s)
{
    char t[160];
    s->n_rooms = 0;
    if (!v || cJSON_IsNull(v) || (cJSON_IsString(v) && !v->valuestring[0])) {
        return;
    }
    if (!text_of(v, t, sizeof(t))) {
        s->other = true; // a list, or a longer one than any home has
        return;
    }
    for (const char *p = t; *p;) {
        char *end;
        const long id = strtol(p, &end, 10);
        if (end == p || id < 0 || id > 255 || (*end && *end != ',') || s->n_rooms == RR_SCHED_ROOMS_MAX) {
            s->other = true;
            s->n_rooms = 0;
            return;
        }
        if (id) {
            s->rooms[s->n_rooms++] = (uint16_t)id;
        }
        p = *end ? end + 1 : end;
    }
}

static void settings_of(const cJSON *o, rr_sched_t *s)
{
    s->fan = num_of(o, "fan_power");
    s->water = num_of(o, "water_box_mode");
    s->route = num_of(o, "mop_mode");
    s->repeat = num_of(o, "repeat");
    rooms_of(get(o, "segments"), s);
    s->more = cJSON_IsObject(o) ? cJSON_Duplicate(o, true) : cJSON_CreateObject();
}

bool rr_scheds_read(const cJSON *result, rr_scheds_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!cJSON_IsArray(result)) {
        return false;
    }
    const cJSON *e;
    cJSON_ArrayForEach(e, result) {
        // [id, "on", [cron, [method, settings]]]
        const cJSON *what = cJSON_GetArrayItem(e, 2), *act = cJSON_GetArrayItem(what, 1);
        const cJSON *cron = cJSON_GetArrayItem(what, 0), *on = cJSON_GetArrayItem(e, 1);
        const cJSON *how = cJSON_GetArrayItem(act, 0), *set = cJSON_GetArrayItem(act, 1);
        rr_sched_t *s = &out->s[out->n];
        if (out->n == RR_SCHEDS_MAX || !cJSON_IsArray(e) || !text_of(cJSON_GetArrayItem(e, 0), s->id, sizeof(s->id)) ||
            !cJSON_IsString(cron)) {
            continue;
        }
        strcpy(s->wire, s->id);
        s->on = cJSON_IsString(on) && strcmp(on->valuestring, "on") == 0;
        rr_sched_cron_read(cron->valuestring, s);
        const bool said = s->other;
        settings_of(set, s);
        // Settings by position (["start_clean", 102, "16,17"]) come from
        // robots that would want them back the same way.
        s->other |= said || !cJSON_IsString(how) || strcmp(how->valuestring, "start_clean") != 0 ||
                    cJSON_GetArraySize(act) > 2 || (cJSON_IsNumber(set));
        out->n++;
    }
    return true;
}

bool rr_scheds_read_jobs(const cJSON *result, rr_scheds_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!cJSON_IsArray(result)) {
        return false;
    }
    const cJSON *e;
    cJSON_ArrayForEach(e, result) {
        const cJSON *p = get(e, "param"), *cron = get(e, "cron");
        cJSON *own = cJSON_IsString(p) ? cJSON_Parse(p->valuestring) : NULL;
        const cJSON *params = get(own ? own : p, "params"), *how = get(own ? own : p, "method");
        const cJSON *set = cJSON_GetArrayItem(params, 0);
        rr_sched_t *s = &out->s[out->n];
        if (out->n < RR_SCHEDS_MAX && cJSON_IsString(cron) && text_of(get(e, "id"), s->job, sizeof(s->job)) &&
            text_of(get(set, "name"), s->id, sizeof(s->id))) {
            strcpy(s->wire, s->id);
            s->on = !cJSON_IsFalse(get(e, "enabled"));
            rr_sched_cron_read(cron->valuestring, s);
            const bool said = s->other;
            settings_of(set, s);
            s->other |= said || !cJSON_IsString(how) || strcmp(how->valuestring, "server_scheduled_start") != 0 ||
                        cJSON_GetArraySize(params) != 1;
            out->n++;
        } else {
            memset(s, 0, out->n < RR_SCHEDS_MAX ? sizeof(*s) : 0);
        }
        cJSON_Delete(own);
    }
    return true;
}

bool rr_scheds_read_robot(const cJSON *result, rr_scheds_t *l)
{
    if (!cJSON_IsArray(result)) {
        return false;
    }
    bool there[RR_SCHEDS_MAX] = {false};
    const cJSON *e;
    cJSON_ArrayForEach(e, result) {
        // [id, "on", floor], or on the S6 MaxV ["Y <id> 1 1 <cron> app_start", 0]
        // and [the same, "off", 0]; that one wants the whole text back.
        char wire[96], id[24];
        const cJSON *on = cJSON_GetArrayItem(e, 1);
        if (!cJSON_IsArray(e) || !text_of(cJSON_GetArrayItem(e, 0), wire, sizeof(wire))) {
            continue;
        }
        if (sscanf(wire, "Y %23s", id) != 1) {
            snprintf(id, sizeof(id), "%.23s", wire);
        }
        for (int i = 0; i < l->n; i++) {
            if (strcmp(l->s[i].id, id) == 0) {
                there[i] = true;
                strcpy(l->s[i].wire, wire);
                l->s[i].on = !cJSON_IsString(on) || strcmp(on->valuestring, "off") != 0;
            }
        }
    }
    for (int i = 0; i < l->n; i++) {
        if (!there[i]) { // a record left behind: it never starts anything
            l->s[i].on = false;
            l->s[i].other = true;
        }
    }
    return true;
}

// ---- Writing them -----------------------------------------------------------------

static void put(cJSON *o, const char *name, cJSON *v)
{
    if (v && cJSON_HasObjectItem(o, name)) {
        cJSON_ReplaceItemInObjectCaseSensitive(o, name, v);
    } else if (v) {
        cJSON_AddItemToObject(o, name, v);
    }
}

static void put_code(cJSON *o, const char *name, int code, bool all, int otherwise)
{
    if (code >= 0) {
        put(o, name, cJSON_CreateNumber(code));
    } else if (all) {
        put(o, name, cJSON_CreateNumber(otherwise));
    }
}

// What it does, over what it had: settings this firmware doesn't know stay.
// Newer robots refuse a schedule that leaves anything out.
static cJSON *settings(const rr_sched_t *s, bool all, int map)
{
    cJSON *o = s->more ? cJSON_Duplicate(s->more, true) : cJSON_CreateObject();
    if (!o) {
        return NULL;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(o, "name");
    put_code(o, "fan_power", s->fan, all, 102);
    put_code(o, "water_box_mode", s->water, all, 202);
    put_code(o, "mop_mode", s->route, all, 300);
    put_code(o, "repeat", s->repeat, all, 1);
    char t[RR_SCHED_ROOMS_MAX * 4 + 1] = "0";
    for (int i = 0, n = 0; i < s->n_rooms; i++) {
        n += snprintf(t + n, sizeof(t) - (size_t)n, "%s%u", i ? "," : "", s->rooms[i]);
    }
    if (all || s->n_rooms || cJSON_HasObjectItem(o, "segments")) {
        put(o, "segments", cJSON_CreateString(t));
    }
    if (all && !cJSON_HasObjectItem(o, "clean_mop")) {
        put(o, "clean_mop", cJSON_CreateNumber(1));
    }
    if (all && (map != RR_SCHED_SAME || !cJSON_HasObjectItem(o, "map_index"))) {
        put(o, "map_index", cJSON_CreateNumber(s->n_rooms && map >= 0 ? map : -1));
    }
    return o;
}

cJSON *rr_sched_params(const rr_sched_t *s, bool newer, int map)
{
    char cron[48];
    rr_sched_cron(s, false, cron, sizeof(cron));
    cJSON *act = cJSON_CreateArray(), *what = cJSON_CreateArray(), *e = cJSON_CreateArray(), *data = cJSON_CreateArray();
    cJSON_AddItemToArray(act, cJSON_CreateString("start_clean"));
    cJSON_AddItemToArray(act, settings(s, newer, map));
    cJSON_AddItemToArray(what, cJSON_CreateString(cron));
    cJSON_AddItemToArray(what, act);
    cJSON_AddItemToArray(e, cJSON_CreateString(s->id));
    cJSON_AddItemToArray(e, what);
    cJSON_AddItemToArray(data, e);
    if (!newer) {
        return data;
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(o, "data", data);
    cJSON_AddNumberToObject(o, "need_retry", 1);
    return o;
}

cJSON *rr_sched_job(const rr_sched_t *s, bool create, int map)
{
    char cron[48];
    rr_sched_cron(s, true, cron, sizeof(cron));
    cJSON *o = cJSON_CreateObject(), *p = cJSON_CreateObject(), *params = cJSON_CreateArray();
    if (create) {
        cJSON_AddStringToObject(o, "id", "");
    }
    cJSON_AddStringToObject(o, "cron", cron);
    cJSON_AddBoolToObject(o, "repeated", !s->once);
    cJSON_AddBoolToObject(o, "enabled", s->on);
    cJSON *set = settings(s, true, map);
    cJSON_AddStringToObject(set, "name", s->id);
    cJSON_AddItemToArray(params, set);
    cJSON_AddNumberToObject(p, "id", 1);
    cJSON_AddStringToObject(p, "method", "server_scheduled_start");
    cJSON_AddItemToObject(p, "params", params);
    cJSON_AddItemToObject(o, "param", p);
    return o;
}

bool rr_sched_job_id(const cJSON *result, char *out, size_t out_len)
{
    out[0] = '\0';
    if (!text_of(cJSON_IsObject(result) ? get(result, "id") : result, out, out_len)) {
        return false;
    }
    if (out[strspn(out, "0123456789")]) { // "ok", "done"
        out[0] = '\0';
        return false;
    }
    return true;
}

int rr_sched_newer(const cJSON *init_status)
{
    const cJSON *o = cJSON_IsArray(init_status) ? cJSON_GetArrayItem(init_status, 0) : init_status;
    const cJSON *f = get(get(o, "local_info"), "featureset");
    if (cJSON_IsNumber(f) && f->valuedouble >= 0) {
        // Wider than an int, and a double keeps the low bit up to 2^53.
        return (int)((uint64_t)f->valuedouble & 1);
    }
    if (cJSON_IsString(f) && f->valuestring[0] >= '0' && f->valuestring[0] <= '9') {
        return (int)(strtoull(f->valuestring, NULL, 10) & 1);
    }
    return -1;
}

bool rr_sched_wrong_kind(const cJSON *error)
{
    const cJSON *m = get(error, "message");
    return num_of(error, "code") == -10005 && cJSON_IsString(m) && strstr(m->valuestring, "type");
}
