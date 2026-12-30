// SPDX-License-Identifier: GPL-3.0-or-later
//
// MQTT with Tasmota's topic layout (docs/mqtt.md). The bridge has a device
// topic, <topic> (chiri_<bridge ID> unless set), and each robot is a level
// below it: <dt> is <topic>/<slug>.
//
//   cmnd/<dt>/<Command>     Action, Mode, Fan, Water, Route, CleanRooms,
//                           Routine, Rpc. An empty payload only asks.
//   cmnd/<topic>/Routine    a routine, whichever robots it is for
//   stat/<dt>/RESULT        {"<Command>": value} or {"Command": "Error", ...}
//   tele/<dt>/STATE         retained: after every change and every interval
//   tele/<dt>/HASTATE       retained: what Home Assistant's vacuum reads
//   tele/<dt>/LWT           Online / Offline: whether the robot answers
//   tele/<topic>/LWT        Online / Offline: the bridge (MQTT last will)
//   tele/<topic>/STATE      the bridge's own state
//
// The MQTT task owns the client and the list of robots. The client's task
// only copies a command into the queue, and a request that waits for a
// robot runs in a task of its own, which gives its answer back the same way.

#include "chb_mqtt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_heap_caps.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_tls_errors.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "chb_config_gen.h"
#include "chb_core.h"
#include "chb_mqtt_ha.h"
#include "chb_mqtt_rules.h"
#include "chb_net.h"
#include "chb_settings.h"
#include "chb_tls.h"
#include "mqtt_client.h"

static const char *TAG = "mqtt";

#define PAYLOAD_MAX 1024     // of a command
#define OUTBOX_MAX 12288     // unacknowledged bytes to wait for: they take internal RAM
#define TELE_MS(s) ((int64_t)(s) * 1000)

typedef struct {
    bool enabled;
    char host[64];
    int port;
    bool tls;
    char user[64];
    char pass[64];
    char topic[MQR_TOPIC_MAX + 1];
    char prefix[MQR_PREFIX_MAX + 1]; // of the default topic, from the build options
    int tele_s;
    bool ha;
} cfg_t;

typedef enum {
    Q_VAC,        // a robot's state, name or rooms changed
    Q_VACS,       // robots were added or removed
    Q_ROUTINES,
    Q_REFUSED,    // a robot refused what it was told; `text` says what
    Q_COMMAND,    // `p` is a command_t
    Q_ANSWER,     // `p` is an answer_t
    Q_WAKE,       // to look at s.reconfig and s.fresh
} q_type_t;

typedef struct {
    uint8_t type;
    char id[CHB_ID_LEN];
    char text[24];
    void *p; // from malloc(), freed by the task that takes it
} q_item_t;

typedef struct {
    char slug[MQR_SLUG_LEN]; // "" for the bridge
    char cmd[24];
    bool too_long;
    char payload[];
} command_t;

// A request for the task that waits, and what came of it.
typedef struct {
    char id[CHB_ID_LEN];
    char slug[MQR_SLUG_LEN];
    char method[48];
    char *params; // cJSON_free()
} rpc_t;

typedef struct {
    char slug[MQR_SLUG_LEN];
    char *text; // cJSON_free()
} answer_t;

typedef struct {
    char id[CHB_ID_LEN];
    char slug[MQR_SLUG_LEN];
    bool online;
    // What was published in this session
    bool lwt_sent, disc_sent, state_sent, ha_sent;
    uint32_t disc_hash, state_hash, ha_hash;
    uint32_t seen; // mqh_seen() of every state so far
    int n_routines;
    uint32_t routine[CHB_SCENES_MAX];
} tracked_t;

static struct {
    cfg_t cfg;
    chb_mqtt_state_t state;
    char error[20];
    esp_mqtt_client_handle_t client;
    bool tls_slot;
    // Kept outside the queue, which may be full: these must not be lost.
    volatile bool reconfig; // settings changed
    volatile bool fresh;    // a new session with the broker
    QueueHandle_t q;
    TaskHandle_t task;
    QueueHandle_t rpc_q; // from the first Rpc command on
    chb_mqtt_listener_t listener;
    void *listener_ctx;
    char bridge_dt[MQR_TOPIC_MAX + 1];
    char page[72];
    tracked_t *vacs; // CHB_VACS_MAX of them, only while MQTT is on
    int n_vacs;
    int64_t next_tele_ms;
    int64_t retry_ms;  // when to try again after no TLS session was free; 0: never
} s;

// Uptime of the client's last try to connect, which it makes every ten
// seconds. Its own task writes it.
static volatile uint32_t s_tried_s;
#define TRIES_STOPPED_S 180

// ---- Settings ------------------------------------------------------------------

static void load_cfg(cfg_t *c)
{
    memset(c, 0, sizeof(*c));
    cJSON *d = chb_settings_load("mqtt");
    c->enabled = chb_json_bool(d, "enabled", false);
    strlcpy(c->host, chb_json_str(d, "host", ""), sizeof(c->host));
    c->tls = chb_json_bool(d, "tls", false);
    c->port = (int)chb_json_num(d, "port", c->tls ? 8883 : 1883);
    strlcpy(c->user, chb_json_str(d, "user", ""), sizeof(c->user));
    strlcpy(c->pass, chb_json_str(d, "pass", ""), sizeof(c->pass));
    strlcpy(c->prefix, mqr_prefix(chb_json_str(d, "prefix", "")), sizeof(c->prefix));
    mqr_topic(chb_json_str(d, "topic", ""), c->prefix, chb_net_bridge_id(), c->topic, sizeof(c->topic));
    c->tele_s = (int)chb_json_num(d, "tele", 60);
    c->ha = chb_json_bool(d, "ha", true);
    cJSON_Delete(d);
    if (c->tele_s < 10) {
        c->tele_s = 10;
    }
}

