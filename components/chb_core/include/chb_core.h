// SPDX-License-Identifier: GPL-3.0-or-later
//
// The robots of the bridge: which ones it has, what each is doing, and
// everything that can be asked of them. The web page, HomeKit, Matter and
// MQTT all work through this interface and know nothing of the protocol.
//
// Every function may be called from any task. Those marked "waits" block
// until the robot or the cloud answers, so not from the HTTP server's own
// task or a HomeKit or Matter callback; the others return at once.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_err.h"
#include "rr_model.h"
#include "rr_sched.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CHB_VACS_MAX 6
#define CHB_ID_LEN 40    // Roborock's device ID, with its NUL
#define CHB_NAME_LEN 64  // UTF-8
#define CHB_ROOMS_MAX 32
#define CHB_SCENES_MAX 24

// ---- Robots ----------------------------------------------------------------

typedef struct {
    uint16_t id;         // the segment number the robot knows it by
    char name[40];       // from the app; "Room 17" when it has none
} chb_room_t;

typedef struct {
    int n;
    chb_room_t room[CHB_ROOMS_MAX];
} chb_rooms_t;

// What HomeKit shows beside the robot itself, chosen by the person.
#define CHB_SHOWS(X)                                                           \
    X(ROOMS, "rooms")       /* a fan for each room */                          \
    X(SCENES, "scenes")     /* a switch for each routine */                    \
    X(DOCK, "dock")         /* switches: return to the dock, */                \
    X(LOCATE, "locate")     /* make a sound, */                                \
    X(DUST, "dust")         /* empty the dustbin, */                           \
    X(WASH, "wash")         /* wash the mop, */                                \
    X(DRY, "dry")           /* dry it */                                       \
    X(IS_CLEANING, "is_cleaning") /* sensors: cleaning, */                     \
    X(IS_DOCKED, "is_docked")     /* on the dock, */                           \
    X(IS_DONE, "is_done")         /* a clean finished within the last minute, */ \
    X(IS_STUCK, "is_stuck")       /* it needs help */                          \
    X(CARE, "care")         /* the filter's life, as HomeKit shows it */

typedef enum {
#define X(id, name) CHB_SHOW_IX_##id,
    CHB_SHOWS(X)
#undef X
    CHB_SHOW_COUNT
} chb_show_ix_t;
enum {
#define X(id, name) CHB_SHOW_##id = 1u << CHB_SHOW_IX_##id,
    CHB_SHOWS(X)
#undef X
};
const char *chb_show_name(chb_show_ix_t i);
// Those that make sense for a robot with these RR_CAP_* bits.
uint32_t chb_show_possible(uint32_t caps);

typedef struct {
    // Fixed while the bridge has the robot
    char id[CHB_ID_LEN];
    char model[40];          // "roborock.vacuum.a27"
    char serial[32];         // may be empty
    char slug[33];           // its part of MQTT topics
    uint16_t aid;            // its HomeKit accessory ID, never reused
    // Changes seldom; an event CHB_EV_INFO follows
    char name[CHB_NAME_LEN];
    char firmware[24];
    char ip[16];             // "" until it is found on the home network
    uint32_t show;           // CHB_SHOW_* chosen for HomeKit
    rr_model_t can;          // its RR_CAP_* and the codes it takes
    bool shared;             // someone else's robot, shared with this account
    // Changes all the time; CHB_EV_STATE
    rr_status_t st;          // st.phase is RR_OFFLINE while it doesn't answer
    bool seen;               // a status was read since the bridge started
    bool local;              // the last answer came over the home network
    uint32_t seen_s;         // when, in seconds since the bridge started
    int room;                // the room it is cleaning, 0 unknown
    int parts[RR_PARTS];     // percent left, -1: not reported
    uint32_t done_s;         // when a clean last ended well, 0: not since the start
} chb_vac_t;

int chb_core_vacs(char ids[CHB_VACS_MAX][CHB_ID_LEN]); // in the order they were added
bool chb_core_vac(const char *id, chb_vac_t *out);
bool chb_core_vac_by_slug(const char *slug, chb_vac_t *out);
void chb_core_rooms(const char *id, chb_rooms_t *out); // of the map in use

esp_err_t chb_core_rename(const char *id, const char *name); // "" takes the app's name again
esp_err_t chb_core_set_show(const char *id, uint32_t show);  // HomeKit follows within seconds
esp_err_t chb_core_remove(const char *id);

