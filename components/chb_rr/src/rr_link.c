// SPDX-License-Identifier: GPL-3.0-or-later

#include "rr_link.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>

#include "chb_tls.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_vfs_eventfd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "mqtt_client.h"
#include "sdkconfig.h"

static const char *TAG = "robots";

#define STACK 8192
#define CONNECT_MS 5000
#define HELLO_MS 3000       // for an answer to the L01 hello
#define LOCAL_MS 8000       // for an answer over the home network
#define CLOUD_MS 10000
#define MAP_MS 20000
#define WAIT_MS 4000        // for a connection on its way
#define PING_MS 30000       // L01 robots hang up after 60 s of silence
#define RETRY_MIN_S 5
#define RETRY_MAX_S 60
#define ASK_MIN_MS 60000    // between asking the cloud for an address
#define ASK_MAX_MS (15 * 60000)
#define FRAME_MAX (64 * 1024 + 32)
#define CLOUD_DATA_MAX (512 * 1024)

// ---- What other tasks ask for -------------------------------------------

typedef enum { M_CALL, M_ACCOUNT, M_ROBOT, M_NETWORK, M_CLOUD_DATA, M_CLOUD_UP, M_CLOUD_DOWN, M_CLOUD_REFUSED } msg_type_t;

typedef struct call {
    struct call *next;
    int slot;
    unsigned flags;
    char *method, *params;
    rr_answer_cb cb;
    void *ctx;
    uint32_t id;
    enum { C_WAITING, C_LOCAL, C_CLOUD, C_LOST } way; // lost: its connection closed
    int64_t until;
    uint8_t nonce[16];
} call_t;

typedef struct msg {
    struct msg *next;
    msg_type_t type;
    call_t *call;
    rr_rriot_t *account;
    int slot;
    char duid[40];
    char key[36];
    char ip[16];
    uint8_t *data;
    size_t len;
    esp_mqtt_client_handle_t client; // whose event it is
} msg_t;

// ---- State, only touched by the task, but for the flags ---------------------

typedef struct {
    char duid[40]; // "" for an empty slot
    char ip[16];
    rr_keys_t keys;
    int fd;
    enum { L_OFF, L_CONNECTING, L_HELLO, L_READY } st;
    rr_version_t version;
    bool only_v1;     // it ignored the last hello: not asked again this time
    int64_t until;    // the end of a step; for L_OFF, when to try again
    int retry_s;
    int misses;       // requests in a row without an answer
    int64_t ping_at;
    int64_t ask_at;   // when to ask the cloud for its address
    int64_t ask_ms;
    uint8_t *rx;
    size_t rx_len, rx_cap;
    rr_map_parts_t *parts; // two of them: maps for other programs of the account come in between
    volatile bool ready;
} robot_t;

static robot_t s_robot[RR_ROBOTS_MAX];
static call_t *s_calls;
static rr_link_events_t s_ev;
static void *s_ctx;
static TaskHandle_t s_task;
static int s_wake = -1;
static SemaphoreHandle_t s_lock; // the message list
static msg_t *s_first, **s_last = &s_first;

static rr_rriot_t *s_account;
static char s_user[9], s_password[17], s_endpoint[9], s_client_id[24], s_uri[112];
static esp_mqtt_client_handle_t s_mqtt;
static bool s_tls;
static volatile bool s_cloud;
static int s_announce = -1;
static uint32_t s_seq = 1, s_next_id;
static bool s_flush;          // calls wait for another way
static int64_t s_net_at;      // when the network came up

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static uint32_t unix_time(void)
{
    return (uint32_t)time(NULL);
}

// Every frame carries the time, and its key is made from it: the clock
// comes first, unless no time server answers.
static bool clock_ready(void)
{
    return s_net_at && (unix_time() > 1750000000 || now_ms() > s_net_at + 30000);
}

static uint32_t nonce32(void)
{
    return RR_NONCE_MIN + esp_random() % (RR_NONCE_MAX - RR_NONCE_MIN + 1);
}

static bool post(msg_t *m)
{
    if (!m) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    m->next = NULL;
    *s_last = m;
    s_last = &m->next;
    xSemaphoreGive(s_lock);
    uint64_t one = 1;
    write(s_wake, &one, sizeof(one));
    return true;
}

static msg_t *new_msg(msg_type_t type)
{
    msg_t *m = calloc(1, sizeof(*m));
    if (m) {
        m->type = type;
    }
    return m;
}

// ---- Calls ---------------------------------------------------------------------

static void call_free(call_t *c)
{
    free(c->method);
    free(c->params);
    free(c);
}

