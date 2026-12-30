// SPDX-License-Identifier: GPL-3.0-or-later
//
// The rules follow what python-roborock (Apache-2.0) found in the maker's
// app: which model has which mop, and which feature bit stands for what.

#include "rr_model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- Models -----------------------------------------------------------------

enum {
    M_WATER = 1,       // an electronic water tank
    M_SHAKE = 2,       // a mop that vibrates
    M_SPIN = 4,        // mops that turn
    M_MAXPLUS = 8,     // Max+ suction
    M_MAXPLUS2 = 16,   // Max+, on models that only know two routes
    M_PURE = 32,       // suction can be off
    M_VIDEO = 64,
    M_ASK_ROOMS = 128, // rooms only when the robot lists feature 116
};

static const struct {
    const char *models;
    uint8_t flags;
} KINDS[] = {
    {"a120 a121 a327 a328 a311 a312 a244 a245 a306 a307 a390 a391", M_MAXPLUS | M_PURE | M_VIDEO},
    {"a388 a389", M_MAXPLUS | M_PURE},
    {"a20 a21 a143 a144 a231 a232 a236 a308 a219 a220 a287 a288 a224 a249 a243 a250 a216 a217 a86 a87 a116 a117 a136 "
     "a157 a179 a295 a296 a373 a376 a134 a135 a155 a156 a182 a184 a185 a196 a197 a225 a226 a297 a298",
     M_SPIN | M_MAXPLUS | M_PURE | M_VIDEO},
    {"a74 a75 a103 a104 a198 a199 a205 a167 a168 a325 a326 a169 a170 a100 a101 a122 a123 a293 a294 a358 a359 a404 "
     "a405 a158 a159 a186 a187 a209 a210 a246 a374 a375",
     M_SPIN | M_MAXPLUS | M_PURE},
    {"t4 s4 p5 a08 s5 c1 e2 a01 v1", M_ASK_ROOMS},
    {"a19 t6 s6 a39 a40 a33 a34", 0},
    {"p6 s5e a05 t7 a11 a37 a38", M_WATER},
    {"a360 a361", M_WATER | M_PURE},
    {"a14 a15 a23 a24 a29 a30 a76", M_SHAKE | M_PURE},
    {"a52 a64 a65 a46 a47 a66 a62 a50 a51 a94 a95 a68 a69 a70", M_SHAKE | M_MAXPLUS | M_PURE},
    {"t7p a09 a10", M_WATER | M_VIDEO},
    {"a26 a27 a96 a97 a146 a147 a278 a279", M_SHAKE | M_MAXPLUS | M_PURE | M_VIDEO},
    {"a72 a84", M_MAXPLUS2},
    {"a73 a85", M_WATER | M_MAXPLUS2},
    {"a124 a125 a139 a140", M_WATER | M_MAXPLUS2 | M_PURE},
};
// A model newer than this list: what the makers' recent ones have in common.
#define NEWER (M_SPIN | M_MAXPLUS | M_PURE)

static const struct {
    const char *model, *name;
} NAMES[] = {
    {"v1", "Mi Robot"},      {"s4", "S4"},           {"a19", "S4 Max"},      {"s5", "S5"},
    {"s5e", "S5 Max"},       {"s6", "S6"},           {"a08", "S6 Pure"},     {"a10", "S6 MaxV"},
    {"a01", "E4"},           {"a15", "S7"},          {"a27", "S7 MaxV"},     {"a62", "S7 Pro Ultra"},
    {"a65", "S7 Max Ultra"}, {"a51", "S8"},          {"a70", "S8 Pro Ultra"}, {"a97", "S8 MaxV Ultra"},
    {"a34", "Q5"},           {"a72", "Q5 Pro"},      {"a40", "Q7"},          {"a38", "Q7 Max"},
    {"a73", "Q8 Max"},       {"a75", "Q Revo"},      {"a87", "Qrevo MaxV"},  {"a101", "Q Revo Pro"},
    {"a104", "Qrevo S"},     {"a117", "Qrevo Master"}, {"a21", "Qrevo Slim"}, {"a135", "Qrevo Curv"},
    {"a187", "Qrevo Edge"},  {"a298", "Qrevo Edge 2"}, {"a306", "P30 Pro"},  {"a144", "Saros 10R"},
    {"a147", "Saros 10"},    {"a179", "Saros Z70"},
};

static const char *short_model(const char *model)
{
    const char *dot = model ? strrchr(model, '.') : NULL;
    return dot ? dot + 1 : model ? model : "";
}

