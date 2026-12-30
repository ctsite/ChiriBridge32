// SPDX-License-Identifier: GPL-3.0-or-later

#include "chb_mqtt_rules.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

// ---- Topics -----------------------------------------------------------------

bool mqr_name_ok(const char *s, size_t max)
{
    if (!s) {
        return false;
    }
    size_t n = strlen(s);
    if (n == 0 || n > max) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

const char *mqr_prefix(const char *stored)
{
    return mqr_name_ok(stored, MQR_PREFIX_MAX) ? stored : "chiri";
}

void mqr_topic(const char *stored, const char *prefix, const char *bridge_id, char *out, size_t len)
{
    if (mqr_name_ok(stored, MQR_TOPIC_MAX)) {
        snprintf(out, len, "%s", stored);
    } else {
        snprintf(out, len, "%s_%s", mqr_prefix(prefix), bridge_id ? bridge_id : "");
    }
}

bool mqr_split_cmnd(const char *topic, const char *device, char *robot, size_t robot_len, const char **cmd)
{
    if (!topic || !device || !device[0] || strncmp(topic, "cmnd/", 5) != 0) {
        return false;
    }
    const char *p = topic + 5;
    size_t dn = strlen(device);
    if (strncmp(p, device, dn) != 0 || p[dn] != '/') {
        return false;
    }
    p += dn + 1;
    const char *slash = strchr(p, '/');
    if (!slash) {
        robot[0] = '\0';
        *cmd = p;
        return p[0];
    }
    size_t n = (size_t)(slash - p);
    if (n == 0 || n >= robot_len || !slash[1] || strchr(slash + 1, '/')) {
        return false;
    }
    memcpy(robot, p, n);
    robot[n] = '\0';
    *cmd = slash + 1;
    return true;
}

// ---- Small helpers ------------------------------------------------------------

uint32_t mqr_hash(uint32_t h, const void *data, size_t len)
{
    const uint8_t *p = data;
    for (size_t i = 0; i < len; i++) {
        h = (h ^ p[i]) * 16777619u;
    }
    return h;
}

void mqr_lower(char *out, size_t len, const char *in)
{
    size_t i = 0;
    for (; in[i] && i + 1 < len; i++) {
        out[i] = (char)tolower((unsigned char)in[i]);
    }
    out[i] = '\0';
}

// Digits only, as many as a 32-bit number has; -1 for anything else.
static int64_t number_of(const char *s)
{
    int64_t v = 0;
    size_t n = 0;
    for (; s[n] >= '0' && s[n] <= '9' && n < 11; n++) {
        v = v * 10 + (s[n] - '0');
    }
    return n == 0 || s[n] || v > UINT32_MAX ? -1 : v;
}

// ---- Names ---------------------------------------------------------------------

typedef struct {
    uint16_t code;
    const char *name;
} name_t;

static const name_t FANS[] = {{101, "quiet"},  {102, "balanced"}, {103, "turbo"}, {104, "max"},
                              {105, "gentle"}, {106, "custom"},   {108, "max_plus"}, {110, "smart"}};
static const name_t WATERS[] = {{200, "off"},    {201, "low"},         {202, "medium"},  {203, "high"},
                                {204, "custom"}, {207, "custom_flow"}, {208, "extreme"}, {209, "smart"}};
static const name_t ROUTES[] = {{300, "standard"},  {301, "deep"}, {302, "custom"},
                                {303, "deep_plus"}, {304, "fast"}, {306, "smart"}};

static const struct {
    const name_t *list;
    size_t n;
} KINDS[] = {
    [MQR_FAN] = {FANS, COUNT(FANS)},
    [MQR_WATER] = {WATERS, COUNT(WATERS)},
    [MQR_ROUTE] = {ROUTES, COUNT(ROUTES)},
};

// Water in 30 steps
#define STEP_1 221
#define STEP_30 250

static const char *name_in(const name_t *list, size_t n, int code)
{
    for (size_t i = 0; i < n; i++) {
        if (list[i].code == code) {
            return list[i].name;
        }
    }
    return NULL;
}

const char *mqr_code_name(mqr_kind_t kind, uint32_t caps, int code, char buf[MQR_NAME_LEN])
{
    if (kind == MQR_FAN && code == 105 && (caps & RR_CAP_MOP_ONLY)) {
        return "off";
    }
    const char *name = name_in(KINDS[kind].list, KINDS[kind].n, code);
    if (!name) {
        const bool step = kind == MQR_WATER && code >= STEP_1 && code <= STEP_30;
        snprintf(buf, MQR_NAME_LEN, "%d", step ? code - STEP_1 + 1 : code);
        name = buf;
    }
    return name;
}

int mqr_code_from_name(mqr_kind_t kind, const char *name)
{
    if (kind == MQR_FAN && strcasecmp(name, "off") == 0) {
        return 105;
    }
    for (size_t i = 0; i < KINDS[kind].n; i++) {
        if (strcasecmp(KINDS[kind].list[i].name, name) == 0) {
            return KINDS[kind].list[i].code;
        }
    }
    const int64_t v = number_of(name);
    if (kind == MQR_WATER && v >= 1 && v <= STEP_30 - STEP_1 + 1) {
        return STEP_1 - 1 + (int)v;
    }
    return v >= 100 && v < 1000 ? (int)v : -1;
}

int mqr_codes(const rr_model_t *can, mqr_kind_t kind, uint16_t out[MQR_CODES_MAX])
{
    if (kind == MQR_WATER && can->n_water && (can->caps & RR_CAP_SLIDER)) {
        int n = 0;
        out[n++] = 200;
        for (int code = STEP_1; code <= STEP_30; code++) {
            out[n++] = (uint16_t)code;
        }
        return n;
    }
    const uint16_t *list = kind == MQR_FAN ? can->fan : kind == MQR_WATER ? can->water : can->route;
    const int n = kind == MQR_FAN ? can->n_fan : kind == MQR_WATER ? can->n_water : can->n_route;
    memcpy(out, list, (size_t)n * sizeof(*list));
    return n;
}

bool mqr_takes_code(const rr_model_t *can, mqr_kind_t kind, int code)
{
    uint16_t list[MQR_CODES_MAX];
    const int n = mqr_codes(can, kind, list);
    for (int i = 0; i < n; i++) {
        if (list[i] == code) {
            return true;
        }
    }
    return false;
}

// What the maker's app tells about each number, in a word or three.
static const name_t ERRORS[] = {
    {1, "lidar_blocked"},
    {2, "bumper_stuck"},
    {3, "wheels_suspended"},
    {4, "cliff_sensor_error"},
    {5, "main_brush_jammed"},
    {6, "side_brush_jammed"},
    {7, "wheels_jammed"},
    {8, "robot_trapped"},
    {9, "no_dustbin"},
    {10, "filter_error"}, // wet or blocked
    {11, "magnetic_field"},
    {12, "low_battery"},
    {13, "charging_error"},
    {14, "battery_error"},
    {15, "wall_sensor_dirty"},
    {16, "robot_tilted"},
    {17, "side_brush_error"},
    {18, "fan_error"},
    {19, "dock_no_power"},
    {20, "floor_sensor_dirty"},
    {21, "vertical_bumper_pressed"},
    {22, "dock_locator_error"},
    {23, "return_to_dock_failed"},
    {24, "no_go_zone"},
    {25, "camera_error"},
    {26, "wall_sensor_error"},
    {27, "mop_lift_jammed"},
    {28, "robot_on_carpet"},
    {29, "filter_blocked"},
    {30, "invisible_wall"},
    {31, "cannot_cross_carpet"},
    {32, "internal_error"},
    {34, "dock_duct_blocked"},
    {35, "dock_voltage_error"},
    {36, "wash_roller_jammed"},
    {37, "wash_roller_not_lowered"},
    {38, "clean_water_tank"},
    {39, "dirty_water_tank"},
    {40, "dock_strainer_missing"},
    {41, "clean_water_empty"},
    {42, "dock_strainer_error"},
    {43, "positioning_button_error"},
    {44, "dock_strainer_dirty"},
    {45, "wash_roller_jammed"},
    {48, "water_supply_error"},
    {49, "water_drain_error"},
    {51, "temperature_protection"},
    {52, "wash_tray_error"},
    {53, "wash_tray_full"},
    {54, "mop_mount_dropped"},
    {55, "check_wash_tray"},
    {56, "audio_error"},
};
static const name_t DOCK_ERRORS[] = {
    {32, "no_dustbin_or_filter"}, {33, "fan_error"},        {34, "duct_blocked"}, {35, "voltage_error"},
    {38, "clean_water_empty"},    {39, "dirty_water_full"}, {42, "brush_jammed"}, {44, "strainer_blocked"},
    {46, "no_dustbin"},           {53, "wash_tray_full"},
};

static const char *error_in(const name_t *list, size_t n, int error, char buf[MQR_NAME_LEN])
{
    const char *name = error ? name_in(list, n, error) : "none";
    if (!name) {
        snprintf(buf, MQR_NAME_LEN, "error_%d", error);
        name = buf;
    }
    return name;
}

const char *mqr_error_name(int error, char buf[MQR_NAME_LEN])
{
    return error_in(ERRORS, COUNT(ERRORS), error, buf);
}

const char *mqr_dock_error_name(int error, char buf[MQR_NAME_LEN])
{
    return error_in(DOCK_ERRORS, COUNT(DOCK_ERRORS), error, buf);
}

const char *mqr_ha_state(rr_phase_t phase)
{
    switch (phase) {
    case RR_CLEANING:
    case RR_MAPPING:
    case RR_GOING:
    case RR_DRIVEN:
        return "cleaning"; // on its way, whatever for
    case RR_PAUSED:
        return "paused";
    case RR_RETURNING:
        return "returning";
    case RR_CHARGING:
    case RR_CHARGED:
    case RR_EMPTYING:
    case RR_WASHING:
    case RR_DRYING:
        return "docked";
    case RR_IDLE:
    case RR_BUSY:
        return "idle";
    case RR_ERROR:
        return "error";
    default:
        return NULL; // no answer: it is shown as unavailable
    }
}

// ---- What a robot is doing --------------------------------------------------------

static void add_code(cJSON *o, const char *key, mqr_kind_t kind, uint32_t caps, int code)
{
    char buf[MQR_NAME_LEN];
    if (code >= 0) {
        cJSON_AddStringToObject(o, key, mqr_code_name(kind, caps, code, buf));
    }
}

static void add_tank(cJSON *o, const char *key, rr_tank_t t)
{
    if (t != RR_TANK_UNKNOWN) {
        cJSON_AddStringToObject(o, key, t == RR_TANK_CHECK ? "check" : "ok");
    }
}

cJSON *mqr_state(const chb_vac_t *v, const chb_rooms_t *rooms)
{
    const rr_status_t *st = &v->st;
    const uint32_t caps = v->can.caps;
    char buf[MQR_NAME_LEN];
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "Phase", rr_phase_name(st->phase));
    if (st->battery >= 0) {
        cJSON_AddNumberToObject(o, "Battery", st->battery);
    }
    const rr_mode_t mode = rr_mode_of(&v->can, st->fan, st->water, st->route);
    if (mode != RR_MODE_UNKNOWN) {
        cJSON_AddStringToObject(o, "Mode", rr_mode_name(mode));
    }
    add_code(o, "Fan", MQR_FAN, caps, st->fan);
    if (caps & RR_CAP_MOP) {
        add_code(o, "Water", MQR_WATER, caps, st->water);
    }
    if (caps & RR_CAP_ROUTE) {
        add_code(o, "Route", MQR_ROUTE, caps, st->route);
    }
    cJSON_AddNumberToObject(o, "Error", st->error);
    cJSON_AddStringToObject(o, "ErrorName", mqr_error_name(st->error, buf));
    cJSON_AddNumberToObject(o, "DockError", st->dock_error);
    cJSON_AddStringToObject(o, "DockErrorName", mqr_dock_error_name(st->dock_error, buf));
    cJSON_AddNumberToObject(o, "Area", round(st->area_cm2 / 1000.0) / 10);
    cJSON_AddNumberToObject(o, "Time", st->time_s);
    if (st->progress >= 0 && (caps & RR_CAP_PROGRESS)) {
        cJSON_AddNumberToObject(o, "Progress", st->progress);
    }
    if (v->room > 0) {
        cJSON_AddNumberToObject(o, "Room", v->room);
        for (int i = 0; i < rooms->n; i++) {
            if (rooms->room[i].id == v->room) {
                cJSON_AddStringToObject(o, "RoomName", rooms->room[i].name);
                break;
            }
        }
    }
    if (st->map >= 0) {
        cJSON_AddNumberToObject(o, "Map", st->map);
    }
    cJSON_AddBoolToObject(o, "MopAttached", st->mop_on);
    cJSON *parts = cJSON_AddObjectToObject(o, "Parts");
    for (int i = 0; i < RR_PARTS; i++) {
        if (v->parts[i] >= 0) {
            cJSON_AddNumberToObject(parts, rr_part_info((rr_part_t)i)->name, v->parts[i]);
        }
    }
    cJSON *tanks = cJSON_AddObjectToObject(o, "Tanks");
    add_tank(tanks, "clean_water", st->clean_water);
    add_tank(tanks, "dirty_water", st->dirty_water);
    add_tank(tanks, "dust_bag", st->dust_bag);
    add_tank(tanks, "fluid", st->fluid);
    cJSON_AddBoolToObject(o, "Online", st->phase != RR_OFFLINE);
    cJSON_AddBoolToObject(o, "Local", v->local);
    return o;
}