void chb_mqtt_topic(char *out, size_t len)
{
    cJSON *d = chb_settings_load("mqtt"); // one read for both fields
    mqr_topic(chb_json_str(d, "topic", ""), chb_json_str(d, "prefix", ""), chb_net_bridge_id(), out, len);
    cJSON_Delete(d);
}

const char *chb_mqtt_state_name(chb_mqtt_state_t st)
{
    switch (st) {
    case CHB_MQTT_CONNECTING:
        return "connecting";
    case CHB_MQTT_CONNECTED:
        return "connected";
    case CHB_MQTT_ERROR:
        return "error";
    default:
        return "off";
    }
}

chb_mqtt_state_t chb_mqtt_state(void)
{
    return s.state;
}

const char *chb_mqtt_error(void)
{
    return s.error[0] ? s.error : NULL;
}

void chb_mqtt_set_listener(chb_mqtt_listener_t cb, void *ctx)
{
    s.listener_ctx = ctx;
    s.listener = cb;
}

static void set_state(chb_mqtt_state_t st, const char *error)
{
    bool changed = st != s.state || strcmp(s.error, error ? error : "") != 0;
    s.state = st;
    strlcpy(s.error, error ? error : "", sizeof(s.error));
    if (changed && s.listener) {
        s.listener(s.listener_ctx);
    }
}

cJSON *chb_mqtt_config_json(void)
{
    cfg_t c;
    load_cfg(&c);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "enabled", c.enabled);
    cJSON_AddStringToObject(o, "host", c.host);
    cJSON_AddNumberToObject(o, "port", c.port);
    cJSON_AddBoolToObject(o, "tls", c.tls);
    cJSON_AddStringToObject(o, "user", c.user);
    cJSON *pw = cJSON_AddObjectToObject(o, "password");
    cJSON_AddBoolToObject(pw, "set", c.pass[0] != '\0');
    cJSON_AddStringToObject(o, "topic", c.topic);
    char def[MQR_TOPIC_MAX + 1];
    mqr_topic(NULL, c.prefix, chb_net_bridge_id(), def, sizeof(def));
    cJSON_AddStringToObject(o, "topic_default", def);
    cJSON_AddNumberToObject(o, "telemetry_s", c.tele_s);
    cJSON_AddBoolToObject(o, "ha_discovery", c.ha);
    cJSON_AddStringToObject(o, "state", chb_mqtt_state_name(s.state));
    if (s.error[0]) {
        cJSON_AddStringToObject(o, "error", s.error);
    } else {
        cJSON_AddNullToObject(o, "error");
    }
    memset(&c, 0, sizeof(c));
    return o;
}

static esp_err_t start_task(void);
static bool post(const q_item_t *it, int wait_ms);

esp_err_t chb_mqtt_config_put(const cJSON *b, char *err, size_t err_len)
{
    cJSON *d = chb_settings_load_obj("mqtt");
    if (!d) {
        strlcpy(err, "storage", err_len);
        return ESP_FAIL;
    }
    const cJSON *v;
    esp_err_t res = ESP_OK;
#define FAIL(code)                         \
    do {                                   \
        strlcpy(err, code, err_len);       \
        res = ESP_ERR_INVALID_ARG;         \
        goto done;                         \
    } while (0)
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "enabled"))) {
        if (!cJSON_IsBool(v)) {
            FAIL("bad_request");
        }
        chb_json_set_bool(d, "enabled", cJSON_IsTrue(v));
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "host"))) {
        if (!cJSON_IsString(v) || strlen(v->valuestring) >= 64 || strchr(v->valuestring, '/')) {
            FAIL("bad_host");
        }
        chb_json_set_str(d, "host", v->valuestring);
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "port"))) {
        if (!cJSON_IsNumber(v) || v->valueint < 1 || v->valueint > 65535) {
            FAIL("bad_port");
        }
        chb_json_set_num(d, "port", v->valueint);
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "tls"))) {
        if (!cJSON_IsBool(v)) {
            FAIL("bad_request");
        }
        chb_json_set_bool(d, "tls", cJSON_IsTrue(v));
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "user"))) {
        if (!cJSON_IsString(v) || strlen(v->valuestring) >= 64) {
            FAIL("bad_request");
        }
        chb_json_set_str(d, "user", v->valuestring);
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "password"))) {
        if (cJSON_IsNull(v)) {
            chb_json_set_str(d, "pass", "");
        } else if (cJSON_IsString(v) && strlen(v->valuestring) < 64) {
            chb_json_set_str(d, "pass", v->valuestring);
        } else {
            FAIL("bad_request");
        }
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "topic"))) {
        // Null, empty or the default itself: follow the default, so a
        // backup restored on another bridge takes that bridge's ID.
        char def[MQR_TOPIC_MAX + 1];
        mqr_topic(NULL, mqr_prefix(chb_json_str(d, "prefix", "")), chb_net_bridge_id(), def, sizeof(def));
        if (cJSON_IsNull(v) || (cJSON_IsString(v) && (!v->valuestring[0] || strcmp(v->valuestring, def) == 0))) {
            chb_json_set_str(d, "topic", NULL);
        } else if (cJSON_IsString(v) && mqr_name_ok(v->valuestring, MQR_TOPIC_MAX)) {
            chb_json_set_str(d, "topic", v->valuestring);
        } else {
            FAIL("bad_topic");
        }
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "telemetry_s"))) {
        if (!cJSON_IsNumber(v) || v->valueint < 10 || v->valueint > 3600) {
            FAIL("bad_request");
        }
        chb_json_set_num(d, "tele", v->valueint);
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "ha_discovery"))) {
        if (!cJSON_IsBool(v)) {
            FAIL("bad_request");
        }
        chb_json_set_bool(d, "ha", cJSON_IsTrue(v));
    }
    if (chb_json_bool(d, "enabled", false) && !chb_json_str(d, "host", "")[0]) {
        FAIL("bad_host");
    }
    if (chb_settings_save("mqtt", d) != ESP_OK) {
        FAIL("storage");
    }
