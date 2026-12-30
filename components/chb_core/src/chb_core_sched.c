// SPDX-License-Identifier: GPL-3.0-or-later
//
// Schedules. A change never leaves a home without the one it had: the new
// one is written first, then its record in the cloud, and only then the
// old one goes; when a step fails, those before it are taken back.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "chb_core_priv.h"
#include "esp_log.h"
#include "esp_random.h"
#include "rr_cloud.h"

static const char *TAG = "sched";

typedef chb_sched_res_t res_t;

static res_t said(chb_sched_t r)
{
    return (res_t){.r = r};
}

static bool fine(res_t *a)
{
    if (a->r != CHB_SCHED_OK) {
        return false;
    }
    cJSON_Delete(a->said);
    a->said = NULL;
    return true;
}

// Asks the robot. An OK answer is in `said`.
static res_t ask(const char *id, const char *method, const char *params)
{
    res_t a = {.r = CHB_SCHED_ROBOT};
    a.rpc = chb_core_rpc(id, method, params, &a.said);
    if (a.rpc == CHB_RPC_OK) {
        a.r = CHB_SCHED_OK;
    }
    return a;
}

// The same with these params, which it takes.
static res_t tell(const char *id, const char *method, cJSON *params)
{
    char *text = cJSON_PrintUnformatted(params);
    cJSON_Delete(params);
    res_t a = text ? ask(id, method, text) : (res_t){.r = CHB_SCHED_NO_MEMORY};
    cJSON_free(text);
    return a;
}

static int kind_of(const char *id)
{
    core_lock();
    const int slot = core_find(id);
    const int k = slot < 0 ? SCHED_ASK : g_vac[slot].sched;
    core_unlock();
    return k;
}

static void set_kind(const char *id, bool newer)
{
    core_lock();
    const int slot = core_find(id);
    if (slot >= 0) {
        g_vac[slot].sched = newer ? SCHED_NEWER : SCHED_OLDER;
    }
    core_unlock();
}

// Which kind the robot keeps. It says so when it is asked what it can do;
// those that don't are older ones.
static res_t kind(const char *id, bool *newer)
{
    if (kind_of(id) == SCHED_ASK) {
        res_t a = ask(id, "app_get_init_status", NULL);
        if (a.r != CHB_SCHED_OK && a.rpc != CHB_RPC_UNKNOWN && a.rpc != CHB_RPC_REFUSED) {
            return a;
        }
        set_kind(id, a.r == CHB_SCHED_OK && rr_sched_newer(a.said) == 1);
        cJSON_Delete(a.said);
    }
    *newer = kind_of(id) == SCHED_NEWER;
    return said(CHB_SCHED_OK);
}

static chb_sched_t meaning(rr_cloud_t r)
{
    return r == RR_CLOUD_OK ? CHB_SCHED_OK : r == RR_CLOUD_NO_MEMORY ? CHB_SCHED_NO_MEMORY : CHB_SCHED_CLOUD;
}

// The cloud's record: written, or removed without `s`. A new one's ID goes
// to `job`.
static res_t record(const char *id, char *job, size_t job_len, const rr_sched_t *s, int map)
{
    rr_rriot_t *r = malloc(sizeof(*r));
    if (!r || !account_take(r)) {
        res_t a = said(r ? CHB_SCHED_ACCOUNT : CHB_SCHED_NO_MEMORY);
        free(r);
        return a;
    }
    cJSON *what = s ? rr_sched_job(s, !job[0], map) : NULL, *out = NULL;
    const bool add = s && !job[0];
    chb_sched_t res = s && !what ? CHB_SCHED_NO_MEMORY : meaning(rr_cloud_job_write(r, id, job, what, &out));
    if (res == CHB_SCHED_OK && add && !rr_sched_job_id(out, job, job_len)) {
        res = CHB_SCHED_CLOUD;
    }
    account_give(r);
    free(r);
    cJSON_Delete(what);
    cJSON_Delete(out);
    return said(res);
}

