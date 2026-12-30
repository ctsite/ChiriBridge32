// SPDX-License-Identifier: GPL-3.0-or-later

#include "rr_cloud.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "chb_tls.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "sdkconfig.h"

static const char *TAG = "cloud";

#define TIMEOUT_MS 20000
#define SLOT_MS 30000
#define ANSWER_MAX (768 * 1024)

// ---- One request -------------------------------------------------------------

typedef struct {
    esp_http_client_method_t method;
    const char *url;
    const char *what;             // names it in the log: addresses carry the account
    const char *headers[14];      // name, value ...
    const char *form;             // a body, or NULL
    bool json;                    // which is JSON
} req_t;

static void wipe_free(char *s)
{
    if (s) {
        memset(s, 0, strlen(s));
        free(s);
    }
}

static rr_cloud_t read_body(esp_http_client_handle_t c, char **out)
{
    size_t cap = 8192, len = 0; // from 4 KB on in PSRAM
    char *buf = malloc(cap);
    while (buf) {
        int n = esp_http_client_read(c, buf + len, (int)(cap - 1 - len));
        if (n < 0 && !esp_http_client_is_complete_data_received(c)) {
            free(buf);
            return RR_CLOUD_UNREACHABLE;
        }
        if (n <= 0) {
            buf[len] = '\0';
            *out = buf;
            return RR_CLOUD_OK;
        }
        len += (size_t)n;
        if (len == cap - 1) {
            char *more = cap < ANSWER_MAX ? realloc(buf, cap * 2) : NULL;
            if (!more) {
                break;
            }
            buf = more;
            cap *= 2;
        }
    }
    free(buf);
    return RR_CLOUD_NO_MEMORY;
}

static rr_cloud_t ask(const req_t *q, int *status, cJSON **out)
{
    *out = NULL;
    if (!CONFIG_CHB_TEST_CLOUD[0] && !rr_url_ok(q->url)) {
        ESP_LOGE(TAG, "%s: not a server of Roborock", q->what);
        return RR_CLOUD_FAILED;
    }
    if (!chb_tls_acquire(SLOT_MS)) {
        return RR_CLOUD_UNREACHABLE;
    }
    const esp_http_client_config_t cfg = {
        .url = q->url,
        .method = q->method,
        .timeout_ms = TIMEOUT_MS,
        .crt_bundle_attach = CONFIG_CHB_TEST_CLOUD[0] ? NULL : esp_crt_bundle_attach,
        .buffer_size = 2048,
        .buffer_size_tx = 2048,
        .disable_auto_redirect = true, // an answer elsewhere would take the account along
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    rr_cloud_t r = c ? RR_CLOUD_OK : RR_CLOUD_NO_MEMORY;
    char *text = NULL;
    if (c) {
        for (size_t i = 0; i + 1 < sizeof(q->headers) / sizeof(q->headers[0]) && q->headers[i]; i += 2) {
            esp_http_client_set_header(c, q->headers[i], q->headers[i + 1]);
        }
        if (q->form) {
            esp_http_client_set_header(c, "Content-Type", q->json ? "application/json" : "application/x-www-form-urlencoded");
        }
        const int len = q->form ? (int)strlen(q->form) : 0;
        esp_err_t e = esp_http_client_open(c, len);
        if (e != ESP_OK || (len && esp_http_client_write(c, q->form, len) != len) ||
            esp_http_client_fetch_headers(c) < 0) {
            r = e == ESP_ERR_NO_MEM ? RR_CLOUD_NO_MEMORY : RR_CLOUD_UNREACHABLE;
        } else {
            *status = esp_http_client_get_status_code(c);
            r = read_body(c, &text);
        }
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
    }
    chb_tls_release();
    if (r != RR_CLOUD_OK) {
        ESP_LOGW(TAG, "%s: %s", q->what, r == RR_CLOUD_NO_MEMORY ? "not enough memory" : "no answer");
        return r;
    }
    *out = cJSON_Parse(text);
    wipe_free(text);
    if (*status == 401 || *status == 403) {
        ESP_LOGW(TAG, "%s: HTTP %d", q->what, *status);
        r = RR_CLOUD_EXPIRED;
    } else if (!*out || *status >= 500) {
        ESP_LOGW(TAG, "%s: HTTP %d, %s", q->what, *status, *out ? "an error" : "not JSON");
        r = RR_CLOUD_UNREACHABLE;
    }
    if (r != RR_CLOUD_OK) {
        cJSON_Delete(*out);
        *out = NULL;
    }
    return r;
}

// "name=value&" pairs, the values escaped. False when it doesn't fit.
static bool form_add(char *out, size_t cap, const char *name, const char *value)
{
    size_t n = strlen(out);
    int w = snprintf(out + n, cap - n, "%s%s=", n ? "&" : "", name);
    n += (size_t)w;
    for (const char *p = value; n + 4 < cap; p++) {
        if (!*p) {
            out[n] = '\0';
            return true;
        }
        if (isalnum((unsigned char)*p) || strchr("-_.~", *p)) {
            out[n++] = *p;
        } else {
            n += (size_t)snprintf(out + n, cap - n, "%%%02X", (unsigned char)*p);
        }
    }
    return false;
}

static const char *str(const cJSON *o, const char *name)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, name);
    return cJSON_IsString(v) ? v->valuestring : "";
}

