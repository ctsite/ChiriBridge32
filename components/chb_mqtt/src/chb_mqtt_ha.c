// SPDX-License-Identifier: GPL-3.0-or-later

#include "chb_mqtt_ha.h"

#include <stdio.h>
#include <string.h>

#include "chb_mqtt_rules.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define SUFFIX_LEN 24

// ---- What there can be ----------------------------------------------------------

typedef enum { PLAIN, VACUUM, PHASES, MODES, WATER, ROUTE } options_t;

typedef struct {
    const char *component, *suffix;
    const char *name;        // NULL: the device's own
    uint32_t caps;           // any of these RR_CAP_*; 0: every robot
    uint32_t seen;           // or this reading
    options_t options;
    const char *device_class, *unit, *category;
    const char *value;       // the template that reads STATE
    const char *action;      // what a button sends as Action
} entity_t;

#define SEEN_PART(p) (1u << (p))
#define SEEN_TANK(i) (1u << (RR_PARTS + (i)))
enum { TANK_CLEAN, TANK_DIRTY, TANK_BAG, TANK_FLUID };

// A number that is missing renders as nothing, which Home Assistant
// ignores: the sensor keeps the last one.
#define PART(id, suffix, name) \
    {"sensor", suffix, name, 0, SEEN_PART(id), PLAIN, NULL, "%", "diagnostic", NULL, NULL}
#define TANK(id, suffix, name, key)                                                                      \
    {"binary_sensor", suffix, name, 0, SEEN_TANK(id), PLAIN, "problem", NULL, "diagnostic",              \
     "{{ 'ON' if value_json.Tanks." key " | default('') == 'check' else 'OFF' }}", NULL}

static const entity_t ENTITIES[] = {
    {.component = "vacuum", .suffix = "", .options = VACUUM},
    {.component = "sensor", .suffix = "_phase", .name = "Status", .options = PHASES, .device_class = "enum",
     .value = "{{ value_json.Phase }}"},
    {.component = "sensor", .suffix = "_battery", .name = "Battery", .device_class = "battery", .unit = "%",
     .category = "diagnostic", .value = "{{ value_json.Battery | default('') }}"},
    {.component = "sensor", .suffix = "_area", .name = "Cleaned area", .device_class = "area", .unit = "m²",
     .value = "{{ value_json.Area }}"},
    {.component = "sensor", .suffix = "_time", .name = "Cleaning time", .device_class = "duration", .unit = "min",
     .value = "{{ (value_json.Time / 60) | round(1) }}"},
    {.component = "sensor", .suffix = "_progress", .name = "Cleaning progress", .caps = RR_CAP_PROGRESS, .unit = "%",
     .value = "{{ value_json.Progress | default('None') }}"},
    {.component = "sensor", .suffix = "_error", .name = "Error", .category = "diagnostic",
     .value = "{{ value_json.ErrorName }}"},
    {.component = "sensor", .suffix = "_dock_fault", .name = "Dock error", .caps = RR_CAP_DUST | RR_CAP_WASH,
     .category = "diagnostic", .value = "{{ value_json.DockErrorName }}"},
    PART(RR_PART_MAIN_BRUSH, "_main_brush", "Main brush life"),
    PART(RR_PART_SIDE_BRUSH, "_side_brush", "Side brush life"),
    PART(RR_PART_FILTER, "_filter", "Filter life"),
    PART(RR_PART_SENSORS, "_sensors", "Sensor cleanliness"),
    PART(RR_PART_STRAINER, "_strainer", "Dock strainer life"),
    PART(RR_PART_DOCK_BRUSH, "_dock_brush", "Dock brush life"),
    PART(RR_PART_ROLLER, "_roller", "Mop roller life"),
    {.component = "binary_sensor", .suffix = "_charging", .name = "Charging", .device_class = "battery_charging",
     .category = "diagnostic", .value = "{{ 'ON' if value_json.Phase == 'charging' else 'OFF' }}"},
    {.component = "binary_sensor", .suffix = "_problem", .name = "Problem", .device_class = "problem",
     .category = "diagnostic",
     .value = "{{ 'ON' if value_json.Error or value_json.DockError or value_json.Phase == 'error' else 'OFF' }}"},
    {.component = "binary_sensor", .suffix = "_mop", .name = "Mop attached", .caps = RR_CAP_MOP,
     .category = "diagnostic", .value = "{{ 'ON' if value_json.MopAttached else 'OFF' }}"},
    TANK(TANK_CLEAN, "_tank_clean", "Clean water tank", "clean_water"),
    TANK(TANK_DIRTY, "_tank_dirty", "Dirty water tank", "dirty_water"),
    TANK(TANK_BAG, "_tank_bag", "Dust bag", "dust_bag"),
    TANK(TANK_FLUID, "_tank_fluid", "Cleaning fluid", "fluid"),
    // Every robot vacuums; there is something to choose once it mops.
    {.component = "select", .suffix = "_mode", .name = "Cleaning mode",
     .caps = RR_CAP_MOP | RR_CAP_CUSTOM | RR_CAP_SMART, .options = MODES},
    {.component = "select", .suffix = "_water", .name = "Water flow", .caps = RR_CAP_MOP, .options = WATER,
     .category = "config"},
    {.component = "select", .suffix = "_route", .name = "Mop route", .caps = RR_CAP_ROUTE, .options = ROUTE,
     .category = "config"},
    {.component = "button", .suffix = "_dust", .name = "Empty dustbin", .caps = RR_CAP_DUST, .action = "dust"},
    {.component = "button", .suffix = "_wash", .name = "Wash mop", .caps = RR_CAP_WASH, .action = "wash"},
    {.component = "button", .suffix = "_dry", .name = "Dry mop", .caps = RR_CAP_DRY, .action = "dry"},
};