res_t chb_core_scheds(const char *id, rr_scheds_t *out)
{
    memset(out, 0, sizeof(*out));
    bool newer;
    res_t a = kind(id, &newer);
    if (a.r != CHB_SCHED_OK) {
        return a;
    }
    if (!newer) {
        a = ask(id, "get_timer", NULL);
        if (a.r == CHB_SCHED_OK && !rr_scheds_read(a.said, out)) {
            ESP_LOGW(TAG, "The robot's schedules can't be read");
        }
        fine(&a);
        return a;
    }
    rr_rriot_t *r = malloc(sizeof(*r));
    if (!r || !account_take(r)) {
        a = said(r ? CHB_SCHED_ACCOUNT : CHB_SCHED_NO_MEMORY);
        free(r);
        return a;
    }
    cJSON *jobs = NULL;
    a = said(meaning(rr_cloud_jobs(r, id, &jobs)));
    account_give(r);
    free(r);
    if (a.r == CHB_SCHED_OK && rr_scheds_read_jobs(jobs, out) && out->n) {
        a = ask(id, "get_server_timer", NULL);
        if (a.r == CHB_SCHED_OK) {
            rr_scheds_read_robot(a.said, out);
        } else {
            rr_scheds_free(out);
        }
        fine(&a);
    }
    cJSON_Delete(jobs);
    return a;
}

static rr_sched_t *in(rr_scheds_t *l, const char *sched)
{
    for (int i = 0; i < l->n; i++) {
        if (strcmp(l->s[i].id, sched) == 0) {
            return &l->s[i];
        }
    }
    return NULL;
}

static cJSON *one(const char *text)
{
    cJSON *a = cJSON_CreateArray();
    cJSON_AddItemToArray(a, cJSON_CreateString(text));
    return a;
}

static res_t turn(const char *id, bool newer, const rr_sched_t *s, bool on)
{
    // [id, "on"], in another list for newer robots
    cJSON *p = one(newer ? s->wire : s->id);
    cJSON_AddItemToArray(p, cJSON_CreateString(on ? "on" : "off"));
    if (newer) {
        cJSON *outer = cJSON_CreateArray();
        cJSON_AddItemToArray(outer, p);
        p = outer;
    }
    return tell(id, newer ? "upd_server_timer" : "upd_timer", p);
}

static res_t drop(const char *id, bool newer, const rr_sched_t *s)
{
    const char *method = newer ? "del_server_timer" : "del_timer";
    res_t a = tell(id, method, one(s->id));
    if (a.r == CHB_SCHED_ROBOT && a.rpc == CHB_RPC_REFUSED && strcmp(s->wire, s->id) != 0) {
        cJSON_Delete(a.said);
        a = tell(id, method, one(s->wire));
    }
    return a;
}

// Takes back what a failed step left.
static void undo(const char *id, bool newer, const rr_sched_t *s)
{
    res_t a = drop(id, newer, s);
    cJSON_Delete(a.said);
}

static void name_it(rr_sched_t *s, bool newer)
{
    // The maker's app names them by the time, newer ones in ms.
    const time_t now = time(NULL);
    const unsigned long long t = now > 1750000000 ? (unsigned long long)now : 1750000000ull + esp_random() % 100000000;
    if (newer) {
        snprintf(s->id, sizeof(s->id), "%llu%03u", t, (unsigned)(esp_random() % 1000));
    } else {
        snprintf(s->id, sizeof(s->id), "%llu", t);
    }
    strcpy(s->wire, s->id);
}

// The robot's part of a new schedule: it is on afterwards, or off when it
// should be. Some models are of the other kind than they say.
static res_t write_it(const char *id, bool *newer, rr_sched_t *s, int map)
{
    res_t a;
    for (int i = 0;; i++) {
        name_it(s, *newer);
        a = tell(id, *newer ? "set_server_timer" : "set_timer", rr_sched_params(s, *newer, map));
        if (i || a.r != CHB_SCHED_ROBOT || a.rpc != CHB_RPC_REFUSED || !rr_sched_wrong_kind(a.said)) {
            break;
        }
        cJSON_Delete(a.said);
        *newer = !*newer;
        set_kind(id, *newer);
    }
    if (fine(&a) && !s->on) {
        a = turn(id, *newer, s, false);
        if (!fine(&a)) {
            undo(id, *newer, s);
        }
    }
    return a;
}