static void unlink_call(call_t *c)
{
    for (call_t **p = &s_calls; *p; p = &(*p)->next) {
        if (*p == c) {
            *p = c->next;
            return;
        }
    }
}

// Ends a call: takes it off the list, tells who asked, frees everything.
static void finish(call_t *c, rr_result_t result, cJSON *json, uint8_t *map, size_t map_len)
{
    unlink_call(c);
    rr_answer_t a = {.result = result, .json = json, .map = map, .map_len = map_len, .local = c->way == C_LOCAL};
    c->cb(c->ctx, &a);
    cJSON_Delete(a.json);
    free(a.map);
    call_free(c);
}

static call_t *find_call(int slot, uint32_t id, uint32_t mask)
{
    for (call_t *c = s_calls; c; c = c->next) {
        if (c->slot == slot && c->way != C_WAITING && (c->id & mask) == (id & mask)) {
            return c;
        }
    }
    return NULL;
}

static uint32_t next_id(void)
{
    if (s_next_id < RR_NONCE_MIN || s_next_id >= RR_NONCE_MAX) {
        s_next_id = s_next_id ? RR_NONCE_MIN : nonce32();
    }
    return s_next_id++;
}

static void robot_close(int slot, const char *why);

static bool send_all(int fd, const uint8_t *p, size_t len)
{
    const int64_t until = now_ms() + 1000;
    while (len) {
        ssize_t n = send(fd, p, len, MSG_DONTWAIT);
        if (n > 0) {
            p += n;
            len -= (size_t)n;
        } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
            return false;
        } else if (now_ms() > until) {
            return false;
        } else {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
    return true;
}

static bool send_header(robot_t *r, uint16_t protocol, uint32_t seq, uint32_t random)
{
    uint8_t buf[4 + RR_HEADER_LEN] = {0, 0, 0, RR_HEADER_LEN};
    rr_header_build(buf + 4, RR_L01, protocol, seq, random, unix_time());
    return send_all(r->fd, buf, sizeof(buf));
}

static bool send_local(call_t *c)
{
    robot_t *r = &s_robot[c->slot];
    char *json = rr_request_json(c->id, c->method, c->params, unix_time(), NULL, NULL);
    size_t len = 0;
    uint8_t *frame = json ? rr_frame_build(r->version, &r->keys, RR_LOCAL, s_seq++, nonce32(), unix_time(), json,
                                           strlen(json), true, &len)
                          : NULL;
    cJSON_free(json);
    bool ok = frame && send_all(r->fd, frame, len);
    free(frame);
    return ok;
}

static bool send_cloud(call_t *c)
{
    robot_t *r = &s_robot[c->slot];
    const bool map = c->flags & RR_CALL_MAP;
    if (map) {
        esp_fill_random(c->nonce, sizeof(c->nonce));
    }
    char *json = rr_request_json(c->id, c->method, c->params, unix_time(), map ? s_endpoint : NULL, c->nonce);
    size_t len = 0;
    uint8_t *frame = json ? rr_frame_build(RR_V1, &r->keys, RR_CLOUD_REQUEST, s_seq++, nonce32(), unix_time(), json,
                                           strlen(json), false, &len)
                          : NULL;
    cJSON_free(json);
    char topic[128];
    snprintf(topic, sizeof(topic), "rr/m/i/%s/%s/%s", s_account->u, s_user, r->duid);
    // QoS 0: a command that couldn't go out must not go out minutes later.
    bool ok = frame && esp_mqtt_client_enqueue(s_mqtt, topic, (const char *)frame, (int)len, 0, 0, true) >= 0;
    free(frame);
    return ok;
}

// Sends a call the best way there is now, or leaves it waiting for one.
static void dispatch(call_t *c)
{
    robot_t *r = &s_robot[c->slot];
    if (!r->duid[0]) {
        finish(c, RR_NO_LINK, NULL, NULL, 0);
        return;
    }
    const bool cloud_only = c->flags & (RR_CALL_MAP | RR_CALL_CLOUD) || (c->flags & RR_CALL_CLOUD_FIRST && s_cloud);
    c->id = next_id();
    if (!cloud_only && r->st == L_READY) {
        c->way = C_LOCAL;
        c->until = now_ms() + LOCAL_MS;
        if (send_local(c)) {
            return;
        }
        c->way = C_WAITING;
        robot_close(c->slot, "it no longer takes requests");
    }
    if (s_cloud) {
        c->way = C_CLOUD;
        c->until = now_ms() + (c->flags & RR_CALL_MAP ? MAP_MS : CLOUD_MS);
        if (!send_cloud(c)) {
            finish(c, RR_NO_MEMORY, NULL, NULL, 0);
        }
        return;
    }
    c->way = C_WAITING;
    if (!c->until) {
        c->until = now_ms() + WAIT_MS;
    }
}

static void flush_waiting(void)
{
    for (call_t *c = s_calls, *next; c; c = next) {
        next = c->next;
        if (c->way == C_WAITING && (s_cloud || s_robot[c->slot].st == L_READY)) {
            dispatch(c);
        }
    }
}

static void check_calls(void)
{
    const int64_t now = now_ms();
    for (call_t *c = s_calls, *next; c; c = next) {
        next = c->next;
        if (now < c->until) {
            continue;
        }
        if (c->way != C_LOCAL) {
            finish(c, c->way == C_WAITING ? RR_NO_LINK : RR_TIMEOUT, NULL, NULL, 0);
            continue;
        }
        const int slot = c->slot;
        const bool again = !(c->flags & RR_CALL_ONCE) && s_cloud;
        if (again) {
            c->flags |= RR_CALL_CLOUD;
            dispatch(c);
        } else {
            finish(c, RR_TIMEOUT, NULL, NULL, 0);
        }
        if (++s_robot[slot].misses >= 2) {
            robot_close(slot, "it stopped answering");
        }
    }
}

static bool says(const cJSON *j, const char *text)
{
    const cJSON *s = cJSON_IsArray(j) && cJSON_GetArraySize(j) == 1 ? j->child : j;
    return cJSON_IsString(s) && strcmp(s->valuestring, text) == 0;
}

static void on_reply(int slot, const char *json)
{
    rr_reply_t r;
    if (!rr_reply_parse(json, &r)) {
        return;
    }
    if (r.dps) {
        s_ev.said(s_ctx, slot, r.dps);
    }
    call_t *c = r.id >= 0 ? find_call(slot, (uint32_t)r.id, UINT32_MAX) : NULL;
    if (c) {
        if (r.error) {
            finish(c, RR_REFUSED, r.error, NULL, 0);
            r.error = NULL;
        } else if (says(r.result, "unknown_method")) {
            finish(c, RR_UNKNOWN, NULL, NULL, 0);
        } else if (!(c->flags & RR_CALL_MAP)) {
            finish(c, RR_OK, r.result, NULL, 0);
            r.result = NULL;
        } else if (!says(r.result, "ok")) { // "ok": the map follows
            finish(c, RR_REFUSED, r.result, NULL, 0);
            r.result = NULL;
        }
    }
    rr_reply_free(&r);
}

// ---- The home network ------------------------------------------------------------------

static void robot_close(int slot, const char *why)
{
    robot_t *r = &s_robot[slot];
    if (r->fd >= 0) {
        close(r->fd);
        r->fd = -1;
    }
    const bool was = r->st == L_READY;
    r->st = L_OFF;
    r->ready = false;
    r->misses = 0;
    free(r->rx);
    r->rx = NULL;
    r->rx_len = r->rx_cap = 0;
    r->retry_s = r->retry_s ? r->retry_s * 2 : RETRY_MIN_S;
    if (r->retry_s > RETRY_MAX_S) {
        r->retry_s = RETRY_MAX_S;
    }
    r->until = now_ms() + r->retry_s * 1000;
    if (was) {
        ESP_LOGW(TAG, "%s: connection closed: %s", r->ip, why);
        s_ev.link(s_ctx, slot, false);
    }
    // What it was asked and hasn't answered goes another way. Callers may be
    // walking the list, so nothing leaves it here.
    for (call_t *c = s_calls; c; c = c->next) {
        if (c->slot == slot && c->way == C_LOCAL) {
            const bool once = c->flags & RR_CALL_ONCE;
            c->way = once ? C_LOST : C_WAITING;
            c->until = once ? 0 : now_ms() + WAIT_MS;
        }
    }
    s_flush = true;
}

static void robot_ready(int slot, rr_version_t version)
{
    robot_t *r = &s_robot[slot];
    r->st = L_READY;
    r->version = version;
    r->ready = true;
    r->misses = 0;
    r->ping_at = now_ms() + PING_MS;
    ESP_LOGI(TAG, "%s: connected (protocol %s)", r->ip, version == RR_L01 ? "L01" : "1.0");
    s_ev.link(s_ctx, slot, true);
    flush_waiting();
}

static void robot_connect(int slot)
{
    robot_t *r = &s_robot[slot];
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(RR_LOCAL_PORT)};
    if (inet_pton(AF_INET, r->ip, &to.sin_addr) != 1) {
        return;
    }
    r->fd = socket(AF_INET, SOCK_STREAM, 0);
    if (r->fd < 0) {
        r->until = now_ms() + RETRY_MIN_S * 1000;
        return;
    }
    fcntl(r->fd, F_SETFL, fcntl(r->fd, F_GETFL, 0) | O_NONBLOCK);
    int yes = 1;
    setsockopt(r->fd, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes));
    r->st = L_CONNECTING;
    r->until = now_ms() + CONNECT_MS;
    if (connect(r->fd, (struct sockaddr *)&to, sizeof(to)) != 0 && errno != EINPROGRESS) {
        robot_close(slot, "no connection");
    }
}