// ---- Pieces ----------------------------------------------------------------------------

static void config_topic(const mqh_bridge_t *b, const char *component, const char *object, const char *suffix,
                         char *out, size_t len)
{
    snprintf(out, len, "homeassistant/%s/%s/%s%s/config", component, b->topic, object, suffix);
}

static void clear(const mqh_bridge_t *b, const char *component, const char *object, const char *suffix)
{
    char topic[160];
    config_topic(b, component, object, suffix, topic, sizeof(topic));
    b->publish(topic, NULL);
}

// <dir>/<device topic>/<robot>/<leaf>
static void add_topic(cJSON *o, const char *key, const char *dir, const mqh_bridge_t *b, const char *slug,
                      const char *leaf)
{
    char topic[112];
    snprintf(topic, sizeof(topic), "%s/%s/%s/%s", dir, b->topic, slug, leaf);
    cJSON_AddStringToObject(o, key, topic);
}

static void add_availability(cJSON *list, const mqh_bridge_t *b, const char *slug)
{
    char topic[112];
    cJSON *a = cJSON_CreateObject();
    snprintf(topic, sizeof(topic), "tele/%s%s%s/LWT", b->topic, slug[0] ? "/" : "", slug);
    cJSON_AddStringToObject(a, "topic", topic);
    cJSON_AddStringToObject(a, "payload_available", "Online");
    cJSON_AddStringToObject(a, "payload_not_available", "Offline");
    cJSON_AddItemToArray(list, a);
}

static void add_strings(cJSON *o, const char *key, const char *const *list, size_t n)
{
    cJSON_AddItemToObject(o, key, cJSON_CreateStringArray(list, (int)n));
}