res_t chb_core_sched_set(const char *id, const rr_sched_t *what)
{
    rr_scheds_t *l = malloc(sizeof(*l));
    rr_sched_t *s = malloc(sizeof(*s));
    if (!l || !s) {
        free(l);
        free(s);
        return said(CHB_SCHED_NO_MEMORY);
    }
    *s = *what;
    s->more = NULL;
    s->job[0] = '\0';
    res_t a = chb_core_scheds(id, l);
    const rr_sched_t *was = a.r == CHB_SCHED_OK && what->id[0] ? in(l, what->id) : NULL;
    bool newer = kind_of(id) == SCHED_NEWER;
    const bool before = newer;
    if (a.r != CHB_SCHED_OK) {
        // as it is
    } else if (what->id[0] && !was) {
        a = said(CHB_SCHED_GONE);
    } else if (was && was->other) {
        a = said(CHB_SCHED_FIXED);
    } else if (!was && l->n == RR_SCHEDS_MAX) {
        a = said(CHB_SCHED_FULL);
    } else {
        core_lock();
        const int slot = core_find(id);
        int map = slot < 0 ? -1 : g_vac[slot].v.st.map;
        core_unlock();
        if (was) {
            s->more = was->more;
            strcpy(s->job, was->job);
            if (s->n_rooms == was->n_rooms && !memcmp(s->rooms, was->rooms, sizeof(s->rooms[0]) * (size_t)s->n_rooms)) {
                map = RR_SCHED_SAME; // they may be on another floor than the one it is on now
            }
        }
        a = write_it(id, &newer, s, map);
        if (a.r == CHB_SCHED_OK && newer) {
            a = record(id, s->job, sizeof(s->job), s, map);
        }
        if (a.r == CHB_SCHED_OK && was) {
            a = drop(id, before, was);
            if (!fine(&a) && was->job[0]) {
                char job[sizeof(was->job)];
                strcpy(job, was->job);
                record(id, job, sizeof(job), was, RR_SCHED_SAME);
            }
        }
        if (a.r != CHB_SCHED_OK) {
            ESP_LOGW(TAG, "A schedule wasn't saved (%s)", a.r == CHB_SCHED_ROBOT ? "the robot" : "the cloud");
            undo(id, newer, s);
        }
    }
    rr_scheds_free(l);
    free(l);
    free(s);
    return a;
}

res_t chb_core_sched_turn(const char *id, const char *sched, bool on)
{
    rr_scheds_t *l = malloc(sizeof(*l));
    if (!l) {
        return said(CHB_SCHED_NO_MEMORY);
    }
    res_t a = chb_core_scheds(id, l);
    rr_sched_t *s = a.r == CHB_SCHED_OK ? in(l, sched) : NULL;
    const bool newer = kind_of(id) == SCHED_NEWER;
    if (a.r == CHB_SCHED_OK && !s) {
        a = said(CHB_SCHED_GONE);
    } else if (s) {
        a = turn(id, newer, s, on);
        // The record says so too, else the maker's app shows it as it was. One
        // the bridge can't write itself stays as it is: the robot decides.
        if (fine(&a) && newer && s->job[0] && !s->other) {
            s->on = on;
            a = record(id, s->job, sizeof(s->job), s, RR_SCHED_SAME);
            if (a.r != CHB_SCHED_OK) {
                res_t b = turn(id, newer, s, !on);
                cJSON_Delete(b.said);
            }
        }
    }
    rr_scheds_free(l);
    free(l);
    return a;
}

res_t chb_core_sched_remove(const char *id, const char *sched)
{
    rr_scheds_t *l = malloc(sizeof(*l));
    if (!l) {
        return said(CHB_SCHED_NO_MEMORY);
    }
    res_t a = chb_core_scheds(id, l);
    rr_sched_t *s = a.r == CHB_SCHED_OK ? in(l, sched) : NULL;
    const bool newer = kind_of(id) == SCHED_NEWER;
    if (a.r == CHB_SCHED_OK && !s) {
        a = said(CHB_SCHED_GONE);
    } else if (s) {
        // The robot first: a record alone starts nothing. It may not know it
        // any more, which is what was asked for.
        a = drop(id, newer, s);
        if (a.r == CHB_SCHED_ROBOT && a.rpc == CHB_RPC_REFUSED && s->other) {
            a.r = CHB_SCHED_OK;
        }
        if (fine(&a) && newer && s->job[0]) {
            a = record(id, s->job, sizeof(s->job), NULL, -1);
        }
    }
    rr_scheds_free(l);
    free(l);
    return a;
}