const char *rr_model_name(const char *model)
{
    const char *s = short_model(model);
    for (size_t i = 0; i < sizeof(NAMES) / sizeof(NAMES[0]); i++) {
        if (strcmp(NAMES[i].model, s) == 0) {
            return NAMES[i].name;
        }
    }
    return NULL;
}

static unsigned kind_of(const char *model)
{
    const char *s = short_model(model);
    size_t n = strlen(s);
    for (size_t i = 0; n && i < sizeof(KINDS) / sizeof(KINDS[0]); i++) {
        for (const char *p = KINDS[i].models; (p = strstr(p, s)); p += n) {
            if ((p == KINDS[i].models || p[-1] == ' ') && (!p[n] || p[n] == ' ')) {
                return KINDS[i].flags;
            }
        }
    }
    return NEWER;
}

static const char *const CAP_NAMES[] = {
#define X(id, name) name,
    RR_CAPS(X)
#undef X
};

const char *rr_cap_name(rr_cap_ix_t i)
{
    return i < RR_CAP_COUNT ? CAP_NAMES[i] : "";
}

// Bit n of the hex number, counted from its end.
static bool more(const char *hex, int n)
{
    size_t len = hex ? strlen(hex) : 0;
    if ((size_t)n / 4 >= len) {
        return false;
    }
    char c = hex[len - 1 - (size_t)n / 4];
    int v = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : 0;
    return v >> (n % 4) & 1;
}

static bool listed(const rr_features_t *f, int id)
{
    for (int i = 0; i < f->n_ids; i++) {
        if (f->ids[i] == id) {
            return true;
        }
    }
    return false;
}

static void add(uint16_t *list, uint8_t *n, int code)
{
    if (*n < RR_CODES_MAX) {
        list[(*n)++] = (uint16_t)code;
    }
}

void rr_model_read(const rr_features_t *f, rr_model_t *out)
{
    memset(out, 0, sizeof(*out));
    const unsigned k = kind_of(f->model);
    const uint32_t low = (uint32_t)f->features, high = (uint32_t)(f->features >> 32);
#define LOW(n) (low >> (n) & 1)
#define HIGH(n) (high >> (n) & 1)
#define MORE(n) more(f->more, n)
    const bool roller = MORE(128), smart = MORE(55), slider = MORE(106);
    const bool route = (k & (M_SHAKE | M_SPIN)) || LOW(18) || roller;
    const bool custom = (k & (M_SHAKE | M_SPIN)) || roller;
    const bool pure = k & M_PURE;
    // Docks: 0 only charges, 1 and 5 empty the dustbin, 2 washes the mop,
    // 3 does both, and every later one dries it too.
    const bool dock = f->dock > 0, collects = f->dock == 1 || f->dock == 5;
    const bool dust = dock && f->dock != 2, wash = dock && !collects, dry = wash && f->dock > 3;

    uint32_t c = RR_CAP_REMOTE;
#define CAP(cond, id) c |= (cond) ? RR_CAP_##id : 0
    CAP(!(k & M_ASK_ROOMS) || listed(f, 116), ROOMS);
    CAP((k & (M_WATER | M_SHAKE | M_SPIN)) || roller, MOP);
    CAP(pure && (c & RR_CAP_MOP), MOP_ONLY);
    CAP(route, ROUTE);
    CAP(custom, CUSTOM);
    CAP(smart, SMART);
    CAP(slider, SLIDER);
    CAP(MORE(93), SEQUENCE);
    CAP(LOW(3) && (k & M_VIDEO || k == NEWER), CAMERA);
    CAP(dust, DUST);
    CAP(wash, WASH);
    CAP(dry || (wash && HIGH(15)), DRY);
    CAP(LOW(9), CARPET);
    CAP(LOW(8), CHILD_LOCK);
    CAP(listed(f, 119), LED);
    CAP(LOW(24), FLOW_LED);
    CAP(LOW(27), COLLISION);
    CAP(HIGH(13), VALLEY);
    CAP(MORE(1), PROGRESS);
    CAP(MORE(15) && !MORE(34), SUPER_WASH);
    CAP(MORE(34), SMART_WASH);
    out->caps = c;

    for (int code = 101; code <= 104; code++) {
        add(out->fan, &out->n_fan, code);
    }
    if (k & (M_MAXPLUS | M_MAXPLUS2)) {
        add(out->fan, &out->n_fan, 108);
    }
    add(out->fan, &out->n_fan, 105); // gentle, or off where the robot can mop alone
    if (c & RR_CAP_MOP) {
        add(out->water, &out->n_water, 200);
        if (slider) {
            static const uint8_t STEPS[] = {221, 225, 230, 235, 240, 245, 250};
            for (size_t i = 0; i < sizeof(STEPS); i++) {
                add(out->water, &out->n_water, STEPS[i]);
            }
        } else {
            for (int code = 201; code <= 203; code++) {
                add(out->water, &out->n_water, code);
            }
            if ((k & M_SHAKE) && MORE(45)) {
                add(out->water, &out->n_water, 208);
            }
        }
    }
    if (route && (k & M_MAXPLUS2)) {
        add(out->route, &out->n_route, 304);
        add(out->route, &out->n_route, 300);
    } else if (route) {
        if (MORE(8)) {
            add(out->route, &out->n_route, 304);
        }
        add(out->route, &out->n_route, 300);
        if (!MORE(108)) {
            add(out->route, &out->n_route, 301);
        }
        if (HIGH(9)) {
            add(out->route, &out->n_route, 303);
        }
    }
}