static cJSON *config(const mqh_bridge_t *b, const chb_vac_t *v, const char *name, const char *suffix,
                     const char *category)
{
    char text[96];
    cJSON *o = cJSON_CreateObject();
    if (name) {
        cJSON_AddStringToObject(o, "name", name);
    } else {
        cJSON_AddNullToObject(o, "name");
    }
    snprintf(text, sizeof(text), "chiribridge32_%s_%s", b->id, v->slug);
    cJSON *d = cJSON_CreateObject();
    add_strings(d, "identifiers", (const char *const[]){text}, 1);
    cJSON_AddStringToObject(d, "name", v->name);
    cJSON_AddStringToObject(d, "manufacturer", "Roborock");
    const char *model = rr_model_name(v->model);
    cJSON_AddStringToObject(d, "model", model ? model : v->model);
    if (model) {
        cJSON_AddStringToObject(d, "model_id", v->model);
    }
    if (v->firmware[0]) {
        cJSON_AddStringToObject(d, "sw_version", v->firmware);
    }
    snprintf(text, sizeof(text), "chiribridge32_%s", b->id);
    cJSON_AddStringToObject(d, "via_device", text);
    snprintf(text, sizeof(text), "chiribridge32_%s_%s%s", b->id, v->slug, suffix);
    cJSON_AddStringToObject(o, "unique_id", text);
    if (category) {
        cJSON_AddStringToObject(o, "entity_category", category);
    }
    cJSON *av = cJSON_AddArrayToObject(o, "availability");
    add_availability(av, b, v->slug);
    add_availability(av, b, "");
    cJSON_AddStringToObject(o, "availability_mode", "all");
    cJSON_AddItemToObject(o, "device", d);
    return o;
}

static void add_vacuum(cJSON *o, const mqh_bridge_t *b, const chb_vac_t *v)
{
    // Its battery is a sensor: the vacuum entity no longer has one.
    static const char *const FEATURES[] = {"start",  "pause",      "stop",         "return_home", "status",
                                           "locate", "clean_spot", "send_command", "fan_speed"};
    add_strings(o, "supported_features", FEATURES, COUNT(FEATURES) - (v->can.n_fan ? 0 : 1));
    add_topic(o, "state_topic", "tele", b, v->slug, "HASTATE");
    add_topic(o, "command_topic", "cmnd", b, v->slug, "Action");
    cJSON_AddStringToObject(o, "payload_return_to_base", "dock");
    cJSON_AddStringToObject(o, "payload_clean_spot", "spot");
    add_topic(o, "send_command_topic", "cmnd", b, v->slug, "Rpc");
    if (v->can.n_fan) {
        char buf[RR_CODES_MAX][MQR_NAME_LEN];
        const char *names[RR_CODES_MAX];
        for (int i = 0; i < v->can.n_fan; i++) {
            names[i] = mqr_code_name(MQR_FAN, v->can.caps, v->can.fan[i], buf[i]);
        }
        add_strings(o, "fan_speed_list", names, v->can.n_fan);
        add_topic(o, "set_fan_speed_topic", "cmnd", b, v->slug, "Fan");
    }
    if (v->can.caps & RR_CAP_ROOMS) {
        add_topic(o, "clean_segments_command_topic", "cmnd", b, v->slug, "CleanRooms");
    }
}

// Home Assistant logs an error for a value that is no option, so one from
// the custom or smart mode is shown as unknown.
static void add_select(cJSON *o, const mqh_bridge_t *b, const chb_vac_t *v, const char *command,
                       const char *const *names, int n)
{
    char tmpl[480];
    size_t len = (size_t)snprintf(tmpl, sizeof(tmpl), "{{ value_json.%s if value_json.%s | default('') in [", command,
                                  command);
    for (int i = 0; i < n && len < sizeof(tmpl); i++) {
        len += (size_t)snprintf(tmpl + len, sizeof(tmpl) - len, "%s'%s'", i ? "," : "", names[i]);
    }
    if (len < sizeof(tmpl)) {
        snprintf(tmpl + len, sizeof(tmpl) - len, "] else 'None' }}");
    }
    add_strings(o, "options", names, (size_t)n);
    add_topic(o, "command_topic", "cmnd", b, v->slug, command);
    add_topic(o, "state_topic", "tele", b, v->slug, "STATE");
    cJSON_AddStringToObject(o, "value_template", tmpl);
}

static void add_codes(cJSON *o, const mqh_bridge_t *b, const chb_vac_t *v, mqr_kind_t kind, const char *command)
{
    uint16_t codes[MQR_CODES_MAX];
    char buf[MQR_CODES_MAX][8]; // only the water's steps are no constants
    char text[MQR_NAME_LEN];
    const char *names[MQR_CODES_MAX];
    const int n = mqr_codes(&v->can, kind, codes);
    for (int i = 0; i < n; i++) {
        names[i] = mqr_code_name(kind, v->can.caps, codes[i], text);
        if (names[i] == text) {
            snprintf(buf[i], sizeof(buf[i]), "%.7s", text);
            names[i] = buf[i];
        }
    }
    add_select(o, b, v, command, names, n);
}