#undef FAIL
done:
    cJSON_Delete(d);
    if (res == ESP_OK && s.q) {
        if (s.task) {
            s.reconfig = true;
            post(&(q_item_t){.type = Q_WAKE}, 0);
        } else {
            // The task starts once MQTT is first enabled, and reads the
            // new settings itself.
            cfg_t *c = malloc(sizeof(*c));
            if (c) {
                load_cfg(c);
                if (c->enabled && start_task() != ESP_OK) {
                    res = ESP_ERR_NO_MEM;
                    strlcpy(err, "no_memory", err_len);
                }
                free(c);
            }
        }
    }
    return res;
}

cJSON *chb_mqtt_info_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "state", chb_mqtt_state_name(s.state));
    if (s.cfg.enabled && s.cfg.host[0]) {
        char broker[80];
        snprintf(broker, sizeof(broker), "%s:%d", s.cfg.host, s.cfg.port);
        cJSON_AddStringToObject(o, "broker", broker);
        cJSON_AddBoolToObject(o, "tls", s.cfg.tls);
        cJSON_AddStringToObject(o, "client_id", s.bridge_dt);
    } else {
        cJSON_AddNullToObject(o, "broker");
        cJSON_AddBoolToObject(o, "tls", false);
        cJSON_AddNullToObject(o, "client_id");
    }
    return o;
}

// ---- Publishing --------------------------------------------------------------------

static bool connected(void)
{
    return s.client && s.state == CHB_MQTT_CONNECTED;
}

static void pub(const char *topic, const char *payload, bool retain)
{
    if (!connected()) {
        return;
    }
    // A retained message is kept until the broker has it. The configs of
    // six robots at once would fill the memory.
    for (int i = 0; retain && i < 40 && connected() && esp_mqtt_client_get_outbox_size(s.client) > OUTBOX_MAX; i++) {
        vTaskDelay(pdMS_TO_TICKS(25));
    }
    esp_mqtt_client_publish(s.client, topic, payload, 0, retain ? 1 : 0, retain);
}

static void pub_json(const char *topic, cJSON *o, bool retain)
{
    char *t = o ? cJSON_PrintUnformatted(o) : NULL;
    cJSON_Delete(o);
    if (t) {
        pub(topic, t, retain);
        cJSON_free(t);
    }
}

// <dir>/<topic>/<slug>/<leaf>, or the bridge's own with an empty slug.
static const char *topic_of(const char *dir, const char *slug, const char *leaf, char out[112])
{
    snprintf(out, 112, "%s/%s%s%s/%s", dir, s.bridge_dt, slug[0] ? "/" : "", slug, leaf);
    return out;
}

static tracked_t *track(const chb_vac_t *v)
{
    for (int i = 0; i < s.n_vacs; i++) {
        if (strcmp(s.vacs[i].id, v->id) == 0) {
            return &s.vacs[i];
        }
    }
    if (!s.vacs || s.n_vacs >= CHB_VACS_MAX) {
        return NULL;
    }
    tracked_t *t = &s.vacs[s.n_vacs++];
    memset(t, 0, sizeof(*t));
    strlcpy(t->id, v->id, sizeof(t->id));
    strlcpy(t->slug, v->slug, sizeof(t->slug));
    return t;
}

static void publish_lwt(tracked_t *t, const chb_vac_t *v)
{
    const bool online = v->st.phase != RR_OFFLINE;
    if (!t->lwt_sent || online != t->online) {
        char topic[112];
        pub(topic_of("tele", t->slug, "LWT", topic), online ? "Online" : "Offline", true);
        t->online = online;
        t->lwt_sent = true;
    }
}

// Publishes it unless it is what `hash` stands for.
static void publish_changed(const char *topic, cJSON *o, bool *sent, uint32_t *hash)
{
    char *text = o ? cJSON_PrintUnformatted(o) : NULL;
    cJSON_Delete(o);
    if (!text) {
        return;
    }
    const uint32_t h = mqr_hash(MQR_HASH, text, strlen(text));
    if (!*sent || *hash != h) {
        pub(topic, text, true);
        *sent = true;
        *hash = h;
    }
    cJSON_free(text);
}

// A read that changed nothing publishes nothing; telemetry_due() makes the
// state go out again.
static void publish_state(tracked_t *t, const chb_vac_t *v)
{
    chb_rooms_t *rooms = v->seen ? malloc(sizeof(*rooms)) : NULL;
    if (!rooms) {
        return;
    }
    char topic[112];
    chb_core_rooms(v->id, rooms);
    publish_changed(topic_of("tele", t->slug, "STATE", topic), mqr_state(v, rooms), &t->state_sent, &t->state_hash);
    if (s.cfg.ha) {
        publish_changed(topic_of("tele", t->slug, "HASTATE", topic), mqr_ha_vacuum(v, rooms), &t->ha_sent,
                        &t->ha_hash);
    }
    free(rooms);
}

// ---- Home Assistant discovery ----------------------------------------------------------

static void publish_config(const char *topic, cJSON *config)
{
    if (config) {
        pub_json(topic, config, true);
    } else {
        pub(topic, "", true);
    }
}

static mqh_bridge_t ha_bridge(void)
{
    return (mqh_bridge_t){.id = chb_net_bridge_id(), .topic = s.bridge_dt, .page = s.page,
                          .version = esp_app_get_description()->version, .publish = publish_config};
}

