// SPDX-License-Identifier: GPL-3.0-or-later
//
// Who is asked, and what leaves the bridge: the real chb_usage.c with
// records, a clock and a relay made up here. Nothing may be sent without a
// yes to the question this version asks (docs/usage-statistics.md).

// The bridge's clock, which goes on through restarts.
#include <time.h>
static time_t clock_now(void);
#define time(x) clock_now()

// Its timer's interval has the name of the harness's macro, which comes after.
#include "../../components/chb_usage/src/chb_usage.c"
static const int64_t STEP = CHECK;
#undef CHECK

#include "check.h"

#define HOST "stats.example"
#define OLD_ID "1804289383.846930886"

// ---- The bridge --------------------------------------------------------------

static struct {
    char key[16], value[64];
} g_rec[16];
static const char *g_fail; // storing this key fails
static int64_t g_us;
static int64_t g_began = 1800000000; // when this start was, Unix time
static int g_sent;         // reports that reached the relay
static char g_body[USAGE_BODY_MAX + 1];
static const char *g_post;
static int g_restarts;     // planned ones counted since the last clear
static uint32_t g_random = 1000;
static const char *g_version = "0.5.0";
static chb_vac_t g_vacs[4];
static int g_n_vacs;
static int g_status = 204; // what the relay answers

static time_t clock_now(void)
{
    return (time_t)(g_began + g_us / SECOND);
}

static int slot(const char *key)
{
    for (int i = 0; i < 16; i++) {
        if (strcmp(g_rec[i].key, key) == 0) {
            return i;
        }
    }
    return -1;
}

static const char *rec(const char *key)
{
    const int i = slot(key);
    return i < 0 ? NULL : g_rec[i].value;
}

esp_err_t chb_sys_set_str(const char *key, const char *value)
{
    if (g_fail && strcmp(g_fail, key) == 0) {
        return ESP_FAIL;
    }
    int i = slot(key);
    if (!value) {
        if (i >= 0) {
            memset(&g_rec[i], 0, sizeof(g_rec[i]));
        }
        return ESP_OK;
    }
    i = i < 0 ? slot("") : i;
    CHECK(strlen(key) <= 15 && strlen(value) < sizeof(g_rec[i].value));
    snprintf(g_rec[i].key, sizeof(g_rec[i].key), "%s", key);
    snprintf(g_rec[i].value, sizeof(g_rec[i].value), "%s", value);
    return ESP_OK;
}

bool chb_sys_get_str(const char *key, char *out, size_t len)
{
    const char *v = rec(key);
    if (!v || strlen(v) >= len) {
        return false;
    }
    strcpy(out, v);
    return true;
}

void chb_sys_restarts(chb_restarts_t *out)
{
    memset(out, 0, sizeof(*out));
    out->n[CHB_RESTART_PLANNED] = (uint16_t)g_restarts;
}

void chb_sys_restarts_clear(void) { g_restarts = 0; }

int64_t esp_timer_get_time(void) { return g_us; }
esp_err_t esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *out) { *out = NULL; return ESP_OK; }
esp_err_t esp_timer_start_once(esp_timer_handle_t t, uint64_t us) { return ESP_OK; }
esp_err_t esp_timer_stop(esp_timer_handle_t t) { return ESP_OK; }
uint32_t esp_random(void) { return ++g_random; }
size_t heap_caps_get_total_size(unsigned caps) { return 8 << 20; }
size_t heap_caps_get_free_size(unsigned caps) { return 200 * 1024; }
size_t heap_caps_get_largest_free_block(unsigned caps) { return 100 * 1024; }