static void add_reading(cJSON *o, const mqh_bridge_t *b, const chb_vac_t *v, const entity_t *e)
{
    add_topic(o, "state_topic", "tele", b, v->slug, "STATE");
    if (e->value) {
        cJSON_AddStringToObject(o, "value_template", e->value);
    }
    for (int i = 0; i < RR_PARTS && !e->value; i++) {
        if (e->seen == SEEN_PART(i)) {
            char tmpl[80];
            snprintf(tmpl, sizeof(tmpl), "{{ value_json.Parts.%s | default('') }}", rr_part_info((rr_part_t)i)->name);
            cJSON_AddStringToObject(o, "value_template", tmpl);
        }
    }
    if (e->device_class) {
        cJSON_AddStringToObject(o, "device_class", e->device_class);
    }
    if (e->unit) {
        cJSON_AddStringToObject(o, "unit_of_measurement", e->unit);
        cJSON_AddStringToObject(o, "state_class", "measurement");
    }
    if (e->options == PHASES) {
        const char *names[RR_PHASES];
        for (int i = 0; i < RR_PHASES; i++) {
            names[i] = rr_phase_name((rr_phase_t)i);
        }
        add_strings(o, "options", names, RR_PHASES);
    }
}

// ---- A robot -------------------------------------------------------------------------------

uint32_t mqh_seen(const chb_vac_t *v)
{
    const rr_tank_t tanks[] = {[TANK_CLEAN] = v->st.clean_water, [TANK_DIRTY] = v->st.dirty_water,
                               [TANK_BAG] = v->st.dust_bag, [TANK_FLUID] = v->st.fluid};
    uint32_t seen = 0;
    for (int i = 0; i < RR_PARTS; i++) {
        seen |= v->parts[i] >= 0 ? SEEN_PART(i) : 0;
    }
    for (size_t i = 0; i < COUNT(tanks); i++) {
        seen |= tanks[i] != RR_TANK_UNKNOWN ? SEEN_TANK(i) : 0;
    }
    return seen;
}

uint32_t mqh_signature(const chb_vac_t *v, uint32_t seen)
{
    uint32_t h = mqr_hash(MQR_HASH, &seen, sizeof(seen));
    h = mqr_hash(h, &v->can, sizeof(v->can)); // made with memset(): no stray padding
    h = mqr_hash(h, v->name, strlen(v->name) + 1);
    return mqr_hash(h, v->firmware, strlen(v->firmware));
}

// What earlier versions offered: up to 0.3.0 a percentage of the dust bag, which
// no robot measures.
static void clear_old(const mqh_bridge_t *b, const char *slug)
{
    clear(b, "sensor", slug, "_dust_bag");
}

void mqh_robot(const mqh_bridge_t *b, const chb_vac_t *v, uint32_t seen)
{
    clear_old(b, v->slug);
    for (size_t i = 0; i < COUNT(ENTITIES); i++) {
        const entity_t *e = &ENTITIES[i];
        if (e->seen && !(seen & e->seen)) {
            continue; // not reported yet, or never: nothing was published
        }
        if (e->caps && !(v->can.caps & e->caps)) {
            clear(b, e->component, v->slug, e->suffix);
            continue;
        }
        cJSON *o = config(b, v, e->name, e->suffix, e->category);
        if (e->options == VACUUM) {
            add_vacuum(o, b, v);
        } else if (e->options == MODES) {
            const char *names[RR_MODES];
            int n = 0;
            for (int m = 0; m < RR_MODES; m++) {
                if (rr_mode_has(&v->can, (rr_mode_t)m)) {
                    names[n++] = rr_mode_name((rr_mode_t)m);
                }
            }
            add_select(o, b, v, "Mode", names, n);
        } else if (e->options == WATER) {
            add_codes(o, b, v, MQR_WATER, "Water");
        } else if (e->options == ROUTE) {
            add_codes(o, b, v, MQR_ROUTE, "Route");
        } else if (e->action) {
            add_topic(o, "command_topic", "cmnd", b, v->slug, "Action");
            cJSON_AddStringToObject(o, "payload_press", e->action);
        } else {
            add_reading(o, b, v, e);
        }
        char topic[160];
        config_topic(b, e->component, v->slug, e->suffix, topic, sizeof(topic));
        b->publish(topic, o);
    }
}