cJSON *mqr_ha_vacuum(const chb_vac_t *v, const chb_rooms_t *rooms)
{
    cJSON *o = cJSON_CreateObject();
    const char *state = mqr_ha_state(v->st.phase);
    cJSON_AddItemToObject(o, "state", state ? cJSON_CreateString(state) : cJSON_CreateNull());
    add_code(o, "fan_speed", MQR_FAN, v->can.caps, v->st.fan);
    if ((v->can.caps & RR_CAP_ROOMS) && rooms->n) {
        cJSON *s = cJSON_AddObjectToObject(o, "segments");
        for (int i = 0; i < rooms->n; i++) {
            char id[8];
            snprintf(id, sizeof(id), "%u", rooms->room[i].id);
            cJSON_AddStringToObject(s, id, rooms->room[i].name);
        }
    }
    return o;
}

// ---- Payloads -------------------------------------------------------------------------

// The room's number, or -1. A number goes before a name made of digits.
static int room_find(const char *text, const chb_rooms_t *have)
{
    const int64_t number = number_of(text);
    for (int i = 0; i < have->n; i++) {
        if (have->room[i].id == number) {
            return have->room[i].id;
        }
    }
    for (int i = 0; i < have->n; i++) {
        if (strcasecmp(have->room[i].name, text) == 0) {
            return have->room[i].id;
        }
    }
    // Before the rooms were read the robot decides.
    return have->n == 0 && number > 0 && number <= UINT16_MAX ? (int)number : -1;
}