static int g_mutex;
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return &g_mutex; }
int xSemaphoreTake(SemaphoreHandle_t m, unsigned ticks) { CHECK(*m == 0); *m = 1; return pdTRUE; }
int xSemaphoreGive(SemaphoreHandle_t m) { *m = 0; return pdTRUE; }
int xTaskCreate(TaskFunction_t fn, const char *name, unsigned stack, void *arg, unsigned prio, void *out)
{
    fn(arg);
    return pdPASS;
}
void vTaskDelete(void *task) {}
void vTaskDelay(unsigned ticks) {}

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *cfg)
{
    CHECK_STR(cfg->url, CHB_CFG_USAGE_URL);
    return (esp_http_client_handle_t)&g_body;
}
esp_err_t esp_http_client_set_header(esp_http_client_handle_t c, const char *k, const char *v) { return ESP_OK; }
esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t c, const char *d, int len) { g_post = d; return ESP_OK; }
esp_err_t esp_http_client_perform(esp_http_client_handle_t c)
{
    snprintf(g_body, sizeof(g_body), "%s", g_post);
    g_sent++;
    return ESP_OK;
}
int esp_http_client_get_status_code(esp_http_client_handle_t c) { return g_status; }
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c) { return ESP_OK; }

const char *chb_ota_version(void) { return g_version; }
const char *chb_ota_channel(void) { return "stable"; }
int chb_ota_official(void) { return 1; }
bool chb_ota_on_trial(void) { return false; }
bool chb_ota_busy(void) { return false; }
bool chb_net_connected(void) { return true; }
chb_mqtt_state_t chb_mqtt_state(void) { return CHB_MQTT_OFF; }
const char *chb_platform_chosen(void) { return "homekit"; }
const chb_platform_t *chb_platform_active(void) { return NULL; }
bool chb_net_time_synced(void) { return true; }
bool chb_tls_acquire(uint32_t timeout_ms) { return true; }
void chb_tls_release(void) {}
int chb_core_vacs(char ids[CHB_VACS_MAX][CHB_ID_LEN])
{
    for (int i = 0; i < g_n_vacs; i++) {
        strcpy(ids[i], g_vacs[i].id);
    }
    return g_n_vacs;
}
bool chb_core_vac(const char *id, chb_vac_t *out)
{
    for (int i = 0; i < g_n_vacs; i++) {
        if (strcmp(g_vacs[i].id, id) == 0) {
            *out = g_vacs[i];
            return true;
        }
    }
    return false;
}

// ---- Steps -------------------------------------------------------------------

// A restart: what is in RAM is gone, the records stay.
static void boot(void)
{
    memset(&s, 0, sizeof(s));
    s.sent_uptime_s = -1;
    s_available = UNKNOWN;
    s_task = false;
    g_began += g_us / SECOND;
    g_us = 0;
    g_mutex = 0;
    g_fail = NULL;
    chb_usage_start();
}

static void wipe(void)
{
    memset(g_rec, 0, sizeof(g_rec));
    g_sent = g_restarts = 0;
    g_body[0] = '\0';
}

// Two days of the timer; how many reports that sent.
static int two_days(void)
{
    const int before = g_sent;
    for (int i = 0; i < 2 * 24 * 4; i++) {
        g_us += STEP;
        on_timer(NULL);
    }
    return g_sent - before;
}

// What the page gets: {"share":..,"seen":..[,"again":true]}.
static void check_info(int line, const char *want)
{
    cJSON *o = chb_usage_info_json();
    char *text = cJSON_PrintUnformatted(o);
    if (strcmp(text, want) != 0) {
        fprintf(stderr, "from line %d:\n", line);
    }
    CHECK_STR(text, want);
    free(text);
    cJSON_Delete(o);
}
#define INFO(want) check_info(__LINE__, want)

#define ASKED "{\"share\":null,\"seen\":false}"
#define ASKED_AGAIN "{\"share\":null,\"seen\":false,\"again\":true}"

static void has(const char *key, const char *value)
{
    char v[64];
    snprintf(v, sizeof(v), "\"%s\":\"%s\"", key, value);
    if (!strstr(g_body, v)) {
        fprintf(stderr, "no %s in %s\n", v, g_body);
    }
    CHECK(strstr(g_body, v) != NULL);
}

// The records as a version with an earlier question leaves them after a yes.
static void old_yes(void)
{
    wipe();
    chb_sys_set_str("use_share", "1");
    chb_sys_set_str("use_answer", "0 " OLD_ID);
    chb_sys_set_str("use_seen", "0");
    chb_sys_set_str("use_host", HOST);
    chb_sys_set_str("use_id", OLD_ID);
    chb_sys_set_str("use_at", "1700000000");
    chb_sys_set_str("use_fw", "0.4.0");
    g_restarts = 3;
}