// A button for each routine the robot takes part in.
static void publish_routines(tracked_t *t, const chb_vac_t *v)
{
    chb_scene_t *list = malloc(CHB_SCENES_MAX * sizeof(*list));
    char(*ids)[CHB_ID_LEN] = malloc(CHB_VACS_MAX * CHB_ID_LEN);
    if (list && ids) {
        const mqh_bridge_t b = ha_bridge();
        const int vacs = chb_core_vacs(ids), n = chb_core_scenes(list);
        uint8_t mine = 0;
        for (int i = 0; i < vacs; i++) {
            mine |= strcmp(ids[i], v->id) == 0 ? 1u << i : 0;
        }
        uint32_t now[CHB_SCENES_MAX];
        int n_now = 0;
        for (int i = 0; i < n; i++) {
            if (!(list[i].vacs & mine)) {
                continue;
            }
            if (s.cfg.ha) {
                mqh_routine(&b, v, &list[i]);
                now[n_now++] = list[i].id;
            } else {
                mqh_routine_clear(&b, v->slug, list[i].id);
            }
        }
        for (int i = 0; i < t->n_routines; i++) {
            bool kept = false;
            for (int k = 0; k < n_now; k++) {
                kept |= now[k] == t->routine[i];
            }
            if (!kept) {
                mqh_routine_clear(&b, v->slug, t->routine[i]);
            }
        }
        memcpy(t->routine, now, (size_t)n_now * sizeof(now[0]));
        t->n_routines = n_now;
    }
    free(ids);
    free(list);
}

static void publish_discovery(tracked_t *t, const chb_vac_t *v)
{
    t->seen |= mqh_seen(v);
    const uint32_t h = mqh_signature(v, t->seen);
    if (t->disc_sent && (!s.cfg.ha || t->disc_hash == h)) {
        return;
    }
    const mqh_bridge_t b = ha_bridge();
    if (s.cfg.ha) {
        mqh_robot(&b, v, t->seen);
    } else {
        mqh_robot_clear(&b, v->slug);
        char topic[112];
        pub(topic_of("tele", t->slug, "HASTATE", topic), "", true);
    }
    publish_routines(t, v);
    t->disc_sent = true;
    t->disc_hash = h;
}

// Everything of one robot that isn't what the broker has.
static void sync_vac(const char *id)
{
    chb_vac_t *v = malloc(sizeof(*v));
    if (v && chb_core_vac(id, v)) {
        tracked_t *t = track(v);
        if (t) {
            publish_lwt(t, v);
            publish_discovery(t, v);
            publish_state(t, v);
        }
    }
    free(v);
}

// What a robot leaves on the broker.
static void clear_vac(const tracked_t *t)
{
    // The entities first: they would complain about an empty state.
    const mqh_bridge_t b = ha_bridge();
    mqh_robot_clear(&b, t->slug);
    for (int i = 0; i < t->n_routines; i++) {
        mqh_routine_clear(&b, t->slug, t->routine[i]);
    }
    static const char *const LEAVES[] = {"LWT", "STATE", "HASTATE"};
    char topic[112];
    for (size_t i = 0; i < sizeof(LEAVES) / sizeof(LEAVES[0]); i++) {
        pub(topic_of("tele", t->slug, LEAVES[i], topic), "", true);
    }
}

static void sync_all(void)
{
    chb_vac_t *v = malloc(sizeof(*v));
    char(*ids)[CHB_ID_LEN] = malloc(CHB_VACS_MAX * CHB_ID_LEN);
    if (v && ids) {
        for (int i = 0; i < s.n_vacs;) {
            // One that was added again may have another topic part by now.
            if (chb_core_vac(s.vacs[i].id, v) && strcmp(v->slug, s.vacs[i].slug) == 0) {
                i++;
            } else {
                clear_vac(&s.vacs[i]);
                s.vacs[i] = s.vacs[--s.n_vacs];
            }
        }
        const int n = chb_core_vacs(ids);
        for (int i = 0; i < n; i++) {
            sync_vac(ids[i]);
        }
    }
    free(ids);
    free(v);
}

static void sync_routines(void)
{
    chb_vac_t *v = malloc(sizeof(*v));
    for (int i = 0; v && s.cfg.ha && i < s.n_vacs; i++) {
        if (chb_core_vac(s.vacs[i].id, v)) {
            publish_routines(&s.vacs[i], v);
        }
    }
    free(v);
}

