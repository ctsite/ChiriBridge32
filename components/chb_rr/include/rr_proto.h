// SPDX-License-Identifier: GPL-3.0-or-later
//
// Roborock's protocol for robot vacuums ("V1"): the frames, their two
// encryptions, the JSON inside them and the signatures of the web API
// (docs/roborock-protocol.md). Plain C, tested on the host.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

// ---- Frames ------------------------------------------------------------

typedef enum {
    RR_V1,   // "1.0": AES-128-ECB
    RR_L01,  // "L01": AES-256-GCM, on the home network only, after a hello
} rr_version_t;

enum {
    RR_HELLO = 0,
    RR_HELLO_REPLY = 1,
    RR_PING = 2,
    RR_PING_REPLY = 3,
    RR_LOCAL = 4,          // requests and answers on the home network
    RR_CLOUD_REQUEST = 101,
    RR_CLOUD_REPLY = 102,  // answers, and what the robot says by itself
    RR_MAP_PART = 300,     // every part of a large map but the last
    RR_MAP = 301,
    RR_ONLINE = 500,
};

typedef struct {
    char local_key[36];
    uint32_t connect_nonce, ack_nonce; // L01: the hello's and its reply's random
} rr_keys_t;

typedef struct {
    rr_version_t version;
    uint32_t seq, random, ts;
    uint16_t protocol;
    const uint8_t *payload; // still encrypted, inside the frame; NULL for a header
    size_t len;
} rr_frame_t;

#define RR_HEADER_LEN 21
#define RR_NONCE_MIN 10000
#define RR_NONCE_MAX 32767

// A frame without a payload: hello, ping and their replies.
void rr_header_build(uint8_t out[RR_HEADER_LEN], rr_version_t v, uint16_t protocol, uint32_t seq, uint32_t random,
                     uint32_t ts);

// An encrypted frame, malloc'd. `prefix` puts the length before it, as the
// home network's TCP connection wants. NULL without memory.
uint8_t *rr_frame_build(rr_version_t v, const rr_keys_t *keys, uint16_t protocol, uint32_t seq, uint32_t random,
                        uint32_t ts, const void *payload, size_t len, bool prefix, size_t *out_len);

// Reads a frame's header and checks its CRC. False for anything else,
// other protocol versions included.
bool rr_frame_parse(const uint8_t *data, size_t len, rr_frame_t *out);

// The payload in the clear, malloc'd and NUL-terminated after `*len` bytes.
// NULL when the key is wrong or there is no memory.
uint8_t *rr_frame_open(const rr_frame_t *f, const rr_keys_t *keys, size_t *len);

// A robot announcing itself on UDP port 58866: its ID and address.
#define RR_ANNOUNCE_PORT 58866
#define RR_LOCAL_PORT 58867
bool rr_announce_parse(const uint8_t *data, size_t len, char *duid, size_t duid_len, char *ip, size_t ip_len);

// ---- Requests and answers --------------------------------------------------

// {"dps":{"101":"{\"id\":..,\"method\":..,\"params\":..}"},"t":..}, malloc'd.
// `params` is JSON text, "[]" when NULL. With `endpoint` and `nonce` it
// carries the security part a map request needs.
char *rr_request_json(uint32_t id, const char *method, const char *params, uint32_t ts, const char *endpoint,
                      const uint8_t nonce[16]);

typedef struct {
    int64_t id;         // -1: the robot said it by itself
    cJSON *result;      // or
    cJSON *error;       // either one, to be deleted by the caller
    cJSON *dps;         // values by data point ("121": state), or NULL
} rr_reply_t;

// An opened payload of RR_LOCAL or RR_CLOUD_REPLY.
bool rr_reply_parse(const char *json, rr_reply_t *out);
void rr_reply_free(rr_reply_t *r);

// ---- Maps --------------------------------------------------------------------

// The answer to get_map_v1 comes as one RR_MAP, or as RR_MAP_PARTs with an
// RR_MAP at the end, which share their frame's random and time and are
// numbered by seq, in any order. Only the first starts with the 24-byte
// header, which names the endpoint that asked and the request.
#define RR_MAP_PARTS_MAX 64

typedef struct {
    uint32_t random, ts;
    int n;
    size_t total;
    struct {
        uint32_t seq;
        bool last;
        uint8_t *data;
        size_t len;
    } part[RR_MAP_PARTS_MAX];
} rr_map_parts_t;

// Takes `data` (malloc'd). Returns the whole answer, malloc'd, once every
// part is there, else NULL. A part of another answer drops the one before.
uint8_t *rr_map_add(rr_map_parts_t *m, const rr_frame_t *f, uint8_t *data, size_t len, const char *endpoint,
                    size_t *out_len);
void rr_map_clear(rr_map_parts_t *m);

// The request a whole answer belongs to, and the gzip file in it, malloc'd:
// `nonce` is that request's. The ID is cut to 16 bits.
uint16_t rr_map_id(const uint8_t *answer);
uint8_t *rr_map_open(const uint8_t *answer, size_t len, const uint8_t nonce[16], size_t *out_len);

// ---- The cloud -----------------------------------------------------------------

typedef struct {
    char u[48], s[48], h[48], k[48]; // the account's names and secrets for the web API and MQTT
    char api[96];                    // https://api-eu.roborock.com
    char mqtt[96];                   // ssl://mqtt-eu-3.roborock.com:8883
} rr_rriot_t;

// The MQTT session's names: rr/m/o/<u>/<user>/# to read, rr/m/i/<u>/<user>/<duid> to ask.
void rr_mqtt_user(const rr_rriot_t *r, char out[9]);
void rr_mqtt_password(const rr_rriot_t *r, char out[17]);
// What a map's header calls this account: base64 of six bytes.
void rr_endpoint(const rr_rriot_t *r, char out[9]);

// The Authorization header of the web API's device calls. `form` is the
// body's fields as key=value joined by & in order of their names, or "".
void rr_hawk(const rr_rriot_t *r, const char *path, const char *query, const char *body, const char *nonce, uint32_t ts,
             char *out, size_t out_len);

// Login: the header that names this client, and the password's cipher text.
void rr_client_id(const char *user, const char *device, char *out, size_t out_len);
bool rr_password(const char *password, const char *k, char *out, size_t out_len);

// Only hosts of the maker are ever sent anything.
bool rr_url_ok(const char *url);

#ifdef __cplusplus
}
#endif
