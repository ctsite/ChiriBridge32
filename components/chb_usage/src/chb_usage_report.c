// SPDX-License-Identifier: GPL-3.0-or-later

#include "chb_usage_report.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

const char *usage_kind_name(usage_kind_t kind)
{
    switch (kind) {
    case USAGE_FIRST:
        return "first";
    case USAGE_UPDATE:
        return "update";
    default:
        return "daily";
    }
}

// ---- The report -------------------------------------------------------------

static bool digit(char c)
{
    return c >= '0' && c <= '9';
}

static bool small(char c)
{
    return c >= 'a' && c <= 'z';
}

// Three parts with dots between them, such as roborock.vacuum.a00.
static bool plain(const char *s)
{
    int parts = 1;
    size_t in_part = 0;
    for (; *s; s++) {
        if (*s == '.') {
            if (!in_part) {
                return false;
            }
            parts++;
            in_part = 0;
        } else if (digit(*s) || small(*s) || (in_part && (*s == '_' || *s == '-'))) {
            in_part++;
        } else {
            return false;
        }
    }
    return parts == 3 && in_part;
}

// Whether the text holds the other one, whatever the case. A short one
// could be part of a model by chance.
static bool holds(const char *s, const char *part)
{
    const size_t n = part ? strlen(part) : 0;
    for (; n >= 6 && *s; s++) {
        if (strncasecmp(s, part, n) == 0) {
            return true;
        }
    }
    return false;
}

bool usage_model(const char *model, const char *serial, const char *id, char out[USAGE_MODEL_LEN])
{
    out[0] = '\0';
    if (strlen(model) >= USAGE_MODEL_LEN || !plain(model)) {
        return false;
    }
    int digits = 0, hex = 0;
    for (const char *p = model; *p; p++) {
        digits = digit(*p) ? digits + 1 : 0;
        hex = digit(*p) || (*p >= 'a' && *p <= 'f') ? hex + 1 : 0;
        if (digits >= 8 || hex >= 12) { // a serial number, a MAC address
            return false;
        }
    }
    if (holds(model, serial) || holds(model, id)) {
        return false;
    }
    strcpy(out, model);
    return true;
}

void usage_add_robot(usage_report_t *r, const char *model, bool cloud)
{
    int i = 0;
    while (i < r->n_models && strcmp(r->models[i].model, model) != 0) {
        i++;
    }
    if (i == USAGE_MODELS_MAX) {
        return;
    }
    usage_model_t *m = &r->models[i];
    if (i == r->n_models) {
        r->n_models++;
        snprintf(m->model, sizeof(m->model), "%s", model);
        m->robots = m->cloud_robots = 0;
    }
    m->robots++;
    m->cloud_robots += cloud;
}

// The length of a number of up to three digits, 0 when there is none.
static size_t number(const char *p)
{
    const size_t n = strspn(p, "0123456789");
    return n <= 3 ? n : 0;
}

void usage_version(const char *version, char out[USAGE_VERSION_LEN])
{
    static const char beta[] = "-beta.";
    const char *p = version;
    for (int i = 0; i < 3; i++) {
        const size_t n = number(p);
        if (!n || (i < 2 && p[n] != '.')) {
            strcpy(out, "0.0.0");
            return;
        }
        p += n + (i < 2);
    }
    if (strncmp(p, beta, sizeof(beta) - 1) == 0 && number(p + sizeof(beta) - 1)) {
        p += sizeof(beta) - 1;
        p += number(p);
    }
    snprintf(out, USAGE_VERSION_LEN, "%.*s", (int)(p - version), version);
}

static int by_model(const void *a, const void *b)
{
    return strcmp(((const usage_model_t *)a)->model, ((const usage_model_t *)b)->model);
}

static double at_most(int64_t n, int64_t max)
{
    return (double)(n < max ? n : max);
}

// An empty text is one that isn't known.
static bool add_text(cJSON *o, const char *name, const char *text)
{
    return text[0] ? cJSON_AddStringToObject(o, name, text) : cJSON_AddNullToObject(o, name);
}

// How long it runs, how often it restarted and why.
static bool add_health(cJSON *o, const usage_report_t *r)
{
    const chb_restarts_t *n = &r->restarts;
    bool ok = cJSON_AddNumberToObject(o, "uptime_h", at_most(r->uptime_s / 3600, USAGE_HOURS_MAX));
    cJSON *list = ok ? cJSON_AddObjectToObject(o, "restarts") : NULL;
    ok = list != NULL;
    for (int i = 0; ok && i < CHB_RESTART_CAUSES; i++) {
        ok = cJSON_AddNumberToObject(list, chb_restart_cause_name(i), at_most(n->n[i], USAGE_RESTARTS_MAX));
    }
    const bool crashed = n->n[CHB_RESTART_CRASH] || n->n[CHB_RESTART_WATCHDOG];
    ok = ok && (crashed && n->crash_after_h != CHB_CRASH_AFTER_UNKNOWN
                    ? cJSON_AddNumberToObject(o, "crash_after_h", n->crash_after_h)
                    : cJSON_AddNullToObject(o, "crash_after_h"));
    // Only the project's own builds can be looked up, so others don't tell.
    char at[CHB_CRASH_AT * 9 + 1] = "";
    for (int i = 0, k = 0; crashed && r->official && i < CHB_CRASH_AT && n->crash_at[i]; i++) {
        k += snprintf(at + k, sizeof(at) - (size_t)k, "%s%08" PRIx32, i ? " " : "", n->crash_at[i]);
    }
    return ok && add_text(o, "crash_at", at);
}