static void publish_bridge_state(void)
{
    char topic[112], ids[CHB_VACS_MAX][CHB_ID_LEN];
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "UptimeSec", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddNumberToObject(o, "Heap", heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    cJSON_AddNumberToObject(o, "RSSI", chb_net_rssi());
    cJSON_AddNumberToObject(o, "Robots", chb_core_vacs(ids));
    pub_json(topic_of("tele", "", "STATE", topic), o, false);
}

// The broker has a new session: subscribe, and publish it all again.
static void on_connected(void)
{
    char filter[MQR_TOPIC_MAX + 16];
    snprintf(filter, sizeof(filter), "cmnd/%s/+", s.bridge_dt);
    esp_mqtt_client_subscribe(s.client, filter, 0);
    snprintf(filter, sizeof(filter), "cmnd/%s/+/+", s.bridge_dt);
    esp_mqtt_client_subscribe(s.client, filter, 0);
    for (int i = 0; i < s.n_vacs; i++) {
        tracked_t *t = &s.vacs[i];
        t->lwt_sent = t->disc_sent = t->state_sent = t->ha_sent = false;
    }
    char host[56];
    chb_net_hostname(host, sizeof(host));
    snprintf(s.page, sizeof(s.page), "http://%s", host);
    const mqh_bridge_t b = ha_bridge();
    if (s.cfg.ha) {
        mqh_bridge(&b); // before the robots, whose devices point at it
    } else {
        mqh_bridge_clear(&b);
    }
    publish_bridge_state();
    sync_all();
}

static void telemetry_due(void)
{
    publish_bridge_state();
    for (int i = 0; i < s.n_vacs; i++) {
        s.vacs[i].state_sent = false;
    }
    sync_all();
}

// The retained topics under the old name, when the device topic changes
// while connected. Changed while disconnected, they stay on the broker.
static void clear_renamed(void)
{
    for (int i = 0; i < s.n_vacs; i++) {
        clear_vac(&s.vacs[i]);
    }
    char topic[112];
    const mqh_bridge_t b = ha_bridge();
    mqh_bridge_clear(&b);
    pub(topic_of("tele", "", "LWT", topic), "", true);
    s.bridge_dt[0] = '\0'; // no "Offline" under the old name
}

// ---- Commands -----------------------------------------------------------------------

static bool post(const q_item_t *it, int wait_ms)
{
    return xQueueSend(s.q, it, pdMS_TO_TICKS(wait_ms)) == pdTRUE;
}

static void result(const char *slug, const char *cmd, const char *value, const char *error)
{
    char topic[112];
    cJSON *o = cJSON_CreateObject();
    if (error) {
        cJSON_AddStringToObject(o, "Command", "Error");
        cJSON_AddStringToObject(o, "Error", error);
        cJSON_AddStringToObject(o, "Input", cmd);
    } else {
        cJSON_AddStringToObject(o, cmd, value);
    }
    pub_json(topic_of("stat", slug, "RESULT", topic), o, false);
}

// The robot's own answer, however long it takes: 10 s for each way it
// tries. One after the other, so that they arrive in the order sent.
static void rpc_task(void *arg)
{
    (void)arg;
    for (;;) {
        rpc_t *r;
        xQueueReceive(s.rpc_q, &r, portMAX_DELAY);
        cJSON *out = NULL;
        const chb_rpc_t res = chb_core_rpc(r->id, r->method, r->params, &out);
        cJSON *o = cJSON_CreateObject();
        if (res == CHB_RPC_OK) {
            cJSON_AddStringToObject(o, "Rpc", r->method);
        } else {
            cJSON_AddStringToObject(o, "Command", "Error");
            cJSON_AddStringToObject(o, "Error", chb_rpc_name(res));
            cJSON_AddStringToObject(o, "Input", "Rpc");
            cJSON_AddStringToObject(o, "Method", r->method);
        }
        if (out) {
            cJSON_AddItemToObject(o, "Result", out);
        }
        answer_t *a = malloc(sizeof(*a));
        char *text = cJSON_PrintUnformatted(o);
        cJSON_Delete(o);
        if (a && text) {
            strlcpy(a->slug, r->slug, sizeof(a->slug));
            a->text = text;
        }
        if (!a || !text || !post(&(q_item_t){.type = Q_ANSWER, .p = a}, 1000)) {
            cJSON_free(text);
            free(a);
        }
        cJSON_free(r->params);
        free(r);
    }
}

static const char *do_rpc(const chb_vac_t *v, const char *payload)
{
    if (!s.rpc_q) {
        // Few need it, so it comes with the first request, and stays.
        s.rpc_q = xQueueCreate(4, sizeof(rpc_t *));
        if (s.rpc_q && xTaskCreate(rpc_task, "chb_mqtt_rpc", 5120, NULL, 3, NULL) != pdPASS) {
            vQueueDelete(s.rpc_q);
            s.rpc_q = NULL;
        }
    }
    rpc_t *r = s.rpc_q ? calloc(1, sizeof(*r)) : NULL;
    if (!r) {
        return "no_memory";
    }
    const char *bad = NULL;
    if (!mqr_rpc_parse(payload, r->method, sizeof(r->method), &r->params)) {
        bad = "bad_value";
    } else {
        strlcpy(r->id, v->id, sizeof(r->id));
        strlcpy(r->slug, v->slug, sizeof(r->slug));
        bad = xQueueSend(s.rpc_q, &r, 0) == pdTRUE ? NULL : "busy";
    }
    if (bad) {
        cJSON_free(r->params);
        free(r);
    }
    return bad;
}

static const char *do_action(const chb_vac_t *v, const char *name)
{
    const chb_do_t what = chb_do_from_name(name);
    return what == CHB_DOS ? "bad_value" : chb_core_do(v->id, what) ? NULL : "unsupported";
}

static const char *do_mode(const chb_vac_t *v, const char *name)
{
    const rr_mode_t mode = rr_mode_from_name(name);
    if (!rr_mode_has(&v->can, mode)) {
        return "bad_value";
    }
    return chb_core_set_mode(v->id, mode) ? NULL : "failed";
}

static const char *do_code(const chb_vac_t *v, mqr_kind_t kind, const char *name)
{
    const int code = mqr_code_from_name(kind, name);
    if (!mqr_takes_code(&v->can, kind, code)) {
        return "bad_value";
    }
    return chb_core_set_codes(v->id, kind == MQR_FAN ? code : -1, kind == MQR_WATER ? code : -1,
                              kind == MQR_ROUTE ? code : -1)
               ? NULL
               : "failed";
}

static const char *do_rooms(const chb_vac_t *v, const char *payload)
{
    if (!(v->can.caps & RR_CAP_ROOMS)) {
        return "unsupported";
    }
    chb_rooms_t *rooms = malloc(sizeof(*rooms));
    if (!rooms) {
        return "no_memory";
    }
    mqr_rooms_t want;
    chb_core_rooms(v->id, rooms);
    const char *bad = mqr_rooms_parse(payload, rooms, &want);
    free(rooms);
    return bad ? bad : chb_core_clean_rooms(v->id, want.id, want.n, want.repeat) ? NULL : "failed";
}

// The robot's bit in chb_scene_t.vacs, every bit for the bridge.
static uint8_t routine_bits(const chb_vac_t *v)
{
    char ids[CHB_VACS_MAX][CHB_ID_LEN];
    const int n = v ? chb_core_vacs(ids) : 0;
    uint8_t bits = v ? 0 : 0xff;
    for (int i = 0; i < n; i++) {
        bits |= strcmp(ids[i], v->id) == 0 ? 1u << i : 0;
    }
    return bits;
}

static const char *do_routine(const chb_vac_t *v, const char *payload)
{
    chb_scene_t *list = malloc(CHB_SCENES_MAX * sizeof(*list));
    if (!list) {
        return "no_memory";
    }
    const int i = mqr_routine_find(payload, list, chb_core_scenes(list), routine_bits(v));
    const char *bad = i < 0 ? "unknown_routine" : chb_core_scene_run(list[i].id) ? NULL : "failed";
    free(list);
    return bad;
}

// An empty payload to CleanRooms or Routine: what there is to choose from.
static void list_rooms(const chb_vac_t *v)
{
    chb_rooms_t *rooms = malloc(sizeof(*rooms));
    if (!rooms) {
        return;
    }
    chb_core_rooms(v->id, rooms);
    cJSON *o = cJSON_CreateObject(), *l = cJSON_AddObjectToObject(o, "Rooms");
    for (int i = 0; i < rooms->n; i++) {
        char id[8];
        snprintf(id, sizeof(id), "%u", rooms->room[i].id);
        cJSON_AddStringToObject(l, id, rooms->room[i].name);
    }
    free(rooms);
    char topic[112];
    pub_json(topic_of("stat", v->slug, "RESULT", topic), o, false);
}

static void list_routines(const chb_vac_t *v)
{
    chb_scene_t *list = malloc(CHB_SCENES_MAX * sizeof(*list));
    if (!list) {
        return;
    }
    const int n = chb_core_scenes(list);
    const uint8_t bits = routine_bits(v);
    cJSON *o = cJSON_CreateObject(), *l = cJSON_AddObjectToObject(o, "Routines");
    for (int i = 0; i < n; i++) {
        if (list[i].vacs & bits) {
            char id[12];
            snprintf(id, sizeof(id), "%lu", (unsigned long)list[i].id);
            cJSON_AddStringToObject(l, id, list[i].name);
        }
    }
    free(list);
    char topic[112];
    pub_json(topic_of("stat", v ? v->slug : "", "RESULT", topic), o, false);
}

// `v` is NULL for the bridge itself.
static void run_command(const command_t *c, const chb_vac_t *v)
{
    const char *cmd = c->cmd, *payload = c->payload, *bad;
    char name[MQR_NAME_LEN];
    mqr_lower(name, sizeof(name), payload);
    const bool routine = strcasecmp(cmd, "Routine") == 0;
    if (c->too_long) {
        bad = "too_long";
    } else if (!payload[0]) {
        // Clearing a retained command arrives like this too: never act.
        if (routine) {
            list_routines(v);
        } else if (!v) {
            publish_bridge_state();
        } else if (strcasecmp(cmd, "CleanRooms") == 0) {
            list_rooms(v);
        } else {
            tracked_t *t = track(v);
            if (t) {
                t->state_sent = false;
                publish_state(t, v);
            }
        }
        return;
    } else if (routine) {
        bad = do_routine(v, payload); // through the cloud, whether the robot answers here or not
    } else if (!v) {
        bad = "unknown_command";
    } else if (strcasecmp(cmd, "Rpc") == 0) {
        bad = do_rpc(v, payload);
        if (!bad) {
            return; // the answer is the result
        }
    } else {
        const bool action = !strcasecmp(cmd, "Action"), mode = !strcasecmp(cmd, "Mode");
        const bool fan = !strcasecmp(cmd, "Fan"), water = !strcasecmp(cmd, "Water"), route = !strcasecmp(cmd, "Route");
        const bool rooms = !strcasecmp(cmd, "CleanRooms");
        if (!action && !mode && !fan && !water && !route && !rooms) {
            bad = "unknown_command";
        } else if (v->st.phase == RR_OFFLINE) {
            bad = "offline";
        } else {
            bad = action  ? do_action(v, name)
                  : mode  ? do_mode(v, name)
                  : rooms ? do_rooms(v, payload)
                          : do_code(v, fan ? MQR_FAN : water ? MQR_WATER : MQR_ROUTE, name);
        }
    }
    if (bad) {
        ESP_LOGW(TAG, "%s: %s refused (%s)", v ? v->slug : "Bridge", cmd, bad);
    }
    result(v ? v->slug : "", cmd, payload, bad);
}

static void on_command(const command_t *c)
{
    if (!c->slug[0]) {
        run_command(c, NULL);
        return;
    }
    chb_vac_t *v = malloc(sizeof(*v));
    if (v && chb_core_vac_by_slug(c->slug, v)) {
        run_command(c, v);
    }
    free(v);
}

// From the client's task: a copy for the MQTT task, which runs it.
static void take_command(const esp_mqtt_event_handle_t ev)
{
    // One the broker kept comes again with every connection, long after it
    // was meant. Of a message longer than the buffer, the first piece says so.
    if (ev->retain || ev->current_data_offset || ev->topic_len > 120) {
        return;
    }
    char topic[128], slug[MQR_SLUG_LEN];
    const char *cmd;
    memcpy(topic, ev->topic, (size_t)ev->topic_len);
    topic[ev->topic_len] = '\0';
    if (!mqr_split_cmnd(topic, s.bridge_dt, slug, sizeof(slug), &cmd)) {
        return;
    }
    const bool too_long = ev->total_data_len > PAYLOAD_MAX || ev->data_len != ev->total_data_len;
    const size_t len = too_long ? 0 : (size_t)ev->data_len;
    command_t *c = calloc(1, sizeof(*c) + len + 1);
    if (c) {
        strlcpy(c->slug, slug, sizeof(c->slug));
        strlcpy(c->cmd, cmd, sizeof(c->cmd));
        c->too_long = too_long;
        memcpy(c->payload, ev->data, len);
        if (post(&(q_item_t){.type = Q_COMMAND, .p = c}, 0)) {
            return;
        }
    }
    free(c);
    ESP_LOGW(TAG, "A command was dropped: too many at once");
}

// ---- Connection ------------------------------------------------------------------------

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    esp_mqtt_event_handle_t ev = data;
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED: {
        ESP_LOGI(TAG, "Connected to %s:%d", s.cfg.host, s.cfg.port);
        set_state(CHB_MQTT_CONNECTED, NULL);
        char topic[MQR_TOPIC_MAX + 16];
        snprintf(topic, sizeof(topic), "tele/%s/LWT", s.bridge_dt);
        esp_mqtt_client_publish(s.client, topic, "Online", 0, 1, 1);
        s.fresh = true;
        post(&(q_item_t){.type = Q_WAKE}, 0);
        break;
    }
    case MQTT_EVENT_DISCONNECTED:
        if (s.state == CHB_MQTT_CONNECTED) {
            ESP_LOGW(TAG, "Disconnected");
        }
        if (s.state != CHB_MQTT_ERROR) {
            set_state(CHB_MQTT_CONNECTING, NULL);
        }
        break;
    case MQTT_EVENT_ERROR: {
        const char *code = "unreachable";
        if (ev->error_handle) {
            if (ev->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED) {
                code = ev->error_handle->connect_return_code == MQTT_CONNECTION_REFUSE_BAD_USERNAME ||
                               ev->error_handle->connect_return_code == MQTT_CONNECTION_REFUSE_NOT_AUTHORIZED
                           ? "auth"
                           : "refused";
            } else if (ev->error_handle->esp_tls_last_esp_err == ESP_ERR_ESP_TLS_CANNOT_RESOLVE_HOSTNAME) {
                code = "dns";
            } else if (ev->error_handle->esp_tls_stack_err || ev->error_handle->esp_tls_cert_verify_flags) {
                code = "tls";
            }
        }
        if (strcmp(s.error, code) != 0) {
            ESP_LOGW(TAG, "Connection to %s:%d failed: %s", s.cfg.host, s.cfg.port, code);
        }
        set_state(CHB_MQTT_ERROR, code);
        break;
    }
    case MQTT_EVENT_BEFORE_CONNECT:
        s_tried_s = (uint32_t)(esp_timer_get_time() / 1000000);
        break;
    case MQTT_EVENT_DATA:
        take_command(ev);
        break;
    default:
        break;
    }
}