static const char *room_add(int id, mqr_rooms_t *out)
{
    if (id < 0) {
        return "unknown_room";
    }
    for (int i = 0; i < out->n; i++) {
        if (out->id[i] == id) {
            return NULL; // named twice
        }
    }
    if (out->n == CHB_ROOMS_MAX) {
        return "bad_value";
    }
    out->id[out->n++] = (uint16_t)id;
    return NULL;
}

static const char *rooms_text(const char *text, const chb_rooms_t *have, mqr_rooms_t *out)
{
    const int whole = room_find(text, have);
    if (whole >= 0) {
        return room_add(whole, out); // a name may have a comma of its own
    }
    const char *bad = NULL;
    for (const char *p = text; !bad && p; p = strchr(p, ',')) {
        p += *p == ',' && p != text;
        p += strspn(p, " \t\r\n");
        size_t n = strcspn(p, ",");
        while (n && isspace((unsigned char)p[n - 1])) {
            n--;
        }
        char one[sizeof(have->room[0].name)];
        if (n == 0) {
            return "bad_value";
        }
        if (n >= sizeof(one)) {
            return "unknown_room";
        }
        memcpy(one, p, n);
        one[n] = '\0';
        bad = room_add(room_find(one, have), out);
    }
    return bad;
}

static const char *rooms_json(const cJSON *j, const chb_rooms_t *have, mqr_rooms_t *out)
{
    if (cJSON_IsString(j)) {
        return rooms_text(j->valuestring, have, out);
    }
    const cJSON *e = cJSON_IsArray(j) ? j->child : j;
    if (!e) {
        return "bad_value";
    }
    for (; e; e = cJSON_IsArray(j) ? e->next : NULL) {
        char num[16];
        const char *text = num;
        if (cJSON_IsNumber(e)) {
            snprintf(num, sizeof(num), "%d", e->valuedouble == e->valueint && e->valueint > 0 ? e->valueint : 0);
        } else if (cJSON_IsString(e)) {
            text = e->valuestring;
        } else {
            return "bad_value";
        }
        const char *bad = room_add(room_find(text, have), out);
        if (bad) {
            return bad;
        }
    }
    return NULL;
}

