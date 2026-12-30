// SPDX-License-Identifier: GPL-3.0-or-later

#include "rr_proto.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "chb_crypto.h"

#define SALT "TXdfu$jyZ#TZHsg4"
#define ANNOUNCE_KEY "qWKYcdQWrbm9hPqe"
#define TAG_LEN 16

static const char *const VERSIONS[] = {[RR_V1] = "1.0", [RR_L01] = "L01"};

// ---- Bytes ---------------------------------------------------------------

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, (uint16_t)(v >> 16));
    put16(p + 2, (uint16_t)v);
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)get16(p) << 16 | get16(p + 2);
}

static uint32_t crc32(const uint8_t *p, size_t len)
{
    uint32_t crc = ~0u;
    while (len--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++) {
            crc = crc >> 1 ^ (0xEDB88320u & (0u - (crc & 1)));
        }
    }
    return ~crc;
}

// Bytes of PKCS#7 padding at the end of `len`, 0 when there is none.
static size_t padding(const uint8_t *p, size_t len)
{
    size_t pad = len ? p[len - 1] : 0;
    if (pad < 1 || pad > 16 || pad > len) {
        return 0;
    }
    for (size_t i = 0; i < pad; i++) {
        if (p[len - 1 - i] != pad) {
            return 0;
        }
    }
    return pad;
}

// ---- Frames ----------------------------------------------------------------

// What both keys are made of: the time's hex digits in an order of their
// own, the robot's key and a constant.
static size_t key_text(uint32_t ts, const char *local_key, char *out, size_t n)
{
    static const uint8_t ORDER[] = {5, 6, 3, 7, 1, 2, 0, 4};
    char hex[9], mixed[9];
    snprintf(hex, sizeof(hex), "%08lx", (unsigned long)ts);
    for (int i = 0; i < 8; i++) {
        mixed[i] = hex[ORDER[i]];
    }
    mixed[8] = '\0';
    return (size_t)snprintf(out, n, "%s%s" SALT, mixed, local_key);
}

static bool v1_key(uint32_t ts, const rr_keys_t *keys, uint8_t key[16])
{
    char text[80];
    return chb_md5(text, key_text(ts, keys->local_key, text, sizeof(text)), key);
}

static bool l01_key(uint32_t seq, uint32_t random, uint32_t ts, const rr_keys_t *keys, uint8_t key[32],
                    uint8_t nonce[12], uint8_t aad[20])
{
    char text[80];
    uint8_t in[12], hash[32];
    put32(in, seq);
    put32(in + 4, random);
    put32(in + 8, ts);
    put32(aad, seq);
    put32(aad + 4, keys->connect_nonce);
    put32(aad + 8, keys->ack_nonce);
    put32(aad + 12, random);
    put32(aad + 16, ts);
    if (!chb_sha256(text, key_text(ts, keys->local_key, text, sizeof(text)), key) ||
        !chb_sha256(in, sizeof(in), hash)) {
        return false;
    }
    memcpy(nonce, hash, 12);
    return true;
}

static void put_header(uint8_t *p, rr_version_t v, uint16_t protocol, uint32_t seq, uint32_t random, uint32_t ts)
{
    memcpy(p, VERSIONS[v], 3);
    put32(p + 3, seq);
    put32(p + 7, random);
    put32(p + 11, ts);
    put16(p + 15, protocol);
}

void rr_header_build(uint8_t out[RR_HEADER_LEN], rr_version_t v, uint16_t protocol, uint32_t seq, uint32_t random,
                     uint32_t ts)
{
    put_header(out, v, protocol, seq, random, ts);
    put32(out + 17, crc32(out, 17));
}

uint8_t *rr_frame_build(rr_version_t v, const rr_keys_t *keys, uint16_t protocol, uint32_t seq, uint32_t random,
                        uint32_t ts, const void *payload, size_t len, bool prefix, size_t *out_len)
{
    size_t pad = v == RR_V1 ? 16 - len % 16 : 0;
    size_t enc = v == RR_V1 ? len + pad : len + TAG_LEN;
    size_t pre = prefix ? 4 : 0;
    if (enc > UINT16_MAX) {
        return NULL;
    }
    uint8_t *buf = malloc(pre + 19 + enc + 4);
    if (!buf) {
        return NULL;
    }
    uint8_t *f = buf + pre, *body = f + 19;
    bool ok;
    if (v == RR_V1) {
        uint8_t key[16];
        memcpy(body, payload, len);
        memset(body + len, (int)pad, pad);
        ok = v1_key(ts, keys, key) && chb_aes_ecb(true, key, sizeof(key), body, enc, body);
    } else {
        uint8_t key[32], nonce[12], aad[20];
        ok = l01_key(seq, random, ts, keys, key, nonce, aad) &&
             chb_aes_gcm(true, key, nonce, aad, sizeof(aad), payload, len, body);
    }
    if (!ok) {
        free(buf);
        return NULL;
    }
    put_header(f, v, protocol, seq, random, ts);
    put16(f + 17, (uint16_t)enc);
    put32(body + enc, crc32(f, 19 + enc));
    if (prefix) {
        put32(buf, (uint32_t)(19 + enc + 4));
    }
    *out_len = pre + 19 + enc + 4;
    return buf;
}