static int num(const cJSON *o, const char *name, int def)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, name);
    return cJSON_IsNumber(v) ? v->valueint : def;
}

static bool copy(char *out, size_t cap, const char *s)
{
    return s[0] && strlcpy(out, s, cap) < cap;
}

// ---- The account's side ---------------------------------------------------------

static const struct {
    const char *region, *host, *country, *calling_code;
} SERVERS[] = {
    {"us", "usiot.roborock.com", "US", "1"},
    {"eu", "euiot.roborock.com", "DE", "49"},
    {"cn", "cniot.roborock.com", "CN", "86"},
    {"ru", "ruiot.roborock.com", "RU", "7"},
};
#define N_SERVERS (sizeof(SERVERS) / sizeof(SERVERS[0]))

const char *rr_cloud_region_of(const char *host)
{
    for (size_t i = 0; i < N_SERVERS; i++) {
        if (strncasecmp(host, SERVERS[i].host, 5) == 0) {
            return SERVERS[i].region;
        }
    }
    return "";
}

static void url_of(char *out, size_t cap, const char *host, const char *path)
{
    if (CONFIG_CHB_TEST_CLOUD[0]) {
        snprintf(out, cap, "%s/%s", CONFIG_CHB_TEST_CLOUD, path);
    } else {
        snprintf(out, cap, "https://%s/%s", host, path);
    }
}

// A request to the account's server, which wants to know what asks.
// `extra` are two more headers, or NULL.
static rr_cloud_t account_ask(const rr_who_t *who, esp_http_client_method_t method, const char *what,
                              const char *path, const char *form, const char *extra[4], cJSON **out)
{
    char url[320], client[32];
    url_of(url, sizeof(url), who->host, path);
    rr_client_id(who->email, who->device, client, sizeof(client));
    req_t q = {
        .method = method, .url = url, .what = what, .form = form,
        .headers = {"header_clientid", client, "header_clientlang", "en", "header_appversion", "4.54.02",
                    "header_phonemodel", "Pixel 7", "header_phonesystem", "Android"},
    };
    for (int i = 0; extra && i < 4; i++) {
        q.headers[10 + i] = extra[i];
    }
    int status = 0;
    return ask(&q, &status, out);
}

// What the cloud's own code means; 200 is success.
static rr_cloud_t meaning(const cJSON *o, const char *what, char *detail, size_t detail_len)
{
    const int code = num(o, "code", -1);
    if (code == 200) {
        return RR_CLOUD_OK;
    }
    const char *msg = str(o, "msg");
    ESP_LOGW(TAG, "%s: the cloud answers %d (%s)", what, code, msg);
    if (detail) {
        snprintf(detail, detail_len, "%s (%d)", msg[0] ? msg : "Error", code);
    }
    switch (code) {
    case 2008: // no such account
    case 2012: // wrong password
    case 3030: // it lives in another region
    case 3039: // no such account in this region
        return RR_CLOUD_REJECTED;
    case 2018:
        return RR_CLOUD_CODE_WRONG;
    case 9002:
        return RR_CLOUD_TOO_MANY;
    case 3006:
    case 3009:
        return RR_CLOUD_TERMS;
    case 2010: // the token
        return RR_CLOUD_EXPIRED;
    default:
        return RR_CLOUD_FAILED;
    }
}