static void robot_connected(int slot)
{
    robot_t *r = &s_robot[slot];
    int err = 0;
    socklen_t len = sizeof(err);
    if (getsockopt(r->fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0 || err) {
        robot_close(slot, "no connection");
        return;
    }
    if (r->only_v1) {
        r->only_v1 = false; // asked again at the next connection
        robot_ready(slot, RR_V1);
        return;
    }
    // Robots the cloud says speak 1.0 may take only L01 here. One that
    // speaks 1.0 ignores this hello.
    r->keys.connect_nonce = nonce32();
    r->st = L_HELLO;
    r->until = now_ms() + HELLO_MS;
    if (!send_header(r, RR_HELLO, 1, r->keys.connect_nonce)) {
        robot_close(slot, "no connection");
    }
}

static void on_frame(int slot, const uint8_t *data, size_t len)
{
    robot_t *r = &s_robot[slot];
    rr_frame_t f;
    if (!rr_frame_parse(data, len, &f)) {
        ESP_LOGD(TAG, "%s: an unreadable frame of %u bytes", r->ip, (unsigned)len);
        return;
    }
    r->misses = 0;
    if (!f.payload) {
        if (f.protocol == RR_HELLO_REPLY && f.version == RR_L01 && r->st == L_HELLO) {
            r->keys.ack_nonce = f.random;
            robot_ready(slot, RR_L01);
        }
        return;
    }
    if (r->st == L_HELLO && f.version == RR_V1) {
        robot_ready(slot, RR_V1);
    }
    size_t n = 0;
    char *json = (char *)rr_frame_open(&f, &r->keys, &n);
    if (json && f.protocol == RR_LOCAL) {
        // Only now is the key the right one: with another, a robot takes the
        // connection and ends it at the first request.
        r->retry_s = 0;
        on_reply(slot, json);
    }
    free(json);
}

static void robot_read(int slot)
{
    robot_t *r = &s_robot[slot];
    static uint8_t buf[2048];
    ssize_t n = recv(r->fd, buf, sizeof(buf), MSG_DONTWAIT);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        return;
    }
    if (n <= 0) {
        if (r->st == L_HELLO) {
            r->only_v1 = true; // it hung up on the hello
        }
        robot_close(slot, "the robot hung up");
        return;
    }
    if (r->rx_len + (size_t)n > r->rx_cap) {
        size_t cap = r->rx_len + (size_t)n + 2048;
        uint8_t *p = realloc(r->rx, cap);
        if (!p) {
            robot_close(slot, "not enough memory");
            return;
        }
        r->rx = p;
        r->rx_cap = cap;
    }
    memcpy(r->rx + r->rx_len, buf, (size_t)n);
    r->rx_len += (size_t)n;
    size_t at = 0;
    while (r->rx_len - at >= 4) {
        const uint8_t *p = r->rx + at;
        const size_t len = (size_t)p[0] << 24 | (size_t)p[1] << 16 | (size_t)p[2] << 8 | p[3];
        if (len > FRAME_MAX) {
            robot_close(slot, "it sent something unreadable");
            return;
        }
        if (r->rx_len - at < 4 + len) {
            break;
        }
        on_frame(slot, p + 4, len);
        if (r->fd < 0 || !r->rx) {
            return; // closed on the way
        }
        at += 4 + len;
    }
    r->rx_len -= at;
    if (r->rx_len) {
        memmove(r->rx, r->rx + at, r->rx_len);
    } else if (r->rx_cap > 8192) {
        free(r->rx);
        r->rx = NULL;
        r->rx_cap = 0;
    }
}