bool rr_frame_parse(const uint8_t *data, size_t len, rr_frame_t *out)
{
    memset(out, 0, sizeof(*out));
    if (len < RR_HEADER_LEN) {
        return false;
    }
    if (memcmp(data, VERSIONS[RR_V1], 3) == 0) {
        out->version = RR_V1;
    } else if (memcmp(data, VERSIONS[RR_L01], 3) == 0) {
        out->version = RR_L01;
    } else {
        return false;
    }
    out->seq = get32(data + 3);
    out->random = get32(data + 7);
    out->ts = get32(data + 11);
    out->protocol = get16(data + 15);
    if (len == RR_HEADER_LEN) {
        // Robots leave these four bytes at zero in their answer to a hello.
        const uint32_t sum = get32(data + 17);
        return sum == 0 || sum == crc32(data, 17);
    }
    if (len < 23) {
        return false;
    }
    out->len = get16(data + 17);
    if (len < 23 + out->len || get32(data + 19 + out->len) != crc32(data, 19 + out->len)) {
        return false;
    }
    out->payload = data + 19;
    return true;
}

uint8_t *rr_frame_open(const rr_frame_t *f, const rr_keys_t *keys, size_t *len)
{
    if (!f->payload || !f->len) {
        return NULL;
    }
    uint8_t *out = malloc(f->len + 1);
    if (!out) {
        return NULL;
    }
    bool ok;
    size_t n = 0;
    if (f->version == RR_V1) {
        uint8_t key[16];
        ok = f->len % 16 == 0 && v1_key(f->ts, keys, key) &&
             chb_aes_ecb(false, key, sizeof(key), f->payload, f->len, out);
        size_t pad = ok ? padding(out, f->len) : 0;
        ok = ok && pad;
        n = f->len - pad;
    } else {
        uint8_t key[32], nonce[12], aad[20];
        ok = f->len >= TAG_LEN && l01_key(f->seq, f->random, f->ts, keys, key, nonce, aad) &&
             chb_aes_gcm(false, key, nonce, aad, sizeof(aad), f->payload, f->len, out);
        n = f->len - TAG_LEN;
    }
    if (!ok) {
        free(out);
        return NULL;
    }
    out[n] = '\0';
    *len = n;
    return out;
}

static bool copy_text(char *out, size_t n, const cJSON *obj, const char *key)
{
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!cJSON_IsString(it) || !it->valuestring[0] || strlen(it->valuestring) >= n) {
        return false;
    }
    strcpy(out, it->valuestring);
    return true;
}

bool rr_announce_parse(const uint8_t *data, size_t len, char *duid, size_t duid_len, char *ip, size_t ip_len)
{
    // version(3) seq(4) protocol(2) length(2) payload crc(4)
    if (len < 15) {
        return false;
    }
    size_t n = get16(data + 9);
    if (!n || n % 16 || n > 512 || len < 15 + n || get32(data + 11 + n) != crc32(data, 11 + n)) {
        return false;
    }
    char text[513];
    if (!chb_aes_ecb(false, (const uint8_t *)ANNOUNCE_KEY, 16, data + 11, n, (uint8_t *)text)) {
        return false;
    }
    text[n - padding((uint8_t *)text, n)] = '\0';
    cJSON *j = cJSON_Parse(text);
    bool ok = copy_text(duid, duid_len, j, "duid") && copy_text(ip, ip_len, j, "ip");
    cJSON_Delete(j);
    return ok;
}

// ---- Requests and answers ----------------------------------------------------