cJSON *usage_report_json(usage_report_t *r, usage_kind_t kind)
{
    qsort(r->models, (size_t)r->n_models, sizeof(r->models[0]), by_model);
    int robots = 0;
    for (int i = 0; i < r->n_models; i++) {
        robots += r->models[i].robots;
    }

    cJSON *o = cJSON_CreateObject();
    bool ok = o && cJSON_AddNumberToObject(o, "schema", USAGE_SCHEMA) &&
              cJSON_AddStringToObject(o, "report", usage_kind_name(kind));
    if (kind == USAGE_UPDATE) {
        ok = ok && cJSON_AddStringToObject(o, "updated_from", r->updated_from);
    }
    ok = ok && add_text(o, "id", r->id) &&
         cJSON_AddStringToObject(o, "firmware", r->firmware) && cJSON_AddBoolToObject(o, "official", r->official) &&
         cJSON_AddStringToObject(o, "build", r->build) && cJSON_AddStringToObject(o, "channel", r->channel) &&
         cJSON_AddBoolToObject(o, "psram", r->psram) &&
         cJSON_AddStringToObject(o, "platform", r->platform ? r->platform : "none") &&
         cJSON_AddBoolToObject(o, "paired", r->paired) && cJSON_AddBoolToObject(o, "mqtt", r->mqtt) &&
         add_health(o, r) && cJSON_AddNumberToObject(o, "robots", robots);
    cJSON *list = ok ? cJSON_AddArrayToObject(o, "models") : NULL;
    ok = list != NULL;
    for (int i = 0; ok && i < r->n_models; i++) {
        const usage_model_t *m = &r->models[i];
        cJSON *e = cJSON_CreateObject();
        ok = e && cJSON_AddItemToArray(list, e) && add_text(e, "model", m->model) &&
             cJSON_AddNumberToObject(e, "robots", m->robots) && cJSON_AddNumberToObject(e, "cloud_robots", m->cloud_robots);
    }
    if (!ok) {
        cJSON_Delete(o);
        return NULL;
    }
    return o;
}

// The form Analytics' own documentation gives a client ID: two positive
// 31-bit numbers.
void usage_make_id(uint32_t a, uint32_t b, char out[USAGE_ID_LEN])
{
    snprintf(out, USAGE_ID_LEN, "%u.%u", (unsigned)(a % 2147483647u + 1), (unsigned)(b % 2147483647u + 1));
}

// ---- The question --------------------------------------------------------------

void usage_answer(const char *id, char out[USAGE_ANSWER_LEN])
{
    snprintf(out, USAGE_ANSWER_LEN, "%d %s", USAGE_QUESTION, id);
}

bool usage_answered(const char *noted, const char *id)
{
    char want[USAGE_ANSWER_LEN];
    usage_answer(id, want);
    return strcmp(noted, want) == 0;
}

// ---- When --------------------------------------------------------------------

// Days change at midnight in UTC+8, wherever the bridge is: that is the
// Analytics property's time zone, so every bridge counts once in each of
// its days.
#define DAY_S 86400
#define DAY_SHIFT_S (8 * 3600)
// How long to wait for the clock before reporting without it.
#define NO_CLOCK_S 3600

int64_t usage_day(int64_t now, int64_t uptime_s)
{
    return now > 0 ? (now + DAY_SHIFT_S) / DAY_S : -1 - uptime_s / DAY_S;
}

usage_kind_t usage_due(const usage_when_t *w)
{
    if (!w->share || !w->ready || w->refused || w->failures >= USAGE_MAX_FAILURES) {
        return USAGE_NONE;
    }
    if (!w->sent_version[0]) {
        return USAGE_FIRST;
    }
    if (strcmp(w->sent_version, w->version) != 0) {
        return USAGE_UPDATE;
    }
    const int64_t since = w->sent_uptime_s < 0 ? -1 : w->uptime_s - w->sent_uptime_s;
    if (w->now <= 0) {
        return w->uptime_s >= NO_CLOCK_S && (since < 0 || since >= DAY_S) ? USAGE_DAILY : USAGE_NONE;
    }
    // A report sent before the clock was set has only its uptime.
    const int64_t sent = since < 0 ? w->sent_at : w->now - since;
    return usage_day(w->now, 0) != usage_day(sent > 0 ? sent : 1, 0) ? USAGE_DAILY : USAGE_NONE;
}

usage_result_t usage_result(int status)
{
    if (status >= 200 && status < 300) {
        return USAGE_SENT;
    }
    // 429 is about the moment, not about the report.
    return status >= 400 && status < 500 && status != 429 ? USAGE_REFUSED : USAGE_FAILED;
}

void usage_host(const char *url, char *out, size_t len)
{
    const char *h = strstr(url, "://");
    h = h ? h + 3 : "";
    snprintf(out, len, "%.*s", (int)strcspn(h, "/:?"), h);
}

bool usage_covers(const char *agreed, const char *url)
{
    const char *h = strstr(url, "://");
    if (!agreed || !agreed[0] || !h) {
        return false;
    }
    const size_t len = strcspn(h + 3, "/:?");
    return strlen(agreed) == len && strncasecmp(agreed, h + 3, len) == 0;
}
