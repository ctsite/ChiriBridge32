// SPDX-License-Identifier: GPL-3.0-or-later
//
// The endpoints of the robots and their account (docs/http-api.md). Requests
// that wait for a robot, the cloud or the update server run on two tasks of
// their own: the server has one task, which must stay free for everybody else.

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chb_crypto.h"
#include "chb_mqtt.h"
#include "chb_net.h"
#include "chb_ota.h"
#include "chb_settings.h"
#include "chb_web_priv.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "http";

#define WORKERS 2
#define WORKER_STACK 10240 // sign-in: TLS, forms and signatures
#define WAITING_MAX 6
#define FOUND_MAX 24
#define CAMERA_MS 60000    // without a word from the page, the camera goes off
#define RELAY_MS 8000      // for the robot to learn its relay's address

// ---- Requests that wait ------------------------------------------------------------

typedef struct {
    web_ctx_t ctx;
    char path[160];
    web_handler_t fn; // NULL: switch the camera off
} job_t;

static QueueHandle_t s_jobs;
static void camera_expire(void);

// What a handler left of a request's body would be taken for the next request
// on the connection. The server sees to that only for its own task.
static void leave_nothing(httpd_req_t *req)
{
    char rest[128];
    size_t n = 0;
    int r;
    while ((r = httpd_req_recv(req, rest, sizeof(rest))) > 0 && n < 4096) {
        n += r;
    }
    if (r != 0) {
        httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req));
    }
}

static void worker(void *arg)
{
    (void)arg;
    job_t *j;
    for (;;) {
        if (xQueueReceive(s_jobs, &j, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (j->fn) {
            j->ctx.path = j->path;
            j->fn(&j->ctx);
            leave_nothing(j->ctx.req);
            httpd_req_async_handler_complete(j->ctx.req);
        } else {
            camera_expire();
        }
        free(j);
    }
}

esp_err_t web_later(web_ctx_t *ctx, web_handler_t fn)
{
    job_t *j = calloc(1, sizeof(*j));
    if (!j) {
        return web_error(ctx->req, 503, "no_memory");
    }
    j->ctx = *ctx;
    j->fn = fn;
    strlcpy(j->path, ctx->path, sizeof(j->path));
    if (uxQueueSpacesAvailable(s_jobs) == 0) {
        free(j);
        return web_error(ctx->req, 503, "busy");
    }
    if (httpd_req_async_handler_begin(ctx->req, &j->ctx.req) != ESP_OK) {
        free(j);
        return web_error(ctx->req, 503, "no_memory");
    }
    // Only the server's task adds requests, so there is still room, unless
    // the camera's timer took it.
    if (xQueueSend(s_jobs, &j, 0) != pdTRUE) {
        web_error(j->ctx.req, 503, "busy");
        httpd_req_async_handler_complete(j->ctx.req);
        free(j);
    }
    return ESP_OK;
}

// ---- JSON -------------------------------------------------------------------------------

static void code_or_null(cJSON *o, const char *name, int v)
{
    if (v >= 0) {
        cJSON_AddNumberToObject(o, name, v);
    } else {
        cJSON_AddNullToObject(o, name);
    }
}

static void add_tank(cJSON *o, const char *name, rr_tank_t t)
{
    if (t != RR_TANK_UNKNOWN) {
        cJSON_AddBoolToObject(o, name, t == RR_TANK_OK);
    }
}

cJSON *json_vac(const chb_vac_t *v)
{
    const rr_status_t *st = &v->st;
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000000);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "id", v->id);
    cJSON_AddStringToObject(o, "name", v->name);
    cJSON_AddStringToObject(o, "model", v->model);
    const char *product = rr_model_name(v->model);
    if (product) {
        cJSON_AddStringToObject(o, "product", product);
    } else {
        cJSON_AddNullToObject(o, "product");
    }
    cJSON_AddBoolToObject(o, "shared", v->shared);
    cJSON_AddBoolToObject(o, "local", v->local);
    code_or_null(o, "seen_s", v->seen ? (int)(now - v->seen_s) : -1);
    cJSON_AddStringToObject(o, "phase", rr_phase_name(st->phase));
    if (!v->seen) {
        return o; // nothing is known yet
    }
    cJSON_AddNumberToObject(o, "state", st->state);
    code_or_null(o, "battery", st->battery);
    cJSON_AddNumberToObject(o, "error", st->error);
    cJSON_AddNumberToObject(o, "dock_error", st->dock_error);
    cJSON_AddStringToObject(o, "mode", rr_mode_name(rr_mode_of(&v->can, st->fan, st->water, st->route)));
    code_or_null(o, "fan", st->fan);
    code_or_null(o, "water", st->water);
    code_or_null(o, "route", st->route);
    cJSON_AddNumberToObject(o, "cleaning", st->cleaning);
    code_or_null(o, "progress", st->progress);
    cJSON_AddNumberToObject(o, "area_cm2", st->area_cm2);
    cJSON_AddNumberToObject(o, "time_s", st->time_s);
    code_or_null(o, "room", v->room ? v->room : -1);
    code_or_null(o, "map", st->map);
    code_or_null(o, "dock", st->dock);
    cJSON_AddBoolToObject(o, "mop_on", st->mop_on);
    cJSON_AddBoolToObject(o, "locked", st->locked);
    cJSON *t = cJSON_AddObjectToObject(o, "tanks");
    add_tank(t, "clean", st->clean_water);
    add_tank(t, "dirty", st->dirty_water);
    add_tank(t, "bag", st->dust_bag);
    add_tank(t, "fluid", st->fluid);
    cJSON *p = cJSON_AddObjectToObject(o, "parts");
    for (int i = 0; i < RR_PARTS; i++) {
        if (v->parts[i] >= 0) {
            cJSON_AddNumberToObject(p, rr_part_info((rr_part_t)i)->name, v->parts[i]);
        }
    }
    code_or_null(o, "done_s", v->done_s ? (int)(now - v->done_s) : -1);
    return o;
}