rr_cloud_t rr_cloud_region(rr_who_t *who, const char *region)
{
    size_t first = 0;
    for (size_t i = 0; i < N_SERVERS; i++) {
        if (strcmp(region, SERVERS[i].region) == 0) {
            first = i;
        }
    }
    strlcpy(who->host, SERVERS[first].host, sizeof(who->host));
    strlcpy(who->country, SERVERS[first].country, sizeof(who->country));
    strlcpy(who->calling_code, SERVERS[first].calling_code, sizeof(who->calling_code));
    char path[320] = "";
    if (!form_add(path, sizeof(path), "email", who->email)) {
        return RR_CLOUD_REJECTED;
    }
    rr_cloud_t r = RR_CLOUD_UNREACHABLE;
    // Any of the servers knows where an account lives.
    for (size_t i = 0; i < N_SERVERS; i++) {
        char url[480], rest[384];
        snprintf(rest, sizeof(rest), "api/v1/getUrlByEmail?%s&needtwostepauth=false", path);
        url_of(url, sizeof(url), SERVERS[(first + i) % N_SERVERS].host, rest);
        const req_t q = {.method = HTTP_METHOD_POST, .url = url, .what = "Region"};
        cJSON *o;
        int status = 0;
        r = ask(&q, &status, &o);
        if (r != RR_CLOUD_OK) {
            continue;
        }
        const cJSON *data = cJSON_GetObjectItemCaseSensitive(o, "data");
        const char *at = str(data, "url");
        const bool known = num(o, "code", 0) == 200 && at[0];
        const bool ours = known && (CONFIG_CHB_TEST_CLOUD[0] || rr_url_ok(at));
        if (ours && !region[0]) {
            const char *host = strstr(at, "://");
            host = host ? host + 3 : at;
            snprintf(who->host, sizeof(who->host), "%.*s", (int)strcspn(host, "/"), host);
            copy(who->country, sizeof(who->country), str(data, "country"));
            const cJSON *cc = cJSON_GetObjectItemCaseSensitive(data, "countrycode");
            if (cJSON_IsNumber(cc)) {
                snprintf(who->calling_code, sizeof(who->calling_code), "%d", cc->valueint);
            } else if (cJSON_IsString(cc)) {
                copy(who->calling_code, sizeof(who->calling_code), cc->valuestring);
            }
        }
        cJSON_Delete(o);
        // An answer without a region: the account may still sign in at the
        // server chosen above.
        return RR_CLOUD_OK;
    }
    return r;
}

rr_cloud_t rr_cloud_send_code(const rr_who_t *who, char *detail, size_t detail_len)
{
    char form[360] = "";
    if (!form_add(form, sizeof(form), "type", "login") || !form_add(form, sizeof(form), "email", who->email) ||
        !form_add(form, sizeof(form), "platform", "")) {
        return RR_CLOUD_REJECTED;
    }
    cJSON *o;
    rr_cloud_t r = account_ask(who, HTTP_METHOD_POST, "Sign-in code", "api/v4/email/code/send", form, NULL, &o);
    if (r == RR_CLOUD_OK) {
        r = meaning(o, "Sign-in code", detail, detail_len);
        cJSON_Delete(o);
    }
    return r;
}

// What both ways to sign in need: a key made for this sign-in, and the
// version of the terms, which the cloud compares.
typedef struct {
    char s[20], k[48];
    char major[8], minor[8];
} prep_t;