static void robot_address(int slot, const char *ip, const cJSON *info)
{
    robot_t *r = &s_robot[slot];
    struct in_addr a;
    if (inet_pton(AF_INET, ip, &a) != 1 || !a.s_addr) {
        return;
    }
    const bool moved = strcmp(r->ip, ip) != 0;
    if (moved) {
        strlcpy(r->ip, ip, sizeof(r->ip));
        if (r->st != L_OFF) {
            robot_close(slot, "it has a new address");
        }
        r->retry_s = 0;
        r->until = 0;
    }
    if (moved || info) {
        s_ev.address(s_ctx, slot, r->ip, info);
    }
}

static void on_network_info(void *ctx, rr_answer_t *a)
{
    const int slot = (int)(intptr_t)ctx;
    const cJSON *o = cJSON_IsArray(a->json) ? a->json->child : a->json;
    const cJSON *ip = cJSON_GetObjectItemCaseSensitive(o, "ip");
    if (a->result == RR_OK && cJSON_IsString(ip) && s_robot[slot].duid[0]) {
        robot_address(slot, ip->valuestring, o);
    }
}

static void announce_open(void)
{
    s_announce = socket(AF_INET, SOCK_DGRAM, 0);
    if (s_announce < 0) {
        return;
    }
    int yes = 1;
    setsockopt(s_announce, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in at = {.sin_family = AF_INET, .sin_port = htons(RR_ANNOUNCE_PORT)};
    if (bind(s_announce, (struct sockaddr *)&at, sizeof(at)) != 0) {
        close(s_announce);
        s_announce = -1;
    }
}

static void announce_read(void)
{
    uint8_t buf[600];
    char duid[40], ip[16];
    ssize_t n = recv(s_announce, buf, sizeof(buf), MSG_DONTWAIT);
    if (n <= 0 || !rr_announce_parse(buf, (size_t)n, duid, sizeof(duid), ip, sizeof(ip))) {
        return;
    }
    for (int i = 0; i < RR_ROBOTS_MAX; i++) {
        robot_t *r = &s_robot[i];
        // Anyone at home can send one: a robot that is connected stays
        // where it is, and only the holder of its key gets further.
        if (strcmp(r->duid, duid) == 0 && r->st == L_OFF) {
            robot_address(i, ip, NULL);
        }
    }
}

static void robot_tick(int slot, int64_t now)
{
    robot_t *r = &s_robot[slot];
    if (!r->duid[0]) {
        return;
    }
    switch (r->st) {
    case L_OFF:
        // Without its key (settings from a backup) signing in comes first.
        if (r->ip[0] && r->keys.local_key[0] && now >= r->until && clock_ready()) {
            robot_connect(slot);
        }
        // Not found at its address, or none is known: the robot itself
        // tells it through the cloud.
        if ((!r->ip[0] || r->retry_s > RETRY_MIN_S) && s_cloud && now >= r->ask_at) {
            r->ask_ms = r->ask_ms ? r->ask_ms * 2 : ASK_MIN_MS;
            if (r->ask_ms > ASK_MAX_MS) {
                r->ask_ms = ASK_MAX_MS;
            }
            r->ask_at = now + r->ask_ms;
            rr_call(slot, "get_network_info", NULL, RR_CALL_CLOUD, on_network_info, (void *)(intptr_t)slot);
        }
        break;
    case L_CONNECTING:
        if (now >= r->until) {
            robot_close(slot, "no connection");
        }
        break;
    case L_HELLO:
        if (now >= r->until) {
            robot_ready(slot, RR_V1);
        }
        break;
    case L_READY:
        r->ask_ms = 0;
        if (r->version == RR_L01 && now >= r->ping_at) {
            r->ping_at = now + PING_MS;
            if (!send_header(r, RR_PING, s_seq++, nonce32())) {
                robot_close(slot, "no connection");
            }
        }
        break;
    }
}

// ---- The cloud -------------------------------------------------------------------------------

static void on_mqtt(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    const esp_mqtt_event_handle_t ev = data;
    // A map can be larger than the client's buffer and comes in pieces.
    static msg_t *part;
    msg_t *m = NULL;
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED: {
        char topic[96];
        snprintf(topic, sizeof(topic), "rr/m/o/%s/%s/#", s_account->u, s_user);
        if (esp_mqtt_client_subscribe_single(ev->client, topic, 0) < 0) {
            esp_mqtt_client_disconnect(ev->client);
        }
        return;
    }
    case MQTT_EVENT_SUBSCRIBED:
        // The broker refuses a subscription with this in place of a QoS.
        m = new_msg(ev->data_len > 0 && (uint8_t)ev->data[0] == 0x80 ? M_CLOUD_REFUSED : M_CLOUD_UP);
        break;
    case MQTT_EVENT_DISCONNECTED:
        m = new_msg(M_CLOUD_DOWN);
        break;
    case MQTT_EVENT_ERROR:
        if (ev->error_handle && ev->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED) {
            m = new_msg(M_CLOUD_REFUSED);
        }
        break;
    case MQTT_EVENT_DATA:
        if (!ev->current_data_offset) {
            if (part) {
                free(part->data);
                free(part);
                part = NULL;
            }
            if (ev->total_data_len <= 0 || ev->total_data_len > CLOUD_DATA_MAX || !ev->topic) {
                return;
            }
            part = new_msg(M_CLOUD_DATA);
            uint8_t *buf = part ? malloc((size_t)ev->total_data_len) : NULL;
            if (!buf) {
                free(part);
                part = NULL;
                return;
            }
            part->data = buf;
            part->len = (size_t)ev->total_data_len;
            // The robot is the last level of the topic.
            int at = ev->topic_len;
            while (at > 0 && ev->topic[at - 1] != '/') {
                at--;
            }
            snprintf(part->duid, sizeof(part->duid), "%.*s", ev->topic_len - at, ev->topic + at);
        }
        if (!part || (size_t)ev->current_data_offset + (size_t)ev->data_len > part->len) {
            return;
        }
        memcpy(part->data + ev->current_data_offset, ev->data, (size_t)ev->data_len);
        if ((size_t)ev->current_data_offset + (size_t)ev->data_len == part->len) {
            m = part;
            part = NULL;
        }
        break;
    default:
        return;
    }
    if (m) {
        m->client = ev->client;
        post(m);
    }
}