static void stop_client(void)
{
    if (s.client) {
        char topic[MQR_TOPIC_MAX + 16];
        snprintf(topic, sizeof(topic), "tele/%s/LWT", s.bridge_dt);
        if (s.state == CHB_MQTT_CONNECTED) {
            if (s.bridge_dt[0]) {
                esp_mqtt_client_publish(s.client, topic, "Offline", 0, 1, 1);
            }
            // Wait, up to 3 s, for the broker to acknowledge what was sent.
            // Closing with its replies unread resets the connection: what
            // is still unsent is lost and the broker fires the last will.
            for (int i = 0; i < 60 && esp_mqtt_client_get_outbox_size(s.client) > 0; i++) {
                vTaskDelay(pdMS_TO_TICKS(50));
            }
        }
        esp_mqtt_client_stop(s.client);
        esp_mqtt_client_destroy(s.client);
        s.client = NULL;
    }
    if (s.tls_slot) {
        chb_tls_release();
        s.tls_slot = false;
    }
    s.n_vacs = 0;
    s.retry_ms = 0;
    set_state(CHB_MQTT_OFF, NULL);
}

// The client or its task didn't fit in memory: give back what it held and
// try again later.
static void start_failed(void)
{
    if (s.client) {
        esp_mqtt_client_destroy(s.client);
        s.client = NULL;
    }
    if (s.tls_slot) {
        // No client holds it, and nothing would give it back.
        chb_tls_release();
        s.tls_slot = false;
    }
    if (strcmp(s.error, "no_memory") != 0) {
        ESP_LOGW(TAG, "Not enough memory for the MQTT client; it tries again in 30 s");
    }
    set_state(CHB_MQTT_ERROR, "no_memory");
    s.retry_ms = esp_timer_get_time() / 1000 + 30000;
}