static rr_cloud_t prepare(const rr_who_t *who, prep_t *p)
{
    static const char ABC[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    for (int i = 0; i < 16; i++) {
        p->s[i] = ABC[esp_random() % (sizeof(ABC) - 1)];
    }
    p->s[16] = '\0';
    char path[64];
    snprintf(path, sizeof(path), "api/v3/key/sign?s=%s", p->s);
    cJSON *o;
    rr_cloud_t r = account_ask(who, HTTP_METHOD_POST, "Sign-in key", path, NULL, NULL, &o);
    if (r != RR_CLOUD_OK) {
        return r;
    }
    const bool ok = copy(p->k, sizeof(p->k), str(cJSON_GetObjectItemCaseSensitive(o, "data"), "k"));
    cJSON_Delete(o);
    if (!ok) {
        return RR_CLOUD_FAILED;
    }
    strcpy(p->major, "14");
    strcpy(p->minor, "0");
    snprintf(path, sizeof(path), "api/v3/app/agreement/latest?country=%s", who->country);
    if (account_ask(who, HTTP_METHOD_GET, "Terms", path, NULL, NULL, &o) == RR_CLOUD_OK) {
        const cJSON *data = cJSON_GetObjectItemCaseSensitive(o, "data");
        const int major = num(data, "majorVersion", -1), minor = num(data, "minorVersion", -1);
        if (major >= 0 && minor >= 0) {
            snprintf(p->major, sizeof(p->major), "%d", major % 10000);
            snprintf(p->minor, sizeof(p->minor), "%d", minor % 10000);
        }
        cJSON_Delete(o);
    }
    return RR_CLOUD_OK;
}

static rr_cloud_t sign_in(const rr_who_t *who, const prep_t *p, const char *path, const char *form, rr_login_t *out,
                          char *detail, size_t detail_len)
{
    const char *extra[4] = {"x-mercy-k", p->k, "x-mercy-ks", p->s};
    cJSON *o;
    rr_cloud_t r = account_ask(who, HTTP_METHOD_POST, "Sign-in", path, form, extra, &o);
    if (r == RR_CLOUD_EXPIRED) {
        return RR_CLOUD_REJECTED;
    }
    if (r != RR_CLOUD_OK) {
        return r;
    }
    r = meaning(o, "Sign-in", detail, detail_len);
    if (r == RR_CLOUD_OK) {
        const cJSON *data = cJSON_GetObjectItemCaseSensitive(o, "data");
        const cJSON *rr = cJSON_GetObjectItemCaseSensitive(data, "rriot");
        const cJSON *at = cJSON_GetObjectItemCaseSensitive(rr, "r");
        memset(out, 0, sizeof(*out));
        const bool all = copy(out->token, sizeof(out->token), str(data, "token")) &&
                         copy(out->r.u, sizeof(out->r.u), str(rr, "u")) &&
                         copy(out->r.s, sizeof(out->r.s), str(rr, "s")) &&
                         copy(out->r.h, sizeof(out->r.h), str(rr, "h")) &&
                         copy(out->r.k, sizeof(out->r.k), str(rr, "k")) &&
                         copy(out->r.api, sizeof(out->r.api), str(at, "a")) &&
                         copy(out->r.mqtt, sizeof(out->r.mqtt), str(at, "m"));
        if (!all) {
            ESP_LOGE(TAG, "Sign-in: the answer lacks something");
            snprintf(detail, detail_len, "The answer lacks something");
            r = RR_CLOUD_FAILED;
        }
    }
    cJSON_Delete(o);
    return r;
}

rr_cloud_t rr_cloud_sign_in_code(const rr_who_t *who, const char *code, rr_login_t *out, char *detail,
                                 size_t detail_len)
{
    prep_t p;
    rr_cloud_t r = prepare(who, &p);
    if (r != RR_CLOUD_OK) {
        return r;
    }
    char form[480] = "";
    if (!form_add(form, sizeof(form), "country", who->country) ||
        !form_add(form, sizeof(form), "countryCode", who->calling_code) ||
        !form_add(form, sizeof(form), "email", who->email) || !form_add(form, sizeof(form), "code", code) ||
        !form_add(form, sizeof(form), "majorVersion", p.major) ||
        !form_add(form, sizeof(form), "minorVersion", p.minor)) {
        return RR_CLOUD_CODE_WRONG;
    }
    return sign_in(who, &p, "api/v4/auth/email/login/code", form, out, detail, detail_len);
}

rr_cloud_t rr_cloud_sign_in_password(const rr_who_t *who, const char *password, rr_login_t *out, char *detail,
                                     size_t detail_len)
{
    prep_t p;
    rr_cloud_t r = prepare(who, &p);
    if (r != RR_CLOUD_OK) {
        return r;
    }
    char secret[200], form[900] = "";
    if (!rr_password(password, p.k, secret, sizeof(secret)) ||
        !form_add(form, sizeof(form), "email", who->email) ||
        !form_add(form, sizeof(form), "password", secret) ||
        !form_add(form, sizeof(form), "majorVersion", p.major) ||
        !form_add(form, sizeof(form), "minorVersion", p.minor)) {
        return RR_CLOUD_REJECTED;
    }
    r = sign_in(who, &p, "api/v4/auth/email/login/pwd", form, out, detail, detail_len);
    memset(secret, 0, sizeof(secret));
    memset(form, 0, sizeof(form));
    return r;
}

rr_cloud_t rr_cloud_home_id(const rr_who_t *who, const char *token, uint32_t *home)
{
    const char *extra[4] = {"Authorization", token};
    cJSON *o;
    rr_cloud_t r = account_ask(who, HTTP_METHOD_GET, "Home", "api/v1/getHomeDetail", NULL, extra, &o);
    if (r != RR_CLOUD_OK) {
        return r;
    }
    r = meaning(o, "Home", NULL, 0);
    if (r == RR_CLOUD_OK) {
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(o, "data"), "rrHomeId");
        *home = cJSON_IsNumber(id) ? (uint32_t)id->valuedouble : 0;
        r = *home ? RR_CLOUD_OK : RR_CLOUD_FAILED;
    }
    cJSON_Delete(o);
    return r;
}