static void cloud_stop(void)
{
    if (s_mqtt) {
        esp_mqtt_client_stop(s_mqtt);
        esp_mqtt_client_destroy(s_mqtt);
        s_mqtt = NULL;
    }
    if (s_tls) {
        chb_tls_release();
        s_tls = false;
    }
    if (s_cloud) {
        s_cloud = false;
        s_ev.cloud(s_ctx, false, false);
    }
}

static void cloud_start(void)
{
    const char *host = strstr(s_account->mqtt, "://");
    if (!host || (!CONFIG_CHB_TEST_CLOUD[0] && !rr_url_ok(s_account->mqtt))) {
        ESP_LOGE(TAG, "The account names no cloud server that belongs to Roborock");
        free(s_account);
        s_account = NULL;
        return;
    }
    if (!chb_tls_acquire(0)) {
        return; // tried again every second
    }
    s_tls = true;
    rr_mqtt_user(s_account, s_user);
    rr_mqtt_password(s_account, s_password);
    rr_endpoint(s_account, s_endpoint);
    snprintf(s_uri, sizeof(s_uri), "%s%s", CONFIG_CHB_TEST_CLOUD[0] ? "mqtt" : "mqtts", host);
    uint8_t mac[6];
    esp_efuse_mac_get_default(mac);
    // A name of its own: the broker ends an older session of the same name,
    // and other programs of the home may be signed in to this account.
    snprintf(s_client_id, sizeof(s_client_id), "chiri_%02x%02x%02x_%s", mac[3], mac[4], mac[5], s_user);
    const esp_mqtt_client_config_t cfg = {
        .broker.address.uri = s_uri,
        .broker.verification.crt_bundle_attach = CONFIG_CHB_TEST_CLOUD[0] ? NULL : esp_crt_bundle_attach,
        .credentials.client_id = s_client_id,
        .credentials.username = s_user,
        .credentials.authentication.password = s_password,
        .session.keepalive = 30,
        .network.reconnect_timeout_ms = 15000,
        .network.timeout_ms = 10000,
        .buffer.size = 4096,
        .buffer.out_size = 4096,
        .task.stack_size = 6144,
    };
    s_mqtt = esp_mqtt_client_init(&cfg);
    if (s_mqtt) {
        esp_mqtt_client_register_event(s_mqtt, MQTT_EVENT_ANY, on_mqtt, NULL);
    }
    if (!s_mqtt || esp_mqtt_client_start(s_mqtt) != ESP_OK) {
        ESP_LOGW(TAG, "Not enough memory for the cloud session");
        cloud_stop();
    }
}