void mqh_robot_clear(const mqh_bridge_t *b, const char *slug)
{
    clear_old(b, slug);
    for (size_t i = 0; i < COUNT(ENTITIES); i++) {
        clear(b, ENTITIES[i].component, slug, ENTITIES[i].suffix);
    }
}

// ---- Routines ---------------------------------------------------------------------------------

static void routine_suffix(uint32_t id, char out[SUFFIX_LEN])
{
    snprintf(out, SUFFIX_LEN, "_routine_%lu", (unsigned long)id);
}

void mqh_routine(const mqh_bridge_t *b, const chb_vac_t *v, const chb_scene_t *routine)
{
    char suffix[SUFFIX_LEN], id[12], topic[160];
    routine_suffix(routine->id, suffix);
    snprintf(id, sizeof(id), "%lu", (unsigned long)routine->id);
    cJSON *o = config(b, v, routine->name, suffix, NULL);
    add_topic(o, "command_topic", "cmnd", b, v->slug, "Routine");
    cJSON_AddStringToObject(o, "payload_press", id);
    config_topic(b, "button", v->slug, suffix, topic, sizeof(topic));
    b->publish(topic, o);
}

void mqh_routine_clear(const mqh_bridge_t *b, const char *slug, uint32_t id)
{
    char suffix[SUFFIX_LEN];
    routine_suffix(id, suffix);
    clear(b, "button", slug, suffix);
}

// ---- The bridge ----------------------------------------------------------------------------------

static cJSON *bridge_config(const mqh_bridge_t *b, const char *name, const char *suffix, const char *device_class,
                            const char *leaf)
{
    char text[96];
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", name);
    snprintf(text, sizeof(text), "chiribridge32_%s", b->id);
    cJSON *d = cJSON_CreateObject();
    add_strings(d, "identifiers", (const char *const[]){text}, 1);
    snprintf(text, sizeof(text), "ChiriBridge32 %s", b->id);
    cJSON_AddStringToObject(d, "name", text);
    cJSON_AddStringToObject(d, "model", "ChiriBridge32");
    cJSON_AddStringToObject(d, "sw_version", b->version);
    if (b->page[0]) {
        cJSON_AddStringToObject(d, "configuration_url", b->page);
    }
    snprintf(text, sizeof(text), "chiribridge32_%s_%s", b->id, suffix);
    cJSON_AddStringToObject(o, "unique_id", text);
    cJSON_AddStringToObject(o, "device_class", device_class);
    cJSON_AddStringToObject(o, "entity_category", "diagnostic");
    snprintf(text, sizeof(text), "tele/%s/%s", b->topic, leaf);
    cJSON_AddStringToObject(o, "state_topic", text);
    cJSON_AddItemToObject(o, "device", d);
    return o;
}

void mqh_bridge(const mqh_bridge_t *b)
{
    char topic[160];
    cJSON *o = bridge_config(b, "Connection", "connection", "connectivity", "LWT");
    cJSON_AddStringToObject(o, "payload_on", "Online");
    cJSON_AddStringToObject(o, "payload_off", "Offline");
    config_topic(b, "binary_sensor", "connection", "", topic, sizeof(topic));
    b->publish(topic, o);
    o = bridge_config(b, "Wi-Fi signal", "rssi", "signal_strength", "STATE");
    cJSON_AddStringToObject(o, "unit_of_measurement", "dBm");
    cJSON_AddStringToObject(o, "state_class", "measurement");
    cJSON_AddStringToObject(o, "value_template", "{{ value_json.RSSI }}");
    add_availability(cJSON_AddArrayToObject(o, "availability"), b, "");
    config_topic(b, "sensor", "rssi", "", topic, sizeof(topic));
    b->publish(topic, o);
}

void mqh_bridge_clear(const mqh_bridge_t *b)
{
    clear(b, "binary_sensor", "connection", "");
    clear(b, "sensor", "rssi", "");
}