static void add_codes(cJSON *o, const char *name, const uint16_t *codes, int n)
{
    cJSON *a = cJSON_AddArrayToObject(o, name);
    for (int i = 0; i < n; i++) {
        cJSON_AddItemToArray(a, cJSON_CreateNumber(codes[i]));
    }
}

static bool camera_pin(const char *id, char md5[33])
{
    return chb_settings_get_str("t_cam", id, md5, 33) && strlen(md5) == 32;
}

static cJSON *rooms_json(const char *id)
{
    chb_rooms_t *r = malloc(sizeof(*r));
    cJSON *a = cJSON_CreateArray();
    if (r) {
        chb_core_rooms(id, r);
        for (int i = 0; i < r->n; i++) {
            cJSON *e = cJSON_CreateObject();
            cJSON_AddNumberToObject(e, "id", r->room[i].id);
            cJSON_AddStringToObject(e, "name", r->room[i].name);
            cJSON_AddItemToArray(a, e);
        }
        free(r);
    }
    return a;
}

static cJSON *json_vac_detail(const chb_vac_t *v)
{
    cJSON *o = json_vac(v);
    cJSON_AddStringToObject(o, "serial", v->serial);
    cJSON_AddStringToObject(o, "firmware", v->firmware);
    cJSON_AddStringToObject(o, "ip", v->ip);
    cJSON *caps = cJSON_AddArrayToObject(o, "caps");
    for (int i = 0; i < RR_CAP_COUNT; i++) {
        if (v->can.caps & 1u << i) {
            cJSON_AddItemToArray(caps, cJSON_CreateString(rr_cap_name((rr_cap_ix_t)i)));
        }
    }
    cJSON *modes = cJSON_AddArrayToObject(o, "modes");
    for (int m = 0; m < RR_MODES; m++) {
        if (rr_mode_has(&v->can, (rr_mode_t)m)) {
            cJSON_AddItemToArray(modes, cJSON_CreateString(rr_mode_name((rr_mode_t)m)));
        }
    }
    add_codes(o, "fans", v->can.fan, v->can.n_fan);
    add_codes(o, "waters", v->can.water, v->can.n_water);
    add_codes(o, "routes", v->can.route, v->can.n_route);
    cJSON_AddItemToObject(o, "rooms", rooms_json(v->id));
    const uint32_t possible = chb_show_possible(v->can.caps);
    cJSON *show = cJSON_AddObjectToObject(o, "show");
    for (int i = 0; i < CHB_SHOW_COUNT; i++) {
        if (possible & 1u << i) {
            cJSON_AddBoolToObject(show, chb_show_name((chb_show_ix_t)i), v->show & 1u << i);
        }
    }
    char device[40], topic[80], pin[33];
    chb_mqtt_topic(device, sizeof(device));
    snprintf(topic, sizeof(topic), "%s/%s", device, v->slug);
    cJSON_AddStringToObject(o, "mqtt_topic", topic);
    if (v->can.caps & RR_CAP_CAMERA) {
        cJSON_AddBoolToObject(o, "camera_pin", camera_pin(v->id, pin));
    }
    return o;
}

cJSON *json_account(bool with_email)
{
    static const char *const STATES[] = {"none", "ok", "expired"};
    chb_account_t a;
    chb_core_account(&a);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "state", STATES[a.state]);
    // The address only goes to a page that is signed in.
    if (with_email && a.email[0]) {
        cJSON_AddStringToObject(o, "email", a.email);
    } else {
        cJSON_AddNullToObject(o, "email");
    }
    cJSON_AddStringToObject(o, "region", a.region);
    cJSON_AddBoolToObject(o, "cloud", a.cloud);
    return o;
}

// ---- The account -----------------------------------------------------------------------------

static esp_err_t sign_result(web_ctx_t *ctx, chb_sign_t r, const char *detail)
{
    static const struct {
        int status;
        const char *code;
    } SAYS[] = {
        [CHB_SIGN_OK] = {200, NULL},
        [CHB_SIGN_CODE_SENT] = {202, NULL},
        [CHB_SIGN_REJECTED] = {403, "account_rejected"},
        [CHB_SIGN_CODE_WRONG] = {410, "code_wrong"},
        [CHB_SIGN_TOO_MANY] = {429, "too_many_codes"},
        [CHB_SIGN_TERMS] = {409, "account_terms"},
        [CHB_SIGN_UNREACHABLE] = {504, "unreachable"},
        [CHB_SIGN_FAILED] = {502, "account_failed"},
        [CHB_SIGN_NO_MEMORY] = {503, "no_memory"},
    };
    cJSON *o = cJSON_CreateObject();
    if (SAYS[r].code) {
        cJSON_AddStringToObject(o, "error", SAYS[r].code);
        if (detail[0]) {
            cJSON_AddStringToObject(o, "detail", detail);
        }
    } else {
        cJSON_AddStringToObject(o, "step", chb_sign_name(r));
    }
    return web_json(ctx->req, SAYS[r].status, o);
}

static bool region_ok(const char *r)
{
    return !r[0] || !strcmp(r, "us") || !strcmp(r, "eu") || !strcmp(r, "cn") || !strcmp(r, "ru");
}

