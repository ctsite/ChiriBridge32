// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the files of chb_core share.

#pragma once

#include "chb_core.h"
#include "rr_link.h"

typedef struct {
    bool used;
    uint16_t gen;            // grows with every robot the slot gets: late answers are dropped
    chb_vac_t v;             // what the others see
    bool renamed;            // v.name was given here; else it follows app_name
    char app_name[CHB_NAME_LEN];
    char local_key[36];
    // What v.can is made from
    uint64_t features;
    char more[132];
    uint16_t ids[RR_FEATURE_IDS_MAX];
    int n_ids, dock;
    enum { SCHED_ASK, SCHED_OLDER, SCHED_NEWER } sched; // which kind it keeps, rr_sched.h
    chb_rooms_t rooms;
    // When to read what, in ms since the start
    int64_t poll_at, parts_at, rooms_at, init_at, lost_at;
    bool polling, parts_busy, rooms_busy, init_busy;
    int misses;
    int64_t dock_at;         // when to send it home once more, 0 for not
    int dock_tries;
    uint32_t turn;           // grows with every command
    bool stopped;            // told to stop: the end of this clean is no success
    int one_room;            // the only room of the clean asked for last
    int64_t one_room_ms;
    // Its map
    uint8_t *gz;
    size_t gz_len;
    uint32_t map_seq;
    int64_t map_ms, map_next, map_until;
    bool map_reading;
    int map_fails;
    chb_map_state_t map_state;
} vac_t;

extern vac_t *g_vac; // [CHB_VACS_MAX]; the index is the link's slot and uNN's number

void core_lock(void);
void core_unlock(void);
int64_t core_ms(void);
int core_find(const char *id); // with the lock; -1 when there is none
void core_emit(chb_event_t ev, const char *id, const char *text);

// A slot and its generation as a callback's ctx, and back: the slot, or -1
// when it holds another robot by now. The latter with the lock.
void *core_tag(int slot);
int core_slot(void *tag);

void core_dock_again(int slot);          // it refused to go home a moment ago; without the lock
void core_read_model(vac_t *x);          // v.can from the features; with the lock
void core_save(int slot);                // its document; without the lock
esp_err_t core_adopt(const vac_t *from, int *slot); // with the lock
void core_poll_soon(int slot, int ms);   // with the lock
bool core_moves(rr_phase_t p);

// chb_core_cmd.c
void map_tick(int64_t now);

// chb_core_account.c
void account_init(void);  // reads the account and the robots' keys into g_vac
void account_start(void);
void account_tick(int64_t now);
void account_cloud(bool connected, bool refused);
void account_network_up(void);
void account_keys_save(void);            // without the lock
// The name the account has for a room, "" when it has none. With the lock.
const char *account_room(const char *iot_id);
void account_refresh_soon(void);
// The web API, for a request or two: false without a working account. The
// others wait until it is given back.
bool account_take(rr_rriot_t *out);
void account_give(rr_rriot_t *r);