// ---- Commands ------------------------------------------------------------------
//
// They are sent, and the state read again a moment later; `false` when the
// robot isn't there, doesn't answer now, or can't do that. What went wrong
// afterwards comes as CHB_EV_REFUSED.

typedef enum {
    CHB_DO_START,     // the whole home; continues what was paused
    CHB_DO_PAUSE,
    CHB_DO_RESUME,    // what was paused; nothing otherwise
    CHB_DO_STOP,
    CHB_DO_DOCK,      // stops first when it is cleaning
    CHB_DO_LOCATE,    // it makes a sound
    CHB_DO_SPOT,      // cleans around where it stands
    CHB_DO_DUST, CHB_DO_DUST_STOP,
    CHB_DO_WASH, CHB_DO_WASH_STOP,
    CHB_DO_DRY, CHB_DO_DRY_STOP,
    CHB_DOS
} chb_do_t;
const char *chb_do_name(chb_do_t what);  // "start", "dust_stop" ...
chb_do_t chb_do_from_name(const char *name); // CHB_DOS when there is none

bool chb_core_do(const char *id, chb_do_t what);
// Rooms by their number, in this order; repeat 1..3, 0 for the robot's own.
bool chb_core_clean_rooms(const char *id, const uint16_t *rooms, int n, int repeat);
bool chb_core_set_mode(const char *id, rr_mode_t mode);
// Codes from chb_vac_t.can; -1 leaves that one as it is.
bool chb_core_set_codes(const char *id, int fan, int water, int route);

// ---- Anything else the robot understands ---------------------------------------

typedef enum {
    CHB_RPC_OK,
    CHB_RPC_REFUSED,     // the robot said no; `out` holds what it said
    CHB_RPC_UNKNOWN,     // it doesn't know that method
    CHB_RPC_TIMEOUT,     // no answer
    CHB_RPC_OFFLINE,     // no connection to it
    CHB_RPC_BLOCKED,     // a method the bridge never passes on
    CHB_RPC_NO_ROBOT,
    CHB_RPC_NO_MEMORY,
} chb_rpc_t;
const char *chb_rpc_name(chb_rpc_t r); // "ok", "refused" ...

// Waits, 10 s for each way it tries. `params` is JSON text, NULL for none.
// *out, to be freed by the caller, is the result, or the error for
// CHB_RPC_REFUSED; it may be NULL.
chb_rpc_t chb_core_rpc(const char *id, const char *method, const char *params, cJSON **out);

// ---- Schedules --------------------------------------------------------------------
//
// The robot starts them by itself, without the bridge. All wait, a minute
// at worst: newer robots need the cloud for theirs, see rr_sched.h.

typedef enum {
    CHB_SCHED_OK,
    CHB_SCHED_ROBOT,     // what the robot did instead is in `rpc` and `said`
    CHB_SCHED_ACCOUNT,   // needs a working sign-in
    CHB_SCHED_CLOUD,     // the cloud didn't answer, or refused
    CHB_SCHED_GONE,      // no such schedule
    CHB_SCHED_FIXED,     // a form the bridge doesn't change
    CHB_SCHED_FULL,
    CHB_SCHED_NO_MEMORY,
} chb_sched_t;

typedef struct {
    chb_sched_t r;
    chb_rpc_t rpc;
    cJSON *said;         // cJSON_Delete(); may be NULL
} chb_sched_res_t;

chb_sched_res_t chb_core_scheds(const char *id, rr_scheds_t *out); // then rr_scheds_free()
// A new one when s->id is "", else a change of that one; `more`, `wire` and
// `job` are looked up. Its name is another one afterwards.
chb_sched_res_t chb_core_sched_set(const char *id, const rr_sched_t *s);
chb_sched_res_t chb_core_sched_turn(const char *id, const char *sched, bool on);
chb_sched_res_t chb_core_sched_remove(const char *id, const char *sched);

// ---- Maps -------------------------------------------------------------------------

typedef struct {
    uint8_t *gz;       // the robot's map file, gzipped; free()
    size_t len;
    uint32_t seq;      // grows with every map
    uint32_t age_s;
} chb_map_t;

typedef enum {
    CHB_MAP_NONE,      // none was read yet
    CHB_MAP_READING,
    CHB_MAP_OK,
    CHB_MAP_BUSY,      // the robot sends it to someone else, most often the app
    CHB_MAP_OFFLINE,   // no connection through the cloud, the only way for maps
} chb_map_state_t;

