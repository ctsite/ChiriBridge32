// SPDX-License-Identifier: GPL-3.0-or-later
//
// The maker's web API: finding an account's region, signing in, the
// robots, rooms and routines of a home. Every function waits for the
// answer, up to 20 s for each request it takes; call them one at a time.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "rr_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    RR_CLOUD_OK,
    RR_CLOUD_REJECTED,     // wrong password, or no such account
    RR_CLOUD_CODE_WRONG,
    RR_CLOUD_TOO_MANY,     // codes asked for too often
    RR_CLOUD_TERMS,        // new terms to accept in the maker's app
    RR_CLOUD_EXPIRED,      // it no longer takes the sign-in
    RR_CLOUD_UNREACHABLE,
    RR_CLOUD_FAILED,       // it said something else, see `detail`
    RR_CLOUD_NO_MEMORY,
} rr_cloud_t;

// Who asks: the account, its server and this bridge.
typedef struct {
    char email[96];
    char device[24];       // names this bridge, the same at every sign-in
    char host[64];         // "euiot.roborock.com"
    char country[8], calling_code[8]; // "DE", "49"
} rr_who_t;

typedef struct {
    char token[200];
    rr_rriot_t r;
} rr_login_t;

// Fills in host, country and calling_code for `who->email`; `region` ("us",
// "eu", "cn", "ru") is where to look, "" for wherever the account is.
rr_cloud_t rr_cloud_region(rr_who_t *who, const char *region);
// The region a host belongs to: "eu", "" when it is none of the four.
const char *rr_cloud_region_of(const char *host);

rr_cloud_t rr_cloud_send_code(const rr_who_t *who, char *detail, size_t detail_len);
rr_cloud_t rr_cloud_sign_in_code(const rr_who_t *who, const char *code, rr_login_t *out, char *detail,
                                 size_t detail_len);
rr_cloud_t rr_cloud_sign_in_password(const rr_who_t *who, const char *password, rr_login_t *out, char *detail,
                                     size_t detail_len);

rr_cloud_t rr_cloud_home_id(const rr_who_t *who, const char *token, uint32_t *home);
// {devices, receivedDevices, products, rooms}
rr_cloud_t rr_cloud_home(const rr_rriot_t *r, uint32_t home, cJSON **out);
// [{id, name, param, enabled}]
rr_cloud_t rr_cloud_scenes(const rr_rriot_t *r, uint32_t home, cJSON **out);
rr_cloud_t rr_cloud_scene_run(const rr_rriot_t *r, uint32_t scene);
// The schedules of a robot, see rr_sched.h. `job` "" for a new one, whose
// ID is then in *out; `what` NULL to remove one.
rr_cloud_t rr_cloud_jobs(const rr_rriot_t *r, const char *id, cJSON **out);
rr_cloud_t rr_cloud_job_write(const rr_rriot_t *r, const char *id, const char *job, const cJSON *what, cJSON **out);

#ifdef __cplusplus
}
#endif