// {"email", "region"?}
static esp_err_t post_code(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    const char *email = chb_json_str(b, "email", ""), *region = chb_json_str(b, "region", "");
    char detail[96] = "";
    esp_err_t res;
    if (!strchr(email, '@') || !region_ok(region)) {
        res = web_error(ctx->req, 400, "bad_request");
    } else {
        res = sign_result(ctx, chb_core_send_code(email, region, detail, sizeof(detail)), detail);
    }
    cJSON_Delete(b);
    return res;
}

// {"email", "code"} or {"email", "password", "region"?}
static esp_err_t post_account(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    const char *email = chb_json_str(b, "email", ""), *region = chb_json_str(b, "region", "");
    const char *code = chb_json_str(b, "code", ""), *password = chb_json_str(b, "password", "");
    char detail[96] = "";
    esp_err_t res;
    if (!strchr(email, '@') || (!code[0] && !password[0]) || !region_ok(region)) {
        res = web_error(ctx->req, 400, "bad_request");
    } else {
        const chb_sign_t r = code[0] ? chb_core_sign_in_code(email, code, detail, sizeof(detail))
                                     : chb_core_sign_in_password(email, password, region, detail, sizeof(detail));
        res = sign_result(ctx, r, detail);
    }
    cJSON_Delete(b);
    return res;
}

// {"forget": true} removes the robots too.
static esp_err_t delete_account(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    const bool forget = chb_json_bool(b, "forget", false);
    cJSON_Delete(b);
    chb_core_sign_out(forget);
    if (forget) {
        chb_settings_erase("t_cam");
    }
    return web_json(ctx->req, 200, NULL);
}

// ---- The robots of the account -------------------------------------------------------------------

// ?refresh=1 asks the cloud again.
static esp_err_t get_found(web_ctx_t *ctx)
{
    static const char *const FITS[] = {"ok", "other_protocol", "not_a_vacuum"};
    char query[24] = "";
    httpd_req_get_url_query_str(ctx->req, query, sizeof(query));
    chb_account_t a;
    chb_core_account(&a);
    if (a.state != CHB_ACC_OK) {
        return web_error(ctx->req, 409, a.state == CHB_ACC_NONE ? "no_account" : "account_expired");
    }
    chb_found_t *f = calloc(FOUND_MAX, sizeof(*f));
    if (!f) {
        return web_error(ctx->req, 503, "no_memory");
    }
    const int n = chb_core_found(f, FOUND_MAX, strstr(query, "refresh=1") != NULL);
    if (n < 0) {
        free(f);
        return web_error(ctx->req, 504, "unreachable");
    }
    cJSON *o = cJSON_CreateObject(), *list = cJSON_AddArrayToObject(o, "found");
    for (int i = 0; i < n; i++) {
        cJSON *e = cJSON_CreateObject();
        cJSON_AddStringToObject(e, "id", f[i].id);
        cJSON_AddStringToObject(e, "name", f[i].name);
        cJSON_AddStringToObject(e, "model", f[i].model);
        const char *product = rr_model_name(f[i].model);
        cJSON_AddStringToObject(e, "product", product ? product : "");
        cJSON_AddBoolToObject(e, "shared", f[i].shared);
        cJSON_AddBoolToObject(e, "online", f[i].online);
        cJSON_AddBoolToObject(e, "added", f[i].added);
        cJSON_AddStringToObject(e, "fit", FITS[f[i].fit]);
        cJSON_AddItemToArray(list, e);
    }
    cJSON_AddNumberToObject(o, "max", CHB_VACS_MAX);
    free(f);
    return web_json(ctx->req, 200, o);
}

// {"ids": [...]}: adds these; those already there stay.
static esp_err_t put_vacs(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    const cJSON *ids = cJSON_GetObjectItemCaseSensitive(b, "ids"), *it;
    if (!cJSON_IsArray(ids)) {
        cJSON_Delete(b);
        return web_error(ctx->req, 400, "bad_request");
    }
    int added = 0;
    const char *why = NULL;
    cJSON_ArrayForEach(it, ids) {
        const esp_err_t e = cJSON_IsString(it) ? chb_core_add(it->valuestring) : ESP_ERR_INVALID_ARG;
        added += e == ESP_OK;
        if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) { // the latter: it is there already
            why = e == ESP_ERR_NO_MEM ? "vac_limit" : e == ESP_ERR_NOT_SUPPORTED ? "unsupported" : "not_found";
        }
    }
    cJSON_Delete(b);
    if (why && !added) {
        return web_error(ctx->req, 409, why);
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "added", added);
    if (why) {
        cJSON_AddStringToObject(o, "error", why);
    }
    return web_json(ctx->req, 200, o);
}

// ---- One robot ------------------------------------------------------------------------------------

static void url_decode(const char *in, size_t n, char *out, size_t len)
{
    size_t o = 0;
    for (size_t i = 0; i < n && o + 1 < len; i++) {
        if (in[i] == '%' && i + 2 < n && isxdigit((unsigned char)in[i + 1]) && isxdigit((unsigned char)in[i + 2])) {
            const char hex[3] = {in[i + 1], in[i + 2], 0};
            out[o++] = (char)strtol(hex, NULL, 16);
            i += 2;
        } else {
            out[o++] = in[i];
        }
    }
    out[o] = '\0';
}

// vacs/<id>[/<action>]: the ID, and what follows it ("" for nothing).
static const char *split(const web_ctx_t *ctx, char id[CHB_ID_LEN])
{
    const char *rest = ctx->path + 5, *slash = strchr(rest, '/');
    url_decode(rest, slash ? (size_t)(slash - rest) : strlen(rest), id, CHB_ID_LEN);
    return slash ? slash + 1 : "";
}