// The newest map, unless its seq is `have`. Asking keeps new ones coming
// for the next 30 s: every 5 s while the robot moves, else every 30 s.
// Each new one is announced with CHB_EV_MAP. False when there is no newer.
bool chb_core_map(const char *id, uint32_t have, chb_map_t *out, chb_map_state_t *state);
// Waits. The map of a past clean, named by the time it began.
chb_rpc_t chb_core_record_map(const char *id, uint32_t begin, chb_map_t *out);

// ---- Routines ------------------------------------------------------------------------

typedef struct {
    uint32_t id;
    char name[CHB_NAME_LEN];
    uint8_t vacs;        // bit i: the robot chb_core_vacs() lists at i
} chb_scene_t;

int chb_core_scenes(chb_scene_t out[CHB_SCENES_MAX]);
bool chb_core_scene_run(uint32_t id); // through the cloud

// ---- Account --------------------------------------------------------------------------

typedef enum {
    CHB_ACC_NONE,
    CHB_ACC_OK,
    CHB_ACC_EXPIRED,     // the cloud no longer takes the sign-in
} chb_acc_state_t;

typedef struct {
    chb_acc_state_t state;
    char email[96];
    char region[8];      // "us", "eu", "cn", "ru"
    bool cloud;          // connected to the cloud now
} chb_account_t;
void chb_core_account(chb_account_t *out);

typedef enum {
    CHB_SIGN_OK,
    CHB_SIGN_CODE_SENT,
    CHB_SIGN_REJECTED,      // wrong password, or no such account there
    CHB_SIGN_CODE_WRONG,    // wrong, or too old
    CHB_SIGN_TOO_MANY,      // codes asked for too often
    CHB_SIGN_TERMS,         // new terms wait to be accepted in the app
    CHB_SIGN_UNREACHABLE,
    CHB_SIGN_FAILED,        // the cloud said something else: `detail`
    CHB_SIGN_NO_MEMORY,
} chb_sign_t;
const char *chb_sign_name(chb_sign_t r); // "ok", "code_sent" ...

// These wait, up to a minute. `region` is "" to find the account's own.
chb_sign_t chb_core_send_code(const char *email, const char *region, char *detail, size_t detail_len);
chb_sign_t chb_core_sign_in_code(const char *email, const char *code, char *detail, size_t detail_len);
chb_sign_t chb_core_sign_in_password(const char *email, const char *password, const char *region, char *detail,
                                     size_t detail_len);
void chb_core_sign_out(bool forget_vacs);

// The robots of the account.
typedef struct {
    char id[CHB_ID_LEN];
    char name[CHB_NAME_LEN];
    char model[40];
    bool shared, online, added;
    enum { CHB_FIT_OK, CHB_FIT_OTHER_PROTOCOL, CHB_FIT_NOT_A_VACUUM } fit;
} chb_found_t;
// Waits when `refresh`; -1 when the cloud didn't answer.
int chb_core_found(chb_found_t *out, int max, bool refresh);
esp_err_t chb_core_add(const char *id); // ESP_ERR_NO_MEM: CHB_VACS_MAX are there

// ---- Events ------------------------------------------------------------------------------

typedef enum {
    CHB_EV_LIST,      // a robot was added or removed; id ""
    CHB_EV_INFO,
    CHB_EV_STATE,
    CHB_EV_ROOMS,
    CHB_EV_MAP,
    CHB_EV_SCENES,    // id ""
    CHB_EV_ACCOUNT,   // id ""
    CHB_EV_REFUSED,   // `text` is the command that was refused
} chb_event_t;

// Called from the core's task: return at once, and take a fresh copy with
// chb_core_vac(). Up to 6 listeners, never removed.
typedef void (*chb_event_cb)(chb_event_t ev, const char *id, const char *text, void *ctx);
void chb_core_subscribe(chb_event_cb cb, void *ctx);

// ---- The bridge ------------------------------------------------------------------------------

esp_err_t chb_core_init(void);   // reads the settings; before anything above
esp_err_t chb_core_start(void);  // begins to connect
void chb_core_network_up(void);
// While a page is open the state is read more often.
void chb_core_watch(bool watching);
void chb_core_alloc_failed(void);
// Robots that answer over the home network now, their IDs separated by
// commas: an update checks that they do so again.
void chb_core_local_ids(char *out, size_t len);

#ifdef __cplusplus
}
#endif