// Where a part of a map belongs: with the others of its map, else in the
// place of the older one.
static rr_map_parts_t *parts_for(rr_map_parts_t p[2], const rr_frame_t *f)
{
    for (int i = 0; i < 2; i++) {
        if (p[i].n && p[i].random == f->random && p[i].ts == f->ts) {
            return &p[i];
        }
    }
    return !p[0].n ? &p[0] : !p[1].n ? &p[1] : p[0].ts <= p[1].ts ? &p[0] : &p[1];
}

static void on_cloud_data(const msg_t *m)
{
    int slot = 0;
    while (slot < RR_ROBOTS_MAX && (!s_robot[slot].duid[0] || strcmp(s_robot[slot].duid, m->duid) != 0)) {
        slot++;
    }
    if (slot == RR_ROBOTS_MAX) {
        return; // a robot of the account the bridge doesn't have
    }
    robot_t *r = &s_robot[slot];
    // One message may hold several frames.
    for (size_t at = 0; at < m->len;) {
        rr_frame_t f;
        if (!rr_frame_parse(m->data + at, m->len - at, &f)) {
            return;
        }
        at += f.payload ? 23 + f.len : m->len - at;
        size_t n = 0;
        uint8_t *text = rr_frame_open(&f, &r->keys, &n);
        if (!text) {
            continue;
        }
        if (f.protocol != RR_MAP && f.protocol != RR_MAP_PART) {
            if (f.protocol == RR_CLOUD_REPLY || f.protocol == RR_LOCAL) {
                on_reply(slot, (const char *)text);
            }
            free(text);
            continue;
        }
        if (!r->parts && !(r->parts = calloc(2, sizeof(*r->parts)))) {
            free(text);
            continue;
        }
        size_t len = 0;
        uint8_t *whole = rr_map_add(parts_for(r->parts, &f), &f, text, n, s_endpoint, &len);
        call_t *c = whole ? find_call(slot, rr_map_id(whole), UINT16_MAX) : NULL;
        if (c && (c->flags & RR_CALL_MAP)) {
            size_t gz_len = 0;
            uint8_t *gz = rr_map_open(whole, len, c->nonce, &gz_len);
            finish(c, gz ? RR_OK : RR_REFUSED, NULL, gz, gz_len);
        }
        free(whole);
    }
}