static void start_client(void)
{
    load_cfg(&s.cfg);
    strlcpy(s.bridge_dt, s.cfg.topic, sizeof(s.bridge_dt));
    if (!s.cfg.enabled || !s.cfg.host[0]) {
        free(s.vacs);
        s.vacs = NULL;
        return;
    }
    if (!s.vacs) {
        s.vacs = calloc(CHB_VACS_MAX, sizeof(*s.vacs));
        if (!s.vacs) {
            start_failed();
            return;
        }
    }
    if (s.cfg.tls) {
        // Kept for as long as the client runs, connected or not.
        s.tls_slot = chb_tls_acquire(10000);
        if (!s.tls_slot) {
            // Requests to the cloud and an update hold every session; try
            // again shortly rather than give up.
            if (strcmp(s.error, "tls") != 0) {
                ESP_LOGW(TAG, "No TLS session free; MQTT tries again in 30 s");
            }
            set_state(CHB_MQTT_ERROR, "tls");
            s.retry_ms = esp_timer_get_time() / 1000 + 30000;
            return;
        }
    }
    char lwt[MQR_TOPIC_MAX + 16];
    snprintf(lwt, sizeof(lwt), "tele/%s/LWT", s.bridge_dt);
    esp_mqtt_client_config_t cfg = {
        .broker.address.hostname = s.cfg.host,
        .broker.address.port = (uint32_t)s.cfg.port,
        .broker.address.transport = s.cfg.tls ? MQTT_TRANSPORT_OVER_SSL : MQTT_TRANSPORT_OVER_TCP,
        .credentials.client_id = s.bridge_dt,
        .credentials.username = s.cfg.user[0] ? s.cfg.user : NULL,
        .credentials.authentication.password = s.cfg.pass[0] ? s.cfg.pass : NULL,
        .session.last_will.topic = lwt,
        .session.last_will.msg = "Offline",
        .session.last_will.qos = 1,
        .session.last_will.retain = true,
        .session.keepalive = 60,
        .network.reconnect_timeout_ms = 10000,
        .buffer.size = 2048,
        .buffer.out_size = 2048,
        .task.stack_size = 6144,
    };
    if (s.cfg.tls) {
        // A broker with a self-signed certificate is checked against the CA
        // from the build options; any other against the public CAs.
        if (CHB_CFG_MQTT_CA_PEM) {
            cfg.broker.verification.certificate = CHB_CFG_MQTT_CA_PEM;
        } else {
            cfg.broker.verification.crt_bundle_attach = esp_crt_bundle_attach;
        }
    }
    s.client = esp_mqtt_client_init(&cfg);
    if (!s.client) {
        start_failed();
        return;
    }
    // A line or two for every try, every ten seconds while the broker is
    // away, would push the rest out of the log; on_event says it once.
    esp_log_level_set("mqtt_client", ESP_LOG_NONE);
    esp_log_level_set("transport_base", ESP_LOG_NONE);
    s_tried_s = (uint32_t)(esp_timer_get_time() / 1000000);
    esp_mqtt_client_register_event(s.client, MQTT_EVENT_ANY, on_event, NULL);
    set_state(CHB_MQTT_CONNECTING, NULL);
    ESP_LOGI(TAG, "Connecting to %s:%d%s", s.cfg.host, s.cfg.port, s.cfg.tls ? " (TLS)" : "");
    if (esp_mqtt_client_start(s.client) != ESP_OK) {
        start_failed();
    }
}