// ---- How it cleans -------------------------------------------------------------

static const char *const MODE_NAMES[] = {"vacuum", "vacuum_mop", "mop", "custom", "smart", ""};

const char *rr_mode_name(rr_mode_t m)
{
    return MODE_NAMES[m <= RR_MODES ? m : RR_MODES];
}

rr_mode_t rr_mode_from_name(const char *name)
{
    for (int i = 0; name && i < RR_MODES; i++) {
        if (strcmp(MODE_NAMES[i], name) == 0) {
            return (rr_mode_t)i;
        }
    }
    return RR_MODE_UNKNOWN;
}

bool rr_mode_has(const rr_model_t *m, rr_mode_t mode)
{
    static const uint32_t NEEDS[] = {[RR_VACUUM] = 0, [RR_VACUUM_MOP] = RR_CAP_MOP, [RR_MOP] = RR_CAP_MOP_ONLY,
                                     [RR_CUSTOM] = RR_CAP_CUSTOM, [RR_SMART] = RR_CAP_SMART};
    return mode < RR_MODES && (m->caps & NEEDS[mode]) == NEEDS[mode];
}

rr_mode_t rr_mode_of(const rr_model_t *m, int fan, int water, int route)
{
    if (fan == 110 || water == 209 || route == 306) {
        return RR_SMART;
    }
    if (fan == 106 || water == 204 || route == 302) {
        return RR_CUSTOM;
    }
    if (!(m->caps & RR_CAP_MOP) || water == 200) {
        return RR_VACUUM;
    }
    if (water < 0) {
        return RR_MODE_UNKNOWN;
    }
    return fan == 105 && (m->caps & RR_CAP_MOP_ONLY) ? RR_MOP : RR_VACUUM_MOP;
}

static bool has(const uint16_t *list, int n, int code)
{
    for (int i = 0; i < n; i++) {
        if (list[i] == code) {
            return true;
        }
    }
    return false;
}

void rr_mode_codes(const rr_model_t *m, rr_mode_t mode, int *fan, int *water, int *route)
{
    if (mode == RR_CUSTOM || mode == RR_SMART) {
        *fan = mode == RR_CUSTOM ? 106 : 110;
        *water = mode == RR_CUSTOM ? 204 : 209;
        *route = mode == RR_CUSTOM ? 302 : 306;
    } else {
        const bool slider = m->caps & RR_CAP_SLIDER;
        const bool wet = *water != 200 && (slider ? *water > 220 && *water <= 250 : has(m->water, m->n_water, *water));
        if (mode == RR_MOP) {
            *fan = 105;
        } else if (*fan == 105 || !has(m->fan, m->n_fan, *fan)) {
            *fan = 102;
        }
        *water = mode == RR_VACUUM ? 200 : wet ? *water : slider ? 235 : 202;
        if (mode == RR_VACUUM || !has(m->route, m->n_route, *route)) {
            *route = 300;
        }
    }
    if (!(m->caps & RR_CAP_MOP)) {
        *water = -1;
    }
    if (!(m->caps & RR_CAP_ROUTE)) {
        *route = -1;
    }
}

// The strengths among a robot's suction codes, weakest first.
static int strengths(const rr_model_t *m, int out[RR_CODES_MAX])
{
    int n = 0;
    if (!(m->caps & RR_CAP_MOP_ONLY) && has(m->fan, m->n_fan, 105)) {
        out[n++] = 105;
    }
    for (int i = 0; i < m->n_fan; i++) {
        if (m->fan[i] != 105) {
            out[n++] = m->fan[i];
        }
    }
    return n;
}