// ---- The task ------------------------------------------------------------------------------------

static void robot_set(const msg_t *m)
{
    robot_t *r = &s_robot[m->slot];
    if (r->duid[0]) {
        char was[sizeof(r->duid)];
        strlcpy(was, r->duid, sizeof(was));
        r->duid[0] = '\0'; // nothing new goes out to it
        for (call_t *c = s_calls, *next; c; c = next) {
            next = c->next;
            if (c->slot == m->slot) {
                finish(c, RR_NO_LINK, NULL, NULL, 0);
            }
        }
        if (r->st != L_OFF) {
            robot_close(m->slot, "it was removed");
        }
        if (r->parts) {
            rr_map_clear(&r->parts[0]);
            rr_map_clear(&r->parts[1]);
            free(r->parts);
        }
    }
    memset(r, 0, sizeof(*r));
    r->fd = -1;
    strlcpy(r->duid, m->duid, sizeof(r->duid));
    strlcpy(r->keys.local_key, m->key, sizeof(r->keys.local_key));
    strlcpy(r->ip, m->ip, sizeof(r->ip));
}

static void handle(msg_t *m)
{
    switch (m->type) {
    case M_CALL:
        m->call->next = s_calls;
        s_calls = m->call;
        dispatch(m->call);
        break;
    case M_ACCOUNT:
        cloud_stop();
        free(s_account);
        s_account = m->account;
        break;
    case M_ROBOT:
        robot_set(m);
        break;
    case M_NETWORK:
        s_net_at = now_ms();
        for (int i = 0; i < RR_ROBOTS_MAX; i++) {
            if (s_robot[i].st == L_OFF) {
                s_robot[i].retry_s = 0;
                s_robot[i].until = 0;
                s_robot[i].ask_at = 0;
            }
        }
        if (s_mqtt && !s_cloud) {
            esp_mqtt_client_reconnect(s_mqtt);
        }
        break;
    case M_CLOUD_DATA:
        if (m->client == s_mqtt) {
            on_cloud_data(m);
        }
        free(m->data);
        break;
    case M_CLOUD_UP:
        if (m->client == s_mqtt && !s_cloud) {
            s_cloud = true;
            ESP_LOGI(TAG, "Connected to the cloud");
            s_ev.cloud(s_ctx, true, false);
            flush_waiting();
        }
        break;
    case M_CLOUD_DOWN:
        if (m->client == s_mqtt && s_cloud) {
            s_cloud = false;
            ESP_LOGW(TAG, "The connection to the cloud closed");
            s_ev.cloud(s_ctx, false, false);
        }
        break;
    case M_CLOUD_REFUSED:
        if (m->client == s_mqtt) {
            ESP_LOGW(TAG, "The cloud refused the account");
            s_ev.cloud(s_ctx, false, true);
        }
        break;
    }
    free(m);
}