static esp_err_t patch_vac(web_ctx_t *ctx, const chb_vac_t *v)
{
    cJSON *b = web_read_json(ctx->req);
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(b, "name"),
                *show = cJSON_GetObjectItemCaseSensitive(b, "show"), *it;
    uint32_t set = v->show;
    const uint32_t possible = chb_show_possible(v->can.caps);
    bool good = b && (cJSON_IsString(name) || cJSON_IsObject(show)) && (!name || cJSON_IsString(name)) &&
                (!show || cJSON_IsObject(show));
    cJSON_ArrayForEach(it, show) {
        uint32_t bit = 0;
        for (int i = 0; i < CHB_SHOW_COUNT; i++) {
            bit |= it->string && !strcmp(it->string, chb_show_name((chb_show_ix_t)i)) ? 1u << i : 0;
        }
        good = good && bit && cJSON_IsBool(it) && (bit & possible);
        set = cJSON_IsTrue(it) ? set | bit : set & ~bit;
    }
    esp_err_t e = ESP_OK;
    if (good && name) {
        e = chb_core_rename(v->id, name->valuestring);
    }
    if (good && e == ESP_OK && show) {
        e = chb_core_set_show(v->id, set);
    }
    cJSON_Delete(b);
    return !good ? web_error(ctx->req, 400, "bad_request")
           : e   ? web_error(ctx->req, 500, "storage")
                 : web_json(ctx->req, 200, NULL);
}

static int code_of(const cJSON *b, const char *name)
{
    return (int)chb_json_num(b, name, -1);
}

// {"do": "start"}, {"rooms": [16, 17], "repeat": 2}, {"mode": "mop"}, or
// any of {"fan", "water", "route"}. 202: it is on its way.
static esp_err_t post_command(web_ctx_t *ctx, const chb_vac_t *v)
{
    cJSON *b = web_read_json(ctx->req);
    const char *what = chb_json_str(b, "do", NULL), *mode = chb_json_str(b, "mode", NULL);
    const cJSON *rooms = cJSON_GetObjectItemCaseSensitive(b, "rooms"), *it;
    bool good = true, sent = false;
    if (what) {
        const chb_do_t d = chb_do_from_name(what);
        good = d != CHB_DOS;
        sent = good && chb_core_do(v->id, d);
    } else if (rooms) {
        uint16_t ids[CHB_ROOMS_MAX];
        int n = 0;
        good = cJSON_IsArray(rooms) && rooms->child;
        cJSON_ArrayForEach(it, rooms) {
            good = good && cJSON_IsNumber(it) && it->valueint > 0 && it->valueint < 256 && n < CHB_ROOMS_MAX;
            if (good) {
                ids[n++] = (uint16_t)it->valueint;
            }
        }
        sent = good && chb_core_clean_rooms(v->id, ids, n, (int)chb_json_num(b, "repeat", 0));
    } else if (mode) {
        const rr_mode_t m = rr_mode_from_name(mode);
        good = m < RR_MODES;
        sent = good && chb_core_set_mode(v->id, m);
    } else {
        const int fan = code_of(b, "fan"), water = code_of(b, "water"), route = code_of(b, "route");
        good = fan >= 0 || water >= 0 || route >= 0;
        sent = good && chb_core_set_codes(v->id, fan, water, route);
    }
    cJSON_Delete(b);
    if (!good) {
        return web_error(ctx->req, 400, "bad_request");
    }
    return sent ? web_json(ctx->req, 202, NULL)
                : web_error(ctx->req, 409, v->st.phase == RR_OFFLINE ? "offline" : "unsupported");
}

static esp_err_t send_map(httpd_req_t *req, chb_map_t *m)
{
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    const esp_err_t e = httpd_resp_send(req, (const char *)m->gz, (ssize_t)m->len);
    free(m->gz);
    return e;
}