static void old_no(void)
{
    wipe();
    chb_sys_set_str("use_share", "0");
    chb_sys_set_str("use_answer", "0 ");
    chb_sys_set_str("use_seen", "0");
}

// ---- Tests -------------------------------------------------------------------

static void test_new_bridge(void)
{
    wipe();
    boot();
    INFO(ASKED);
    CHECK_INT(two_days(), 0);
    CHECK_INT(chb_usage_set(-1, true), ESP_OK); // it opened by itself, and was closed
    boot();
    INFO("{\"share\":null,\"seen\":true}");
    CHECK_INT(two_days(), 0);

    CHECK_INT(chb_usage_set(1, false), ESP_OK);
    INFO("{\"share\":true,\"seen\":true}");
    CHECK(two_days() >= 2);
    has("id", rec("use_id"));
    boot();
    INFO("{\"share\":true,\"seen\":true}");
}

// Shown and closed on an earlier version: never answered, so nothing is
// said of an earlier answer.
static void test_never_answered(void)
{
    wipe();
    chb_sys_set_str("use_seen", "0");
    boot();
    INFO(ASKED);
    CHECK_INT(two_days(), 0);
}

static void test_yes_asked_again(void)
{
    old_yes();
    boot();
    INFO(ASKED_AGAIN);
    CHECK_INT(two_days(), 0);
    // What Is Sent has the number, for whoever wants the data deleted, and
    // no restarts: nobody agreed to telling them.
    cJSON *o = chb_usage_json();
    const cJSON *r = cJSON_GetObjectItem(o, "report");
    CHECK_STR(cJSON_GetStringValue(cJSON_GetObjectItem(r, "id")), OLD_ID);
    CHECK_INT(cJSON_GetObjectItem(cJSON_GetObjectItem(r, "restarts"), "planned")->valueint, 0);
    cJSON_Delete(o);

    // Closed without an answer: still open, still silent, also after a restart.
    CHECK_INT(chb_usage_set(-1, true), ESP_OK);
    boot();
    INFO("{\"share\":null,\"seen\":true,\"again\":true}");
    CHECK_INT(two_days(), 0);
    // The version before finds its own answer untouched.
    CHECK_STR(rec("use_share"), "1");
    CHECK_STR(rec("use_id"), OLD_ID);
    CHECK_STR(rec("use_fw"), "0.4.0");

    // Yes: the same bridge, which was updated, and nothing from before.
    CHECK_INT(chb_usage_set(1, false), ESP_OK);
    INFO("{\"share\":true,\"seen\":true}");
    g_us += STEP;
    on_timer(NULL);
    CHECK_INT(g_sent, 1);
    has("report", "update");
    has("updated_from", "0.4.0");
    has("id", OLD_ID);
    CHECK(two_days() >= 2);
    has("report", "daily");
    CHECK(strstr(g_body, "\"planned\":0") != NULL);
    boot();
    INFO("{\"share\":true,\"seen\":true}");
}

static void test_yes_then_no(void)
{
    old_yes();
    boot();
    CHECK_INT(chb_usage_set(0, false), ESP_OK);
    INFO("{\"share\":false,\"seen\":true}");
    CHECK(!rec("use_id") && !rec("use_host") && !rec("use_at") && !rec("use_fw"));
    CHECK_INT(two_days(), 0);
    boot();
    INFO("{\"share\":false,\"seen\":true}");
    CHECK_INT(two_days(), 0);
}

static void test_no_asked_again(void)
{
    old_no();
    boot();
    INFO(ASKED_AGAIN);
    CHECK_INT(two_days(), 0);
    CHECK_INT(chb_usage_set(0, false), ESP_OK);
    boot();
    INFO("{\"share\":false,\"seen\":true}");
    CHECK_INT(two_days(), 0);

    old_no();
    boot();
    CHECK_INT(chb_usage_set(1, false), ESP_OK);
    CHECK(rec("use_id") && strcmp(rec("use_id"), OLD_ID) != 0);
    CHECK(two_days() >= 2);
}