const char *mqr_rooms_parse(const char *text, const chb_rooms_t *have, mqr_rooms_t *out)
{
    memset(out, 0, sizeof(*out));
    text += strspn(text, " \t\r\n");
    if (*text != '[' && *text != '{') {
        return rooms_text(text, have, out);
    }
    cJSON *j = cJSON_ParseWithOpts(text, NULL, true);
    const char *bad = "bad_value";
    if (cJSON_IsArray(j)) {
        bad = rooms_json(j, have, out);
    } else if (cJSON_IsObject(j)) {
        const cJSON *rooms = cJSON_GetObjectItem(j, "rooms"), *repeat = cJSON_GetObjectItem(j, "repeat");
        const bool times = cJSON_IsNumber(repeat) && repeat->valuedouble == repeat->valueint && repeat->valueint >= 1 &&
                           repeat->valueint <= 3;
        if (rooms && (!repeat || times)) {
            out->repeat = times ? repeat->valueint : 0;
            bad = rooms_json(rooms, have, out);
        }
    }
    cJSON_Delete(j);
    return bad;
}

int mqr_routine_find(const char *text, const chb_scene_t *list, int n, uint8_t vacs)
{
    const int64_t number = number_of(text);
    for (int i = 0; i < n; i++) {
        if ((list[i].vacs & vacs) && list[i].id == number) {
            return i;
        }
    }
    for (int i = 0; i < n; i++) {
        if ((list[i].vacs & vacs) && strcasecmp(list[i].name, text) == 0) {
            return i;
        }
    }
    return -1;
}