// ?after=<seq>. The robot's own map file; 204 when there is no newer one.
static esp_err_t get_map(web_ctx_t *ctx)
{
    static const char *const STATES[] = {"none", "reading", "ok", "busy", "offline"};
    char id[CHB_ID_LEN], query[32] = "", after[12] = "0", seq[12], age[12];
    split(ctx, id);
    if (httpd_req_get_url_query_str(ctx->req, query, sizeof(query)) == ESP_OK) {
        httpd_query_key_value(query, "after", after, sizeof(after));
    }
    chb_map_t m;
    chb_map_state_t st;
    const bool newer = chb_core_map(id, strtoul(after, NULL, 10), &m, &st);
    snprintf(seq, sizeof(seq), "%lu", (unsigned long)m.seq);
    snprintf(age, sizeof(age), "%lu", (unsigned long)m.age_s);
    httpd_resp_set_hdr(ctx->req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(ctx->req, "X-Map-Seq", seq);
    httpd_resp_set_hdr(ctx->req, "X-Map-Age", age);
    httpd_resp_set_hdr(ctx->req, "X-Map-State", STATES[st]);
    if (newer) {
        return send_map(ctx->req, &m);
    }
    httpd_resp_set_status(ctx->req, web_status_line(204));
    return httpd_resp_send(ctx->req, NULL, 0);
}

static int rpc_status(chb_rpc_t r)
{
    switch (r) {
    case CHB_RPC_BLOCKED:
        return 403;
    case CHB_RPC_NO_ROBOT:
        return 404;
    case CHB_RPC_TIMEOUT:
        return 504;
    case CHB_RPC_NO_MEMORY:
        return 503;
    default:
        return 409;
    }
}

static esp_err_t rpc_result(web_ctx_t *ctx, chb_rpc_t r, cJSON *said)
{
    cJSON *o = cJSON_CreateObject();
    if (r != CHB_RPC_OK) {
        cJSON_AddStringToObject(o, "error", chb_rpc_name(r));
    }
    cJSON_AddItemToObject(o, r == CHB_RPC_OK ? "result" : "detail", said ? said : cJSON_CreateNull());
    return web_json(ctx->req, r == CHB_RPC_OK ? 200 : rpc_status(r), o);
}

// vacs/<id>/records/<begin>/map
static esp_err_t get_record_map(web_ctx_t *ctx)
{
    char id[CHB_ID_LEN];
    const char *rest = split(ctx, id);
    char *end;
    const uint32_t begin = strtoul(rest + 8, &end, 10);
    if (!begin || strcmp(end, "/map") != 0) {
        return web_error(ctx->req, 404, "not_found");
    }
    chb_map_t m;
    const chb_rpc_t r = chb_core_record_map(id, begin, &m);
    if (r != CHB_RPC_OK || !m.gz) {
        free(m.gz);
        return rpc_result(ctx, r == CHB_RPC_OK ? CHB_RPC_REFUSED : r, NULL);
    }
    httpd_resp_set_hdr(ctx->req, "Cache-Control", "no-store");
    return send_map(ctx->req, &m);
}

// {"method", "params"?}
static esp_err_t post_rpc(web_ctx_t *ctx)
{
    char id[CHB_ID_LEN];
    split(ctx, id);
    cJSON *b = web_read_json(ctx->req);
    const char *method = chb_json_str(b, "method", "");
    const cJSON *params = cJSON_GetObjectItemCaseSensitive(b, "params");
    if (!method[0] || (params && !cJSON_IsArray(params) && !cJSON_IsObject(params))) {
        cJSON_Delete(b);
        return web_error(ctx->req, 400, "bad_request");
    }
    char *text = params ? cJSON_PrintUnformatted(params) : NULL;
    cJSON *said = NULL;
    const chb_rpc_t r = params && !text ? CHB_RPC_NO_MEMORY : chb_core_rpc(id, method, text, &said);
    cJSON_free(text);
    if (r != CHB_RPC_OK && (strstr(method, "_sdp") || strstr(method, "_ice"))) {
        ESP_LOGW(TAG, "Live video: %s: %s", method, chb_rpc_name(r));
    }
    cJSON_Delete(b);
    return rpc_result(ctx, r, said);
}

// ---- Schedules ----------------------------------------------------------------------------------------

static esp_err_t sched_result(web_ctx_t *ctx, chb_sched_res_t a)
{
    switch (a.r) {
    case CHB_SCHED_OK:
        cJSON_Delete(a.said);
        return web_json(ctx->req, 200, NULL);
    case CHB_SCHED_ROBOT:
        return rpc_result(ctx, a.rpc, a.said);
    case CHB_SCHED_ACCOUNT:
        return web_error(ctx->req, 409, "account_expired");
    case CHB_SCHED_GONE:
        return web_error(ctx->req, 404, "not_found");
    case CHB_SCHED_FIXED:
        return web_error(ctx->req, 409, "fixed");
    case CHB_SCHED_FULL:
        return web_error(ctx->req, 409, "limit");
    case CHB_SCHED_NO_MEMORY:
        return web_error(ctx->req, 503, "no_memory");
    default:
        return web_error(ctx->req, 504, "unreachable");
    }
}

static cJSON *json_sched(const chb_vac_t *v, const rr_sched_t *s)
{
    cJSON *o = cJSON_CreateObject(), *days = cJSON_CreateArray(), *rooms = cJSON_CreateArray();
    cJSON_AddStringToObject(o, "id", s->id);
    cJSON_AddBoolToObject(o, "on", s->on);
    cJSON_AddNumberToObject(o, "h", s->h);
    cJSON_AddNumberToObject(o, "m", s->m);
    for (int d = 0; d < 7 && !s->once; d++) {
        if (s->days & 1u << d) {
            cJSON_AddItemToArray(days, cJSON_CreateNumber(d));
        }
    }
    cJSON_AddItemToObject(o, "days", days);
    if (s->once) {
        cJSON *at = cJSON_AddObjectToObject(o, "once");
        cJSON_AddNumberToObject(at, "month", s->month);
        cJSON_AddNumberToObject(at, "day", s->day);
    } else {
        cJSON_AddNullToObject(o, "once");
    }
    for (int i = 0; i < s->n_rooms; i++) {
        cJSON_AddItemToArray(rooms, cJSON_CreateNumber(s->rooms[i]));
    }
    cJSON_AddItemToObject(o, "rooms", rooms);
    const bool said = s->fan >= 0 || s->water >= 0 || s->route >= 0;
    cJSON_AddStringToObject(o, "mode", said ? rr_mode_name(rr_mode_of(&v->can, s->fan, s->water, s->route)) : "");
    code_or_null(o, "fan", s->fan);
    code_or_null(o, "water", s->water);
    code_or_null(o, "route", s->route);
    code_or_null(o, "repeat", s->repeat);
    cJSON_AddBoolToObject(o, "fixed", s->other);
    return o;
}

static bool whole_in(const cJSON *b, const char *name, int min, int max, int *out)
{
    const cJSON *n = cJSON_GetObjectItemCaseSensitive(b, name);
    *out = cJSON_IsNumber(n) ? n->valueint : min - 1;
    return cJSON_IsNumber(n) && n->valueint >= min && n->valueint <= max;
}

// What the page sent into a schedule; what it doesn't say of the mode's
// strengths is taken from how the robot is set now.
static bool read_sched(const cJSON *b, const chb_vac_t *v, rr_sched_t *s)
{
    int h, m;
    const cJSON *days = cJSON_GetObjectItemCaseSensitive(b, "days"), *rooms = cJSON_GetObjectItemCaseSensitive(b, "rooms"), *e;
    memset(s, 0, sizeof(*s));
    s->on = !cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(b, "on"));
    s->fan = v->st.fan;
    s->water = v->st.water;
    s->route = v->st.route;
    const char *mode = chb_json_str(b, "mode", "");
    if (!whole_in(b, "h", 0, 23, &h) || !whole_in(b, "m", 0, 59, &m) || !cJSON_IsArray(days)) {
        return false;
    }
    s->h = (uint8_t)h;
    s->m = (uint8_t)m;
    cJSON_ArrayForEach(e, days) {
        if (!cJSON_IsNumber(e) || e->valueint < 0 || e->valueint > 6) {
            return false;
        }
        s->days |= (uint8_t)(1u << e->valueint);
    }
    cJSON_ArrayForEach(e, rooms) {
        if (!cJSON_IsNumber(e) || e->valueint < 1 || e->valueint > 255 || s->n_rooms == RR_SCHED_ROOMS_MAX) {
            return false;
        }
        s->rooms[s->n_rooms++] = (uint16_t)e->valueint;
    }
    if (mode[0]) {
        const rr_mode_t want = rr_mode_from_name(mode);
        if (want == RR_MODE_UNKNOWN || !rr_mode_has(&v->can, want)) {
            return false;
        }
        rr_mode_codes(&v->can, want, &s->fan, &s->water, &s->route);
    }
    const int fan = code_of(b, "fan"), water = code_of(b, "water"), route = code_of(b, "route");
    s->fan = fan >= 0 ? fan : s->fan;
    s->water = water >= 0 ? water : s->water;
    s->route = route >= 0 ? route : s->route;
    if (!whole_in(b, "repeat", 1, 3, &s->repeat)) {
        s->repeat = -1;
    }
    return s->days != 0;
}