static void link_task(void *arg)
{
    (void)arg;
    int64_t tick_at = 0;
    for (;;) {
        fd_set rd, wr;
        FD_ZERO(&rd);
        FD_ZERO(&wr);
        FD_SET(s_wake, &rd);
        int top = s_wake;
        if (s_announce < 0) {
            announce_open();
        }
        if (s_announce >= 0) {
            FD_SET(s_announce, &rd);
            top = s_announce > top ? s_announce : top;
        }
        int fds[RR_ROBOTS_MAX];
        for (int i = 0; i < RR_ROBOTS_MAX; i++) {
            fds[i] = s_robot[i].fd;
            if (fds[i] >= 0) {
                FD_SET(fds[i], s_robot[i].st == L_CONNECTING ? &wr : &rd);
                top = fds[i] > top ? fds[i] : top;
            }
        }
        struct timeval wait = {.tv_usec = 500000};
        int n = select(top + 1, &rd, &wr, NULL, &wait);
        if (n < 0) {
            vTaskDelay(pdMS_TO_TICKS(100)); // the network is restarting
            FD_ZERO(&rd);
            FD_ZERO(&wr);
        }
        if (n > 0 && FD_ISSET(s_wake, &rd)) {
            uint64_t v;
            read(s_wake, &v, sizeof(v));
        }
        for (;;) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            msg_t *m = s_first;
            if (m && !(s_first = m->next)) {
                s_last = &s_first;
            }
            xSemaphoreGive(s_lock);
            if (!m) {
                break;
            }
            handle(m);
        }
        if (n > 0 && s_announce >= 0 && FD_ISSET(s_announce, &rd)) {
            announce_read();
        }
        for (int i = 0; n > 0 && i < RR_ROBOTS_MAX; i++) {
            // Not one that was closed, or opened anew, a moment ago.
            if (fds[i] < 0 || s_robot[i].fd != fds[i]) {
                continue;
            }
            if (FD_ISSET(fds[i], &wr) && s_robot[i].st == L_CONNECTING) {
                robot_connected(i);
            } else if (FD_ISSET(fds[i], &rd) && s_robot[i].st != L_CONNECTING) {
                robot_read(i);
            }
        }
        if (s_flush) {
            s_flush = false;
            flush_waiting();
        }
        const int64_t now = now_ms();
        if (now >= tick_at) {
            tick_at = now + 1000;
            check_calls();
            for (int i = 0; i < RR_ROBOTS_MAX; i++) {
                robot_tick(i, now);
            }
            if (s_account && !s_mqtt && clock_ready()) {
                cloud_start();
            }
            s_ev.tick(s_ctx);
        }
    }
}

esp_err_t rr_link_start(const rr_link_events_t *events, void *ctx)
{
    s_ev = *events;
    s_ctx = ctx;
    for (int i = 0; i < RR_ROBOTS_MAX; i++) {
        s_robot[i].fd = -1;
    }
    const esp_vfs_eventfd_config_t cfg = ESP_VFS_EVENTD_CONFIG_DEFAULT();
    esp_err_t err = esp_vfs_eventfd_register(&cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) { // registered already
        return err;
    }
    s_lock = xSemaphoreCreateMutex();
    s_wake = eventfd(0, 0);
    // Said once here; the client repeats it at every try.
    esp_log_level_set("mqtt_client", ESP_LOG_NONE);
    esp_log_level_set("transport_base", ESP_LOG_NONE);
    if (!s_lock || s_wake < 0 || xTaskCreate(link_task, "chb_robots", STACK, NULL, 6, &s_task) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void rr_link_account(const rr_rriot_t *r)
{
    msg_t *m = new_msg(M_ACCOUNT);
    if (m && r && (m->account = malloc(sizeof(*r)))) {
        *m->account = *r;
    }
    post(m);
}

void rr_link_robot(int slot, const char *duid, const char *local_key, const char *ip)
{
    msg_t *m = new_msg(M_ROBOT);
    if (m) {
        m->slot = slot;
        strlcpy(m->duid, duid ? duid : "", sizeof(m->duid));
        strlcpy(m->key, local_key ? local_key : "", sizeof(m->key));
        strlcpy(m->ip, ip ? ip : "", sizeof(m->ip));
        post(m);
    }
}

void rr_link_network_up(void)
{
    post(new_msg(M_NETWORK));
}

bool rr_link_local(int slot)
{
    return slot >= 0 && slot < RR_ROBOTS_MAX && s_robot[slot].ready;
}

bool rr_link_cloud(void)
{
    return s_cloud;
}

bool rr_call(int slot, const char *method, const char *params, unsigned flags, rr_answer_cb cb, void *ctx)
{
    call_t *c = calloc(1, sizeof(*c));
    msg_t *m = c ? new_msg(M_CALL) : NULL;
    if (m) {
        c->slot = slot;
        c->flags = flags;
        c->cb = cb;
        c->ctx = ctx;
        c->method = strdup(method);
        c->params = params ? strdup(params) : NULL;
        m->call = c;
    }
    if (!m || !c->method || (params && !c->params)) {
        if (c) {
            call_free(c);
        }
        free(m);
        return false;
    }
    return post(m);
}