bool mqr_rpc_parse(const char *text, char *method, size_t method_len, char **params)
{
    *params = NULL;
    text += strspn(text, " \t\r\n");
    cJSON *j = NULL;
    const char *name = text;
    if (*text == '{') {
        j = cJSON_ParseWithOpts(text, NULL, true);
        const cJSON *m = cJSON_GetObjectItemCaseSensitive(j, "method");
        const bool ha = !m;
        if (ha) {
            m = cJSON_GetObjectItemCaseSensitive(j, "command");
        }
        name = cJSON_IsString(m) ? m->valuestring : "";
        const cJSON *p = cJSON_GetObjectItemCaseSensitive(j, "params");
        if (p && !cJSON_IsNull(p)) {
            *params = cJSON_PrintUnformatted(p);
        }
        if (!p && ha && m) {
            // Home Assistant puts the keys of the parameters beside it.
            cJSON *rest = cJSON_Duplicate(j, true);
            cJSON_DeleteItemFromObjectCaseSensitive(rest, "command");
            *params = rest && rest->child ? cJSON_PrintUnformatted(rest) : NULL;
            cJSON_Delete(rest);
        }
    }
    size_t n = strcspn(name, " \t\r\n");
    const bool ok = n > 0 && n < method_len && !name[n + strspn(name + n, " \t\r\n")];
    if (ok) {
        memcpy(method, name, n);
        method[n] = '\0';
    } else {
        cJSON_free(*params);
        *params = NULL;
    }
    cJSON_Delete(j);
    return ok;
}