// vacs/<id>/schedules[/<schedule>]
static esp_err_t schedules(web_ctx_t *ctx)
{
    char id[CHB_ID_LEN];
    const char *rest = split(ctx, id), *sched = rest[9] ? rest + 10 : "";
    const int m = ctx->req->method;
    if (m == HTTP_DELETE) {
        return sched_result(ctx, chb_core_sched_remove(id, sched));
    }
    chb_vac_t *v = malloc(sizeof(*v));
    rr_scheds_t *l = malloc(sizeof(*l));
    esp_err_t res;
    if (!v || !l) {
        res = web_error(ctx->req, 503, "no_memory");
    } else if (!chb_core_vac(id, v)) {
        res = web_error(ctx->req, 404, "not_found");
    } else if (m == HTTP_GET) {
        const chb_sched_res_t a = chb_core_scheds(id, l);
        if (a.r != CHB_SCHED_OK) {
            res = sched_result(ctx, a);
        } else {
            cJSON *o = cJSON_CreateObject(), *list = cJSON_AddArrayToObject(o, "schedules");
            for (int i = 0; i < l->n; i++) {
                cJSON_AddItemToArray(list, json_sched(v, &l->s[i]));
            }
            res = web_json(ctx->req, 200, o);
        }
        rr_scheds_free(l);
    } else {
        cJSON *b = web_read_json(ctx->req);
        const cJSON *on = cJSON_GetObjectItemCaseSensitive(b, "on");
        rr_sched_t *s = l->s;
        if (sched[0] && cJSON_IsBool(on) && cJSON_GetArraySize(b) == 1) {
            res = sched_result(ctx, chb_core_sched_turn(id, sched, cJSON_IsTrue(on)));
        } else if (!read_sched(b, v, s) || strlen(sched) >= sizeof(s->id)) {
            res = web_error(ctx->req, 400, "bad_request");
        } else {
            strcpy(s->id, sched);
            res = sched_result(ctx, chb_core_sched_set(id, s));
        }
        cJSON_Delete(b);
    }
    free(v);
    free(l);
    return res;
}

// ---- Live video --------------------------------------------------------------------------------------
//
// The browser and the robot talk to each other over WebRTC; the bridge
// unlocks the camera and passes the few messages that connect the two on
// with /rpc. A page that vanishes leaves the camera on, so it has to be
// told every minute that someone still watches.

static struct {
    char id[CHB_ID_LEN];
    int64_t until;
} s_camera;
static portMUX_TYPE s_camera_mux = portMUX_INITIALIZER_UNLOCKED;

static void camera_client(char out[13])
{
    uint8_t mac[6];
    esp_efuse_mac_get_default(mac);
    chb_hex(out, mac, sizeof(mac));
}

static void camera_until(const char *id, int64_t until)
{
    taskENTER_CRITICAL(&s_camera_mux);
    if (until) {
        strlcpy(s_camera.id, id, sizeof(s_camera.id));
        s_camera.until = until;
    } else if (!strcmp(s_camera.id, id)) {
        s_camera.id[0] = '\0';
    }
    taskEXIT_CRITICAL(&s_camera_mux);
}

static void camera_stop(const char *id)
{
    char client[13], params[40];
    camera_client(client);
    snprintf(params, sizeof(params), "{\"client_id\":\"%s\"}", client);
    cJSON *said = NULL;
    chb_core_rpc(id, "stop_camera_preview", params, &said);
    cJSON_Delete(said);
    camera_until(id, 0);
}

