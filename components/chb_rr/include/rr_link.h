// SPDX-License-Identifier: GPL-3.0-or-later
//
// The connections to the robots: one TCP connection to each on the home
// network, and one MQTT session with the maker's cloud for all of them.
// A request goes over the home network when that robot is connected there,
// else, or when no answer comes, through the cloud. Maps only come through
// the cloud.
//
// One task runs it all and makes every callback; they must return at once.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_err.h"
#include "rr_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RR_ROBOTS_MAX 6

typedef enum {
    RR_OK,
    RR_REFUSED,   // the robot answered with an error, or a map with "retry"
    RR_UNKNOWN,   // it doesn't know the method
    RR_TIMEOUT,
    RR_NO_LINK,   // connected neither way
    RR_NO_MEMORY,
} rr_result_t;

typedef struct {
    rr_result_t result;
    cJSON *json;         // the result, or the error for RR_REFUSED; may be NULL
    uint8_t *map;        // for RR_CALL_MAP: the gzip file
    size_t map_len;
    bool local;          // it came over the home network
} rr_answer_t;

// The callback may keep `json` or `map` by setting them to NULL.
typedef void (*rr_answer_cb)(void *ctx, rr_answer_t *a);

enum {
    RR_CALL_MAP = 1,     // the answer is a map
    RR_CALL_CLOUD = 2,   // never over the home network
    RR_CALL_ONCE = 4,    // never sent twice
    RR_CALL_CLOUD_FIRST = 8, // over the home network only while there is no cloud
};

typedef struct {
    // A robot's connection on the home network came or went.
    void (*link)(void *ctx, int slot, bool local);
    // The robot said something by itself: values by data point.
    void (*said)(void *ctx, int slot, const cJSON *dps);
    // Its address and what get_network_info said, NULL for an announcement.
    void (*address)(void *ctx, int slot, const char *ip, const cJSON *info);
    // The cloud session came or went; `refused` when the cloud no longer
    // takes the account's names.
    void (*cloud)(void *ctx, bool connected, bool refused);
    void (*tick)(void *ctx); // about once a second
} rr_link_events_t;

esp_err_t rr_link_start(const rr_link_events_t *events, void *ctx);
void rr_link_account(const rr_rriot_t *r); // NULL ends the session
// The robot in a slot; a NULL duid empties it. Its requests under way end
// with RR_NO_LINK.
void rr_link_robot(int slot, const char *duid, const char *local_key, const char *ip);
void rr_link_network_up(void); // connect now rather than after the next pause

bool rr_link_local(int slot);
bool rr_link_cloud(void);

// Always calls back, unless it returns false (no memory).
bool rr_call(int slot, const char *method, const char *params, unsigned flags, rr_answer_cb cb, void *ctx);

#ifdef __cplusplus
}
#endif