int rr_fan_percent(const rr_model_t *m, int fan)
{
    int list[RR_CODES_MAX], n = strengths(m, list);
    for (int i = 0; i < n; i++) {
        if (list[i] == fan) {
            return (100 * (i + 1) + n / 2) / n;
        }
    }
    return -1;
}

int rr_fan_from_percent(const rr_model_t *m, int percent)
{
    int list[RR_CODES_MAX], n = strengths(m, list);
    int i = (percent * n + 99) / 100;
    return n ? list[i < 1 ? 0 : i > n ? n - 1 : i - 1] : 102;
}

// ---- What it is doing -------------------------------------------------------------

static const char *const PHASE_NAMES[] = {
    [RR_OFFLINE] = "offline",   [RR_IDLE] = "idle",         [RR_CLEANING] = "cleaning", [RR_PAUSED] = "paused",
    [RR_RETURNING] = "returning", [RR_CHARGING] = "charging", [RR_CHARGED] = "charged", [RR_EMPTYING] = "emptying",
    [RR_WASHING] = "washing",   [RR_DRYING] = "drying",     [RR_MAPPING] = "mapping",   [RR_GOING] = "going",
    [RR_DRIVEN] = "driven",     [RR_BUSY] = "busy",         [RR_ERROR] = "error",
};

const char *rr_phase_name(rr_phase_t p)
{
    return p < RR_PHASES ? PHASE_NAMES[p] : "";
}

bool rr_phase_docked(rr_phase_t p)
{
    return p == RR_CHARGING || p == RR_CHARGED || p == RR_EMPTYING || p == RR_WASHING || p == RR_DRYING;
}

static rr_phase_t phase_of(int state, int battery, bool drying, int error)
{
    switch (state) {
    case 2: case 3:
        return RR_IDLE;
    case 5: case 11: case 17: case 18: case 6301: case 6302: case 6303: case 6304: case 6305: case 6306: case 6307:
    case 6308: case 6309:
        return RR_CLEANING;
    case 10:
        return RR_PAUSED;
    case 6: case 15: case 26: case 6310: // 26, 6310: to wash the mop, then on
        return RR_RETURNING;
    case 8: case 100:
        return drying ? RR_DRYING : state == 100 || battery >= 100 ? RR_CHARGED : RR_CHARGING;
    case 22:
        return RR_EMPTYING;
    case 23: case 25:
        return RR_WASHING;
    case 202:
        return RR_DRYING;
    case 29:
        return RR_MAPPING;
    case 16:
        return RR_GOING;
    case 4: case 7: case 39:
        return RR_DRIVEN;
    case 9: case 12:
        return RR_ERROR;
    case 101:
        return RR_OFFLINE;
    default:
        return error ? RR_ERROR : RR_BUSY;
    }
}

static int num(const cJSON *o, const char *key, int def)
{
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsNumber(it) ? it->valueint : def;
}

// Two bits for each part of the dock: 1 asks for a look, 2 is all right. A
// dock that has none of them says 0 for all.
static rr_tank_t tank(int dss, int shift)
{
    return dss <= 0 ? RR_TANK_UNKNOWN : (dss >> shift & 3) == 1 ? RR_TANK_CHECK : RR_TANK_OK;
}

bool rr_status_read(const cJSON *result, rr_status_t *out)
{
    const cJSON *o = cJSON_IsArray(result) ? result->child : result;
    if (!cJSON_IsObject(o) || !cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(o, "state"))) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->state = num(o, "state", 0);
    out->battery = num(o, "battery", -1);
    out->error = num(o, "error_code", 0);
    out->dock_error = num(o, "dock_error_status", 0);
    out->fan = num(o, "fan_power", -1);
    out->water = num(o, "water_box_mode", -1);
    out->route = num(o, "mop_mode", -1);
    out->cleaning = num(o, "in_cleaning", 0);
    out->dock = num(o, "dock_type", -1);
    int map = num(o, "map_status", 63 << 2) >> 2;
    out->map = map == 63 ? -1 : map;
    out->progress = num(o, "clean_percent", -1);
    const cJSON *area = cJSON_GetObjectItemCaseSensitive(o, "clean_area"); // mm2
    out->area_cm2 = cJSON_IsNumber(area) && area->valuedouble > 0 ? (uint32_t)(area->valuedouble / 100) : 0;
    int time = num(o, "clean_time", 0);
    out->time_s = time > 0 ? (uint32_t)time : 0;
    out->mop_on = num(o, "water_box_carriage_status", 0) > 0;
    out->locked = num(o, "lock_status", 0) > 0;
    int dss = num(o, "dss", 0);
    out->clean_water = tank(dss, 2);
    out->dirty_water = tank(dss, 4);
    out->dust_bag = tank(dss, 6);
    static const rr_tank_t FLUID[] = {RR_TANK_UNKNOWN, RR_TANK_CHECK, RR_TANK_OK, RR_TANK_UNKNOWN};
    out->fluid = FLUID[dss > 0 ? dss >> 10 & 3 : 0];
    out->phase = phase_of(out->state, out->battery, num(o, "dry_status", 0) > 0, out->error);
    return true;
}