static void camera_expire(void)
{
    char id[CHB_ID_LEN];
    taskENTER_CRITICAL(&s_camera_mux);
    strlcpy(id, s_camera.until <= esp_timer_get_time() / 1000 ? s_camera.id : "", sizeof(id));
    taskEXIT_CRITICAL(&s_camera_mux);
    if (id[0]) {
        ESP_LOGI(TAG, "Nobody watches the live video any more; the camera goes off");
        camera_stop(id);
    }
}

static void camera_timer(void *arg)
{
    (void)arg;
    if (s_camera.id[0] && s_camera.until <= esp_timer_get_time() / 1000) {
        job_t *j = calloc(1, sizeof(*j)); // it asks the robot, and so waits
        if (j && xQueueSend(s_jobs, &j, 0) != pdTRUE) {
            free(j);
        }
    }
}

// The object an answer holds, in a list or not.
static const cJSON *object_in(const cJSON *j)
{
    return cJSON_IsArray(j) ? j->child : j;
}

// The relay the video may take, for the page. A robot fetches its address
// when the camera goes on, and says "retry" until it has it.
static cJSON *camera_relay(const char *id)
{
    const int64_t until = esp_timer_get_time() / 1000 + RELAY_MS;
    while (true) {
        cJSON *said = NULL;
        const chb_rpc_t r = chb_core_rpc(id, "get_turn_server", NULL, &said);
        const cJSON *turn = r == CHB_RPC_OK ? object_in(said) : NULL;
        const char *url = chb_json_str(turn, "url", "");
        cJSON *o = !strncmp(url, "turn", 4) ? cJSON_Duplicate(turn, true) : NULL;
        const bool again = !strcmp(url, "retry") && esp_timer_get_time() / 1000 < until;
        if (!o && !again) {
            ESP_LOGW(TAG, "Live video without a relay: %s %.40s", chb_rpc_name(r), url);
        }
        cJSON_Delete(said);
        if (o || !again) {
            return o;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

// What the page says about the video, for the log.
static void camera_note(web_ctx_t *ctx, const char *key, const char *text)
{
    cJSON *b = web_read_json(ctx->req);
    const char *said = chb_json_str(b, key, "");
    if (said[0]) {
        ESP_LOGI(TAG, "%s: %.100s", text, said);
    }
    cJSON_Delete(b);
}

// {"pin"?, "remember"?, "quality"?: "HD"|"SD"}. Without a PIN the one
// remembered is used. Answers {"client_id", "turn": {url, user, pwd}}.
static esp_err_t camera_start(web_ctx_t *ctx)
{
    char id[CHB_ID_LEN], client[13], md5[33] = "", params[120];
    split(ctx, id);
    camera_client(client);
    cJSON *b = web_read_json(ctx->req);
    const char *pin = chb_json_str(b, "pin", "");
    const bool remember = chb_json_bool(b, "remember", false), given = pin[0];
    const char *quality = strcmp(chb_json_str(b, "quality", "HD"), "SD") ? "HD" : "SD";
    if (given) {
        uint8_t d[CHB_MD5_LEN];
        chb_md5(pin, strlen(pin), d);
        chb_hex(md5, d, sizeof(d));
    }
    cJSON_Delete(b);
    if (!given && !camera_pin(id, md5)) {
        return web_error(ctx->req, 403, "pin_needed");
    }
    // Asked once: the robot locks the camera after a few wrong ones.
    snprintf(params, sizeof(params), "{\"password\":\"%s\"}", md5);
    cJSON *said = NULL;
    chb_rpc_t r = chb_core_rpc(id, "check_homesec_password", params, &said);
    const cJSON *one = object_in(said);
    const bool right = r == CHB_RPC_OK && !cJSON_IsFalse(one) &&
                       (cJSON_IsTrue(one) || (cJSON_IsString(one) && !strcasecmp(one->valuestring, "ok")));
    if (!right) {
        if (r == CHB_RPC_OK || r == CHB_RPC_REFUSED) {
            cJSON_Delete(said);
            if (!given) {
                chb_settings_set_str("t_cam", id, NULL); // changed in the app since
            }
            return web_error(ctx->req, 403, "pin_wrong");
        }
        return rpc_result(ctx, r, said);
    }
    cJSON_Delete(said);
    if (given && remember) {
        chb_settings_set_str("t_cam", id, md5);
    }
    said = NULL;
    r = chb_core_rpc(id, "get_homesec_connect_status", NULL, &said);
    char other[40];
    strlcpy(other, chb_json_str(object_in(said), "client_id", "none"), sizeof(other));
    cJSON_Delete(said);
    if (r == CHB_RPC_OK && !strcmp(other, client)) {
        camera_stop(id); // this bridge's own, left over
        vTaskDelay(pdMS_TO_TICKS(1000));
    } else if (r == CHB_RPC_OK && other[0] && strcmp(other, "none")) {
        return web_error(ctx->req, 409, "camera_in_use");
    }
    snprintf(params, sizeof(params), "{\"client_id\":\"%s\",\"quality\":\"%s\",\"password\":\"%s\"}", client, quality,
             md5);
    said = NULL;
    r = chb_core_rpc(id, "start_camera_preview", params, &said);
    if (r != CHB_RPC_OK) {
        return rpc_result(ctx, r, said);
    }
    cJSON_Delete(said);
    camera_until(id, esp_timer_get_time() / 1000 + CAMERA_MS);
    cJSON *turn = camera_relay(id), *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "client_id", client);
    cJSON_AddItemToObject(o, "turn", turn ? turn : cJSON_CreateNull());
    ESP_LOGI(TAG, "Live video started");
    return web_json(ctx->req, 200, o);
}

static esp_err_t camera_end(web_ctx_t *ctx)
{
    char id[CHB_ID_LEN];
    split(ctx, id);
    camera_note(ctx, "why", "Live video failed");
    camera_stop(id);
    return web_json(ctx->req, 200, NULL);
}

// ---- Routes ----------------------------------------------------------------------------------------------

esp_err_t vacs_path(web_ctx_t *ctx)
{
    char id[CHB_ID_LEN];
    const char *what = split(ctx, id);
    const int m = ctx->req->method;
    chb_vac_t *v = malloc(sizeof(*v));
    if (!v) {
        return web_error(ctx->req, 503, "no_memory");
    }
    esp_err_t res;
    if (!chb_core_vac(id, v)) {
        res = web_error(ctx->req, 404, "not_found");
    } else if (!what[0] && m == HTTP_GET) {
        res = web_json(ctx->req, 200, json_vac_detail(v));
    } else if (!what[0] && m == HTTP_PATCH) {
        res = patch_vac(ctx, v);
    } else if (!what[0] && m == HTTP_DELETE) {
        chb_settings_set_str("t_cam", id, NULL);
        res = chb_core_remove(id) == ESP_OK ? web_json(ctx->req, 200, NULL) : web_error(ctx->req, 404, "not_found");
    } else if (!strcmp(what, "command") && m == HTTP_POST) {
        res = post_command(ctx, v);
    } else if (!strcmp(what, "map") && m == HTTP_GET) {
        res = web_later(ctx, get_map);
    } else if (!strncmp(what, "records/", 8) && m == HTTP_GET) {
        res = web_later(ctx, get_record_map);
    } else if (!strcmp(what, "rpc") && m == HTTP_POST) {
        res = web_later(ctx, post_rpc);
    } else if ((!strcmp(what, "schedules") && (m == HTTP_GET || m == HTTP_POST)) ||
               (!strncmp(what, "schedules/", 10) && what[10] && (m == HTTP_PUT || m == HTTP_DELETE))) {
        res = web_later(ctx, schedules);
    } else if (!strcmp(what, "camera/start") && m == HTTP_POST) {
        res = web_later(ctx, camera_start);
    } else if (!strcmp(what, "camera/stop") && m == HTTP_POST) {
        res = web_later(ctx, camera_end);
    } else if (!strcmp(what, "camera/alive") && m == HTTP_POST) {
        camera_until(id, esp_timer_get_time() / 1000 + CAMERA_MS);
        camera_note(ctx, "path", "Live video is connected");
        res = web_json(ctx->req, 200, NULL);
    } else if (!strcmp(what, "camera/pin") && m == HTTP_DELETE) {
        chb_settings_set_str("t_cam", id, NULL);
        res = web_json(ctx->req, 200, NULL);
    } else {
        res = web_error(ctx->req, 404, "not_found");
    }
    free(v);
    return res;
}

esp_err_t get_scenes(web_ctx_t *ctx)
{
    chb_scene_t *s = calloc(CHB_SCENES_MAX, sizeof(*s));
    char(*ids)[CHB_ID_LEN] = malloc(CHB_VACS_MAX * CHB_ID_LEN);
    cJSON *o = cJSON_CreateObject(), *list = cJSON_AddArrayToObject(o, "scenes");
    if (s && ids) {
        const int vacs = chb_core_vacs(ids), n = chb_core_scenes(s);
        for (int i = 0; i < n; i++) {
            cJSON *e = cJSON_CreateObject();
            cJSON_AddNumberToObject(e, "id", s[i].id);
            cJSON_AddStringToObject(e, "name", s[i].name);
            cJSON *of = cJSON_AddArrayToObject(e, "vacs");
            for (int k = 0; k < vacs; k++) {
                if (s[i].vacs & 1u << k) {
                    cJSON_AddItemToArray(of, cJSON_CreateString(ids[k]));
                }
            }
            cJSON_AddItemToArray(list, e);
        }
    }
    free(s);
    free(ids);
    return web_json(ctx->req, 200, o);
}

// scenes/<id>/run
esp_err_t scenes_path(web_ctx_t *ctx)
{
    char *end;
    const uint32_t id = strtoul(ctx->path + 7, &end, 10);
    if (!id || strcmp(end, "/run") != 0) {
        return web_error(ctx->req, 404, "not_found");
    }
    if (ctx->req->method != HTTP_POST) {
        return web_error(ctx->req, 405, "bad_method");
    }
    chb_account_t a;
    chb_core_account(&a);
    if (a.state != CHB_ACC_OK) {
        return web_error(ctx->req, 409, "account_expired");
    }
    return chb_core_scene_run(id) ? web_json(ctx->req, 202, NULL) : web_error(ctx->req, 404, "not_found");
}

#define LATER(name, fn)                                                                                                \
    esp_err_t name(web_ctx_t *ctx)                                                                                     \
    {                                                                                                                  \
        return web_later(ctx, fn);                                                                                     \
    }
LATER(later_code, post_code)
LATER(later_account, post_account)
LATER(later_sign_out, delete_account)
LATER(later_found, get_found)
LATER(later_add, put_vacs)

esp_err_t vacs_init(void)
{
    s_jobs = xQueueCreate(WAITING_MAX, sizeof(job_t *));
    for (int i = 0; i < WORKERS; i++) {
        if (!s_jobs || xTaskCreate(worker, "chb_waits", WORKER_STACK, NULL, 4, NULL) != pdPASS) {
            return ESP_ERR_NO_MEM;
        }
    }
    const esp_timer_create_args_t t = {.callback = camera_timer, .name = "chb_camera"};
    esp_timer_handle_t timer;
    if (esp_timer_create(&t, &timer) == ESP_OK) {
        esp_timer_start_periodic(timer, 10 * 1000 * 1000);
    }
    return ESP_OK;
}