// An answer given on an earlier version, after going back to it, is one to
// the earlier question.
static void test_after_going_back(void)
{
    old_yes();
    boot();
    chb_usage_set(1, false);
    chb_sys_set_str("use_share", "0"); // there: turned off
    chb_sys_set_str("use_id", NULL);
    chb_sys_set_str("use_host", NULL);
    boot();
    INFO("{\"share\":null,\"seen\":true,\"again\":true}");
    CHECK_INT(two_days(), 0);

    old_no();
    boot();
    chb_usage_set(0, false);
    chb_sys_set_str("use_share", "1"); // there: turned on
    chb_sys_set_str("use_id", OLD_ID);
    chb_sys_set_str("use_host", HOST);
    boot();
    INFO("{\"share\":null,\"seen\":true,\"again\":true}");
    CHECK_INT(two_days(), 0);
}

static void test_other_host(void)
{
    old_yes();
    chb_sys_set_str("use_host", "elsewhere.example");
    boot();
    INFO("{\"share\":false,\"seen\":false}");
    CHECK_INT(two_days(), 0);
    CHECK_STR(rec("use_id"), OLD_ID); // for the way back
}

// An answer that couldn't be stored is none.
static void test_storage(void)
{
    static const char *const keys[] = {"use_answer", "use_host", "use_id", "use_share"};
    for (int i = 0; i < 4; i++) {
        old_no();
        boot();
        g_fail = keys[i];
        CHECK(chb_usage_set(1, false) != ESP_OK);
        INFO(ASKED_AGAIN);
        CHECK_INT(two_days(), 0);
        boot();
        CHECK_INT(two_days(), 0);
    }
    old_yes();
    boot();
    g_fail = "use_answer";
    CHECK(chb_usage_set(1, false) != ESP_OK);
    INFO(ASKED_AGAIN);
    CHECK_INT(two_days(), 0);
    boot();
    INFO(ASKED_AGAIN);
}

static void robot(const char *model, const char *serial, bool local, rr_phase_t phase)
{
    chb_vac_t *v = &g_vacs[g_n_vacs++];
    memset(v, 0, sizeof(*v));
    snprintf(v->id, sizeof(v->id), "a1b2c3d4e5f6g7h%d", g_n_vacs);
    snprintf(v->model, sizeof(v->model), "%s", model);
    snprintf(v->serial, sizeof(v->serial), "%s", serial);
    snprintf(v->name, sizeof(v->name), "Dusty");
    snprintf(v->ip, sizeof(v->ip), "192.0.2.7");
    v->seen = true;
    v->local = local;
    v->st.phase = phase;
}

static void test_robots(void)
{
    robot("roborock.vacuum.a00", "R0001234", true, RR_CLEANING);
    robot("roborock.vacuum.a00", "R0001235", false, RR_CHARGED);
    robot("roborock.vacuum.a00", "R0001236", false, RR_OFFLINE); // its last answer is long ago
    robot("roborock.vacuum.k1234567", "K1234567", true, RR_CHARGED); // its serial number
    old_no();
    boot();
    chb_usage_set(1, false);
    g_us += STEP;
    on_timer(NULL);
    CHECK(strstr(g_body, "\"robots\":4,\"models\":[{\"model\":null,\"robots\":1,\"cloud_robots\":0},"
                         "{\"model\":\"roborock.vacuum.a00\",\"robots\":3,\"cloud_robots\":1}]") != NULL);
    static const char *const never[] = {"K1234567", "k1234567", "R000", "a1b2c3", "Dusty", "192.0.2"};
    for (size_t i = 0; i < sizeof(never) / sizeof(never[0]); i++) {
        CHECK(strstr(g_body, never[i]) == NULL);
    }
    g_n_vacs = 0;
}

// The relay isn't there yet: one try a day, and the first report once it is.
static void test_no_relay_yet(void)
{
    wipe();
    boot();
    chb_usage_set(1, false);
    g_status = 404;
    const int tries = two_days();
    CHECK(tries >= 2 && tries <= 3);
    g_status = 204;
    CHECK(two_days() >= 2);
    CHECK(rec("use_at") != NULL);
}

int main(void)
{
    test_new_bridge();
    test_never_answered();
    test_yes_asked_again();
    test_yes_then_no();
    test_no_asked_again();
    test_after_going_back();
    test_other_host();
    test_storage();
    test_robots();
    test_no_relay_yet();
    return check_done();
}