// ---- Parts -----------------------------------------------------------------------

static const rr_part_info_t PARTS[] = {
    [RR_PART_MAIN_BRUSH] = {"main_brush", "main_brush_work_time", 300 * 3600, false},
    [RR_PART_SIDE_BRUSH] = {"side_brush", "side_brush_work_time", 200 * 3600, false},
    [RR_PART_FILTER] = {"filter", "filter_work_time", 150 * 3600, false},
    [RR_PART_SENSORS] = {"sensors", "sensor_dirty_time", 30 * 3600, false},
    [RR_PART_STRAINER] = {"strainer", "strainer_work_times", 150, true},
    [RR_PART_DOCK_BRUSH] = {"dock_brush", "cleaning_brush_work_times", 300, true},
    [RR_PART_DUST_BAG] = {"dust_bag", "dust_collection_work_times", 90, true},
    [RR_PART_ROLLER] = {"roller", "moproller_work_time", 300 * 3600, false},
};

const rr_part_info_t *rr_part_info(rr_part_t p)
{
    return p < RR_PARTS ? &PARTS[p] : NULL;
}

bool rr_parts_read(const cJSON *result, int left[RR_PARTS])
{
    const cJSON *o = cJSON_IsArray(result) ? result->child : result;
    if (!cJSON_IsObject(o)) {
        return false;
    }
    bool any = false;
    for (int i = 0; i < RR_PARTS; i++) {
        const cJSON *it = cJSON_GetObjectItemCaseSensitive(o, PARTS[i].key);
        left[i] = -1;
        if (cJSON_IsNumber(it) && it->valuedouble >= 0) {
            double used = it->valuedouble / PARTS[i].life;
            left[i] = used >= 1 ? 0 : (int)(100 - used * 100 + 0.5);
            any = true;
        }
    }
    return any;
}

// ---- Commands -------------------------------------------------------------------------

static bool in_words(const char *words, const char *word)
{
    size_t n = strlen(word);
    for (const char *p = words; n && (p = strstr(p, word)); p += n) {
        if ((p == words || p[-1] == ' ') && (!p[n] || p[n] == ' ')) {
            return true;
        }
    }
    return false;
}

bool rr_method_ok(const char *method)
{
    static const char NEVER[] =
        "app_delete_wifi app_factory_reset factory_reset del_map reset_map use_new_map use_old_map recover_map "
        "recover_multi_map manual_segment_map save_furnitures set_homesec_password reset_homesec_password "
        "enable_homesec_voice user_upload_log enable_log_upload matter.reset del_clean_record del_clean_record_map_v2 "
        "del_fluid_record set_fds_endpoint set_timezone miIO.config_router miIO.ota miIO.reboot miIO.restore reboot "
        "dnld_install_sound upload_photo upload_data_for_debug_mode set_mop_motor_status start_edit_map end_edit_map "
        "save_map merge_segment split_segment name_segment name_multi_map manual_bak_map "
        "set_switch_map_mode";
    size_t n = strlen(method);
    if (!n || n > 47) {
        return false;
    }
    for (const char *p = method; *p; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_' ||
              *p == '.')) {
            return false;
        }
    }
    return strncmp(method, "miIO.", 5) != 0 && !in_words(NEVER, method);
}

bool rr_method_once(const char *method)
{
    static const char ONCE[] = "app_rc_move app_rc_start app_rc_stop app_rc_end find_me test_sound_volume "
                               "check_homesec_password start_camera_preview "
                               "set_server_timer app_start app_segment_clean app_zoned_clean app_goto_target app_spot";
    return in_words(ONCE, method);
}

bool rr_method_video(const char *method)
{
    static const char VIDEO[] = "check_homesec_password get_homesec_connect_status start_camera_preview "
                                "stop_camera_preview switch_video_quality get_turn_server send_sdp_to_robot "
                                "get_device_sdp send_ice_to_robot get_device_ice start_voice_chat stop_voice_chat";
    return in_words(VIDEO, method);
}