// ---- The robots' side ----------------------------------------------------------------

static rr_cloud_t signed_ask(const rr_rriot_t *rr, esp_http_client_method_t method, const char *what,
                             const char *path, const char *body, cJSON **result)
{
    char url[200], nonce[7], auth[320];
    static const char ABC[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    for (int i = 0; i < 6; i++) {
        nonce[i] = ABC[esp_random() % (sizeof(ABC) - 1)];
    }
    nonce[6] = '\0';
    snprintf(url, sizeof(url), "%s%s", rr->api, path);
    rr_hawk(rr, path, "", body ? body : "", nonce, (uint32_t)time(NULL), auth, sizeof(auth));
    const req_t q = {.method = method, .url = url, .what = what, .headers = {"Authorization", auth},
                     .form = body, .json = true};
    cJSON *o;
    int status = 0;
    rr_cloud_t r = ask(&q, &status, &o);
    if (r != RR_CLOUD_OK) {
        return r;
    }
    if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "success"))) {
        ESP_LOGW(TAG, "%s: the cloud answers %d (%s)", what, num(o, "code", status), str(o, "msg"));
        r = RR_CLOUD_FAILED;
    } else if (result) {
        *result = cJSON_DetachItemFromObjectCaseSensitive(o, "result");
        r = *result ? RR_CLOUD_OK : RR_CLOUD_FAILED;
    }
    cJSON_Delete(o);
    return r;
}

rr_cloud_t rr_cloud_home(const rr_rriot_t *r, uint32_t home, cJSON **out)
{
    char path[48];
    snprintf(path, sizeof(path), "/v2/user/homes/%lu", (unsigned long)home);
    return signed_ask(r, HTTP_METHOD_GET, "Robots", path, NULL, out);
}

rr_cloud_t rr_cloud_scenes(const rr_rriot_t *r, uint32_t home, cJSON **out)
{
    char path[48];
    snprintf(path, sizeof(path), "/user/scene/home/%lu", (unsigned long)home);
    return signed_ask(r, HTTP_METHOD_GET, "Routines", path, NULL, out);
}

rr_cloud_t rr_cloud_scene_run(const rr_rriot_t *r, uint32_t scene)
{
    char path[56];
    snprintf(path, sizeof(path), "/user/scene/%lu/execute", (unsigned long)scene);
    return signed_ask(r, HTTP_METHOD_POST, "Run a routine", path, NULL, NULL);
}

// /user/devices/<id>/jobs[/<job>]. False for an ID that isn't one.
static bool jobs_path(char out[96], const char *id, const char *job)
{
    static const char OK[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    if (!id[0] || id[strspn(id, OK)] || job[strspn(job, OK)]) {
        return false;
    }
    const int n = snprintf(out, 96, "/user/devices/%s/jobs%s%s", id, job[0] ? "/" : "", job);
    return n > 0 && n < 96;
}

rr_cloud_t rr_cloud_jobs(const rr_rriot_t *r, const char *id, cJSON **out)
{
    char path[96];
    *out = NULL;
    return jobs_path(path, id, "") ? signed_ask(r, HTTP_METHOD_GET, "Schedules", path, NULL, out) : RR_CLOUD_FAILED;
}

rr_cloud_t rr_cloud_job_write(const rr_rriot_t *r, const char *id, const char *job, const cJSON *what, cJSON **out)
{
    char path[96];
    *out = NULL;
    if (!jobs_path(path, id, job)) {
        return RR_CLOUD_FAILED;
    }
    if (!what) {
        return job[0] ? signed_ask(r, HTTP_METHOD_DELETE, "Remove a schedule", path, NULL, NULL) : RR_CLOUD_FAILED;
    }
    char *body = cJSON_PrintUnformatted(what);
    const rr_cloud_t res =
        body ? signed_ask(r, job[0] ? HTTP_METHOD_PUT : HTTP_METHOD_POST, "Save a schedule", path, body, job[0] ? NULL : out)
             : RR_CLOUD_NO_MEMORY;
    cJSON_free(body);
    return res;
}