// ---- The task ---------------------------------------------------------------------------

static void restart_client(void)
{
    char next[MQR_TOPIC_MAX + 1];
    chb_mqtt_topic(next, sizeof(next));
    if (connected() && strcmp(next, s.bridge_dt) != 0) {
        clear_renamed();
    }
    stop_client();
    start_client();
}

static void take(const q_item_t *it)
{
    const bool on = connected();
    switch (it->type) {
    case Q_VAC:
        if (on) {
            sync_vac(it->id);
        }
        break;
    case Q_VACS:
        if (on) {
            sync_all();
        }
        break;
    case Q_ROUTINES:
        if (on) {
            sync_routines();
        }
        break;
    case Q_REFUSED: {
        chb_vac_t *v = on ? calloc(1, sizeof(*v)) : NULL;
        // A routine the cloud refused has no robot: the bridge says so.
        if (v && (!it->id[0] || chb_core_vac(it->id, v))) {
            result(v->slug, it->text, NULL, "refused");
        }
        free(v);
        break;
    }
    case Q_COMMAND:
        if (on) {
            on_command(it->p);
        }
        free(it->p);
        break;
    case Q_ANSWER: {
        answer_t *a = it->p;
        char topic[112];
        pub(topic_of("stat", a->slug, "RESULT", topic), a->text, false);
        cJSON_free(a->text);
        free(a);
        break;
    }
    default:
        break;
    }
}

static void mqtt_task(void *arg)
{
    (void)arg;
    start_client();
    while (true) {
        q_item_t it;
        int64_t now = esp_timer_get_time() / 1000;
        // Disconnected or off, only the queue and the timer below wake it.
        int64_t wait = s.state != CHB_MQTT_CONNECTED ? 60000 : s.next_tele_ms > now ? s.next_tele_ms - now : 0;
        if (s.retry_ms && s.retry_ms - now < wait) {
            wait = s.retry_ms > now ? s.retry_ms - now : 0;
        }
        if (xQueueReceive(s.q, &it, pdMS_TO_TICKS(wait > 60000 ? 60000 : wait)) == pdTRUE) {
            take(&it);
        }
        if (s.reconfig) {
            s.reconfig = false;
            restart_client();
        }
        if (s.fresh && connected()) {
            s.fresh = false;
            on_connected();
            s.next_tele_ms = esp_timer_get_time() / 1000 + TELE_MS(s.cfg.tele_s);
        }
        now = esp_timer_get_time() / 1000;
        if (s.retry_ms && now >= s.retry_ms) {
            s.retry_ms = 0;
            start_client();
        }
        if (s.client && s.state != CHB_MQTT_CONNECTED && (uint32_t)(now / 1000) - s_tried_s > TRIES_STOPPED_S) {
            // The client ends its task without a word when it finds no
            // memory for a new connection: start another.
            ESP_LOGW(TAG, "The MQTT client stopped trying; it is started again");
            stop_client();
            start_client();
        }
        if (s.state == CHB_MQTT_CONNECTED && now >= s.next_tele_ms) {
            s.next_tele_ms = now + TELE_MS(s.cfg.tele_s);
            telemetry_due();
        }
    }
}

// From the core's task.
static void on_core(chb_event_t ev, const char *id, const char *text, void *ctx)
{
    (void)ctx;
    q_item_t it = {0};
    switch (ev) {
    case CHB_EV_INFO:
    case CHB_EV_STATE:
    case CHB_EV_ROOMS:
        it.type = Q_VAC;
        break;
    case CHB_EV_LIST:
        it.type = Q_VACS;
        break;
    case CHB_EV_SCENES:
        it.type = Q_ROUTINES;
        break;
    case CHB_EV_REFUSED:
        it.type = Q_REFUSED;
        break;
    default:
        return;
    }
    if (s.q && s.state == CHB_MQTT_CONNECTED) {
        strlcpy(it.id, id, sizeof(it.id));
        strlcpy(it.text, text, sizeof(it.text));
        post(&it, 0); // one that is lost goes out with the next telemetry
    }
}

static esp_err_t start_task(void)
{
    if (s.task) {
        return ESP_OK;
    }
    // Room for a payload nested as deep as cJSON takes, and for TLS.
    if (xTaskCreate(mqtt_task, "chb_mqtt", 8192, NULL, 3, &s.task) != pdPASS) {
        s.task = NULL;
        ESP_LOGE(TAG, "No memory for the MQTT task");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t chb_mqtt_start(void)
{
    if (s.q) {
        return ESP_OK;
    }
    s.q = xQueueCreate(24, sizeof(q_item_t));
    if (!s.q) {
        return ESP_ERR_NO_MEM;
    }
    chb_core_subscribe(on_core, NULL);
    // A bridge that doesn't use MQTT has no task for it.
    cfg_t *c = malloc(sizeof(*c));
    if (!c) {
        return ESP_ERR_NO_MEM;
    }
    load_cfg(c);
    bool enabled = c->enabled;
    free(c);
    return enabled ? start_task() : ESP_OK;
}