char *rr_request_json(uint32_t id, const char *method, const char *params, uint32_t ts, const char *endpoint,
                      const uint8_t nonce[16])
{
    if (!params || !params[0]) {
        params = "[]";
    }
    char security[96] = "";
    if (endpoint) {
        char hex[33];
        chb_hex(hex, nonce, 16);
        snprintf(security, sizeof(security), ",\"security\":{\"endpoint\":\"%s\",\"nonce\":\"%s\"}", endpoint, hex);
    }
    size_t n = strlen(method) + strlen(params) + sizeof(security) + 64;
    char *inner = malloc(n);
    if (!inner) {
        return NULL;
    }
    snprintf(inner, n, "{\"id\":%lu,\"method\":\"%s\",\"params\":%s%s}", (unsigned long)id, method, params, security);
    cJSON *root = cJSON_CreateObject();
    cJSON *dps = cJSON_AddObjectToObject(root, "dps");
    cJSON_AddStringToObject(dps, "101", inner);
    cJSON_AddNumberToObject(root, "t", ts);
    free(inner);
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

bool rr_reply_parse(const char *json, rr_reply_t *out)
{
    memset(out, 0, sizeof(*out));
    out->id = -1;
    cJSON *root = cJSON_Parse(json);
    cJSON *dps = cJSON_DetachItemFromObjectCaseSensitive(root, "dps");
    cJSON_Delete(root);
    if (!cJSON_IsObject(dps)) {
        cJSON_Delete(dps);
        return false;
    }
    cJSON *rpc = cJSON_DetachItemFromObjectCaseSensitive(dps, "102");
    if (cJSON_IsString(rpc)) {
        cJSON *inner = cJSON_Parse(rpc->valuestring);
        cJSON_Delete(rpc);
        rpc = inner;
    }
    if (rpc) {
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(rpc, "id");
        if (cJSON_IsNumber(id)) {
            out->id = (int64_t)id->valuedouble;
        }
        out->result = cJSON_DetachItemFromObjectCaseSensitive(rpc, "result");
        out->error = cJSON_DetachItemFromObjectCaseSensitive(rpc, "error");
        cJSON_Delete(rpc);
    }
    if (dps->child) {
        out->dps = dps;
    } else {
        cJSON_Delete(dps);
    }
    return rpc || out->dps;
}

void rr_reply_free(rr_reply_t *r)
{
    cJSON_Delete(r->result);
    cJSON_Delete(r->error);
    cJSON_Delete(r->dps);
    memset(r, 0, sizeof(*r));
}

// ---- Maps ----------------------------------------------------------------------

#define MAP_HEADER_LEN 24
#define MAP_MAX (2 * 1024 * 1024)

void rr_map_clear(rr_map_parts_t *m)
{
    for (int i = 0; i < m->n; i++) {
        free(m->part[i].data);
    }
    memset(m, 0, sizeof(*m));
}

static bool starts_answer(const uint8_t *data, size_t len, const char *endpoint)
{
    size_t n = strlen(endpoint);
    return len >= MAP_HEADER_LEN && n && memcmp(data, endpoint, n) == 0;
}

uint8_t *rr_map_add(rr_map_parts_t *m, const rr_frame_t *f, uint8_t *data, size_t len, const char *endpoint,
                    size_t *out_len)
{
    if (m->n && (m->random != f->random || m->ts != f->ts)) {
        rr_map_clear(m);
    }
    for (int i = 0; i < m->n; i++) {
        if (m->part[i].seq == f->seq) { // the broker sent it twice
            free(data);
            return NULL;
        }
    }
    if (m->n == RR_MAP_PARTS_MAX || m->total + len > MAP_MAX) {
        rr_map_clear(m);
        free(data);
        return NULL;
    }
    m->random = f->random;
    m->ts = f->ts;
    int at = m->n++;
    while (at > 0 && m->part[at - 1].seq > f->seq) {
        m->part[at] = m->part[at - 1];
        at--;
    }
    m->part[at].seq = f->seq;
    m->part[at].last = f->protocol == RR_MAP;
    m->part[at].data = data;
    m->part[at].len = len;
    m->total += len;
    if (!m->part[m->n - 1].last || m->part[m->n - 1].seq - m->part[0].seq != (uint32_t)m->n - 1 ||
        !starts_answer(m->part[0].data, m->part[0].len, endpoint)) {
        return NULL;
    }
    uint8_t *whole = NULL;
    *out_len = m->total;
    if (m->n == 1) {
        whole = m->part[0].data;
        m->part[0].data = NULL;
    } else if ((whole = malloc(m->total))) {
        size_t used = 0;
        for (int i = 0; i < m->n; i++) {
            memcpy(whole + used, m->part[i].data, m->part[i].len);
            used += m->part[i].len;
        }
    }
    rr_map_clear(m);
    return whole;
}

uint16_t rr_map_id(const uint8_t *answer)
{
    return (uint16_t)(answer[16] | answer[17] << 8);
}

uint8_t *rr_map_open(const uint8_t *answer, size_t len, const uint8_t nonce[16], size_t *out_len)
{
    if (len < MAP_HEADER_LEN + 16 || (len - MAP_HEADER_LEN) % 16) {
        return NULL;
    }
    size_t n = len - MAP_HEADER_LEN;
    uint8_t *out = malloc(n);
    static const uint8_t IV[16];
    if (!out || !chb_aes_cbc(false, nonce, 16, IV, answer + MAP_HEADER_LEN, n, out) || out[0] != 0x1f ||
        out[1] != 0x8b) {
        free(out);
        return NULL;
    }
    *out_len = n - padding(out, n);
    return out;
}

// ---- The cloud -------------------------------------------------------------------

static void md5_pair(const char *a, const char *b, uint8_t out[16])
{
    char text[100];
    int n = snprintf(text, sizeof(text), "%s:%s", a, b);
    chb_md5(text, (size_t)n, out);
}

void rr_mqtt_user(const rr_rriot_t *r, char out[9])
{
    uint8_t d[16];
    md5_pair(r->u, r->k, d);
    chb_hex(out, d + 1, 4);
}

void rr_mqtt_password(const rr_rriot_t *r, char out[17])
{
    uint8_t d[16];
    md5_pair(r->s, r->k, d);
    chb_hex(out, d + 8, 8);
}

void rr_endpoint(const rr_rriot_t *r, char out[9])
{
    uint8_t d[16];
    chb_md5(r->k, strlen(r->k), d);
    chb_base64_encode(out, 9, d + 8, 6);
}

static void md5_text(const char *s, char out[33])
{
    out[0] = '\0';
    if (s && s[0]) {
        uint8_t d[16];
        chb_md5(s, strlen(s), d);
        chb_hex(out, d, sizeof(d));
    }
}

void rr_hawk(const rr_rriot_t *r, const char *path, const char *query, const char *body, const char *nonce, uint32_t ts,
             char *out, size_t out_len)
{
    char p[33], q[33], b[33], text[320], mac[48];
    uint8_t d[CHB_SHA256_LEN];
    md5_text(path, p);
    md5_text(query, q);
    md5_text(body, b);
    int n = snprintf(text, sizeof(text), "%s:%s:%s:%lu:%s:%s:%s", r->u, r->s, nonce, (unsigned long)ts, p, q, b);
    chb_hmac_sha256((const uint8_t *)r->h, strlen(r->h), text, (size_t)n, d);
    chb_base64_encode(mac, sizeof(mac), d, sizeof(d));
    snprintf(out, out_len, "Hawk id=\"%s\", s=\"%s\", ts=\"%lu\", nonce=\"%s\", mac=\"%s\"", r->u, r->s,
             (unsigned long)ts, nonce, mac);
}

void rr_client_id(const char *user, const char *device, char *out, size_t out_len)
{
    char text[200];
    uint8_t d[16];
    int n = snprintf(text, sizeof(text), "%s%s", user, device);
    chb_md5(text, n < (int)sizeof(text) ? (size_t)n : sizeof(text) - 1, d);
    if (!chb_base64_encode(out, out_len, d, sizeof(d))) {
        out[0] = '\0';
    }
}

bool rr_password(const char *password, const char *k, char *out, size_t out_len)
{
    size_t len = strlen(password), pad = 16 - len % 16;
    uint8_t text[144], key[16];
    if (strlen(k) != 16 || len + pad > sizeof(text)) {
        return false;
    }
    memcpy(key, k + 4, 12);
    memcpy(key + 12, k, 4);
    memcpy(text, password, len);
    memset(text + len, (int)pad, pad);
    bool ok = chb_aes_ecb(true, key, sizeof(key), text, len + pad, text) &&
              chb_base64_encode(out, out_len, text, len + pad);
    memset(text, 0, sizeof(text));
    return ok;
}

bool rr_url_ok(const char *url)
{
    const char *host = strstr(url, "://");
    if (!host || (strncmp(url, "https:", 6) != 0 && strncmp(url, "ssl:", 4) != 0 && strncmp(url, "mqtts:", 6) != 0)) {
        return false;
    }
    host += 3;
    size_t n = strcspn(host, ":/?#");
    static const char DOMAIN[] = "roborock.com";
    size_t d = sizeof(DOMAIN) - 1;
    return !memchr(host, '@', strcspn(host, "/?#")) && n >= d && strncasecmp(host + n - d, DOMAIN, d) == 0 &&
           (n == d || host[n - d - 1] == '.');
}
