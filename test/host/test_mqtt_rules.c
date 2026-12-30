// SPDX-License-Identifier: GPL-3.0-or-later

#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "chb_mqtt_ha.h"
#include "chb_mqtt_rules.h"

// ---- Topics -----------------------------------------------------------------

static void test_names(void)
{
    CHECK(mqr_name_ok("chiri_7F3A", MQR_TOPIC_MAX));
    CHECK(mqr_name_ok("living-room_2", MQR_TOPIC_MAX));
    CHECK(mqr_name_ok("abcdefghijklmnopqrstuvwxyz012345", MQR_TOPIC_MAX));
    CHECK(!mqr_name_ok("abcdefghijklmnopqrstuvwxyz0123456", MQR_TOPIC_MAX));
    // Anything that would split a topic level, match as a wildcard or not
    // be a Home Assistant node ID.
    CHECK(!mqr_name_ok("", MQR_TOPIC_MAX));
    CHECK(!mqr_name_ok(NULL, MQR_TOPIC_MAX));
    CHECK(!mqr_name_ok("chiri/7F3A", MQR_TOPIC_MAX));
    CHECK(!mqr_name_ok("chiri+", MQR_TOPIC_MAX));
    CHECK(!mqr_name_ok("chiri#", MQR_TOPIC_MAX));
    CHECK(!mqr_name_ok("chiri 7F3A", MQR_TOPIC_MAX));
    CHECK(!mqr_name_ok("chiri.7F3A", MQR_TOPIC_MAX));
    CHECK(!mqr_name_ok("ch\xc3\xafri", MQR_TOPIC_MAX));
}

static void test_topic(void)
{
    char out[MQR_TOPIC_MAX + 1];
    mqr_topic(NULL, NULL, "7F3A", out, sizeof(out));
    CHECK_STR(out, "chiri_7F3A");
    // A prefix from the build options.
    mqr_topic("", "home", "7F3A", out, sizeof(out));
    CHECK_STR(out, "home_7F3A");
    // A topic set by the person wins.
    mqr_topic("attic", "home", "7F3A", out, sizeof(out));
    CHECK_STR(out, "attic");
    // A stored value no version would write reads as the default.
    mqr_topic("a/b", "home", "7F3A", out, sizeof(out));
    CHECK_STR(out, "home_7F3A");
    mqr_topic(NULL, "bad prefix", "7F3A", out, sizeof(out));
    CHECK_STR(out, "chiri_7F3A");
    // The longest default still fits.
    mqr_topic(NULL, "abcdefghijklmnop", "7F3A", out, sizeof(out));
    CHECK_STR(out, "abcdefghijklmnop_7F3A");

    CHECK_STR(mqr_prefix(NULL), "chiri");
    CHECK_STR(mqr_prefix("home"), "home");
    CHECK_STR(mqr_prefix("abcdefghijklmnopq"), "chiri");
}

static void test_split(void)
{
    char robot[33];
    const char *cmd = NULL;
#define SPLIT(topic, device) mqr_split_cmnd(topic, device, robot, sizeof(robot), &cmd)
    CHECK(SPLIT("cmnd/chiri_7F3A/living_room/Action", "chiri_7F3A"));
    CHECK_STR(robot, "living_room");
    CHECK_STR(cmd, "Action");
    // The bridge itself.
    CHECK(SPLIT("cmnd/chiri_7F3A/Routine", "chiri_7F3A"));
    CHECK_STR(robot, "");
    CHECK_STR(cmd, "Routine");
    // Another device topic, or one that begins the same.
    CHECK(!SPLIT("cmnd/chiri_0A1B/living_room/Action", "chiri_7F3A"));
    CHECK(!SPLIT("cmnd/chiri_7F3A2/living_room/Action", "chiri_7F3A"));
    CHECK(!SPLIT("cmnd/chiri_7F3A", "chiri_7F3A"));
    // Extra or empty levels, another direction.
    CHECK(!SPLIT("cmnd/chiri_7F3A/", "chiri_7F3A"));
    CHECK(!SPLIT("cmnd/chiri_7F3A/a/b/Action", "chiri_7F3A"));
    CHECK(!SPLIT("cmnd/chiri_7F3A//Action", "chiri_7F3A"));
    CHECK(!SPLIT("cmnd/chiri_7F3A/living_room/", "chiri_7F3A"));
    CHECK(!SPLIT("stat/chiri_7F3A/living_room/RESULT", "chiri_7F3A"));
    CHECK(!SPLIT("cmnd/chiri_7F3A/living_room/Action", ""));
#undef SPLIT
    // A robot's part too long for the buffer.
    char small[4];
    CHECK(!mqr_split_cmnd("cmnd/chiri_7F3A/living_room/Action", "chiri_7F3A", small, sizeof(small), &cmd));
}

// ---- Names of codes ------------------------------------------------------------

static void test_codes(void)
{
    char buf[MQR_NAME_LEN];
    static const struct {
        mqr_kind_t kind;
        int code;
        const char *name;
    } ALL[] = {
        {MQR_FAN, 101, "quiet"},      {MQR_FAN, 102, "balanced"},      {MQR_FAN, 103, "turbo"},
        {MQR_FAN, 104, "max"},        {MQR_FAN, 105, "gentle"},        {MQR_FAN, 106, "custom"},
        {MQR_FAN, 108, "max_plus"},   {MQR_FAN, 110, "smart"},         {MQR_WATER, 200, "off"},
        {MQR_WATER, 201, "low"},      {MQR_WATER, 202, "medium"},      {MQR_WATER, 203, "high"},
        {MQR_WATER, 204, "custom"},   {MQR_WATER, 207, "custom_flow"}, {MQR_WATER, 208, "extreme"},
        {MQR_WATER, 209, "smart"},    {MQR_WATER, 221, "1"},           {MQR_WATER, 235, "15"},
        {MQR_WATER, 250, "30"},       {MQR_ROUTE, 300, "standard"},    {MQR_ROUTE, 301, "deep"},
        {MQR_ROUTE, 302, "custom"},   {MQR_ROUTE, 303, "deep_plus"},   {MQR_ROUTE, 304, "fast"},
        {MQR_ROUTE, 306, "smart"},
        // Codes nobody has named are their number, both ways.
        {MQR_FAN, 107, "107"},        {MQR_WATER, 251, "251"},         {MQR_ROUTE, 399, "399"},
    };
    for (size_t i = 0; i < sizeof(ALL) / sizeof(ALL[0]); i++) {
        CHECK_STR(mqr_code_name(ALL[i].kind, 0, ALL[i].code, buf), ALL[i].name);
        CHECK_INT(mqr_code_from_name(ALL[i].kind, ALL[i].name), ALL[i].code);
    }
    // The weakest suction is off where the robot can mop alone.
    CHECK_STR(mqr_code_name(MQR_FAN, RR_CAP_MOP_ONLY, 105, buf), "off");
    CHECK_INT(mqr_code_from_name(MQR_FAN, "off"), 105);
    CHECK_INT(mqr_code_from_name(MQR_FAN, "TURBO"), 103);
    CHECK_INT(mqr_code_from_name(MQR_WATER, "235"), 235);
    // 31 is no step, and a small number no suction.
    CHECK_INT(mqr_code_from_name(MQR_WATER, "31"), -1);
    CHECK_INT(mqr_code_from_name(MQR_FAN, "15"), -1);
    CHECK_INT(mqr_code_from_name(MQR_FAN, "strong"), -1);
    CHECK_INT(mqr_code_from_name(MQR_FAN, ""), -1);
    CHECK_INT(mqr_code_from_name(MQR_FAN, "-103"), -1);
    CHECK_INT(mqr_code_from_name(MQR_FAN, "99999999999999999999"), -1);
}

static void test_takes(void)
{
    rr_model_t can = {.caps = RR_CAP_MOP, .n_fan = 2, .fan = {101, 104}, .n_water = 2, .water = {200, 202}};
    CHECK(mqr_takes_code(&can, MQR_FAN, 104));
    CHECK(!mqr_takes_code(&can, MQR_FAN, 108));
    CHECK(!mqr_takes_code(&can, MQR_FAN, -1));
    CHECK(!mqr_takes_code(&can, MQR_WATER, 235));
    CHECK(!mqr_takes_code(&can, MQR_ROUTE, 300));
    // With a slider the list only has some of the steps; all are taken.
    can.caps |= RR_CAP_SLIDER;
    uint16_t list[MQR_CODES_MAX];
    CHECK_INT(mqr_codes(&can, MQR_WATER, list), 31);
    CHECK_INT(list[0], 200);
    CHECK_INT(list[30], 250);
    CHECK(mqr_takes_code(&can, MQR_WATER, 233));
}

static void test_errors(void)
{
    char buf[MQR_NAME_LEN];
    CHECK_STR(mqr_error_name(0, buf), "none");
    CHECK_STR(mqr_error_name(5, buf), "main_brush_jammed");
    CHECK_STR(mqr_error_name(777, buf), "error_777");
    CHECK_STR(mqr_dock_error_name(0, buf), "none");
    CHECK_STR(mqr_dock_error_name(38, buf), "clean_water_empty");
    CHECK_STR(mqr_dock_error_name(5, buf), "error_5"); // the robot's, not the dock's
}

static void test_ha_state(void)
{
    static const char *const WANT[RR_PHASES] = {
        [RR_OFFLINE] = NULL,          [RR_IDLE] = "idle",         [RR_CLEANING] = "cleaning", [RR_PAUSED] = "paused",
        [RR_RETURNING] = "returning", [RR_CHARGING] = "docked",   [RR_CHARGED] = "docked",    [RR_EMPTYING] = "docked",
        [RR_WASHING] = "docked",      [RR_DRYING] = "docked",     [RR_MAPPING] = "cleaning",  [RR_GOING] = "cleaning",
        [RR_DRIVEN] = "cleaning",     [RR_BUSY] = "idle",         [RR_ERROR] = "error",
    };
    for (int i = 0; i < RR_PHASES; i++) {
        const char *have = mqr_ha_state((rr_phase_t)i);
        CHECK(have ? WANT[i] && strcmp(have, WANT[i]) == 0 : !WANT[i]);
    }
}

// ---- State -----------------------------------------------------------------------

static const chb_rooms_t ROOMS = {
    .n = 4, .room = {{16, "Kitchen"}, {17, "Living room"}, {18, "Bath, small"}, {19, "\xe6\x9b\xb8\xe6\x88\xbf"}}};

static chb_vac_t mopping(void)
{
    chb_vac_t v = {.id = "0000000000AbCdEf", .model = "roborock.vacuum.a27", .slug = "upstairs", .name = "Upstairs",
                   .firmware = "02.0.1", .seen = true, .local = true, .room = 17};
    const rr_features_t f = {.model = v.model, .dock = 7, .more = "2"};
    rr_model_read(&f, &v.can);
    v.st = (rr_status_t){.phase = RR_CLEANING, .state = 18, .battery = 84, .fan = 102, .water = 202, .route = 300,
                         .cleaning = 3, .dock = 7, .map = 0, .progress = 40, .area_cm2 = 123456, .time_s = 1230,
                         .clean_water = RR_TANK_OK, .dirty_water = RR_TANK_CHECK, .mop_on = true};
    for (int i = 0; i < RR_PARTS; i++) {
        v.parts[i] = -1;
    }
    v.parts[RR_PART_MAIN_BRUSH] = 87;
    v.parts[RR_PART_FILTER] = 0;
    return v;
}

static void check_json(cJSON *o, const char *want)
{
    char *t = cJSON_PrintUnformatted(o);
    CHECK_STR(t, want);
    cJSON_free(t);
    cJSON_Delete(o);
}

static void test_state(void)
{
    chb_vac_t v = mopping();
    check_json(mqr_state(&v, &ROOMS),
               "{\"Phase\":\"cleaning\",\"Battery\":84,\"Mode\":\"vacuum_mop\",\"Fan\":\"balanced\","
               "\"Water\":\"medium\",\"Route\":\"standard\",\"Error\":0,\"ErrorName\":\"none\",\"DockError\":0,"
               "\"DockErrorName\":\"none\",\"Area\":12.3,\"Time\":1230,\"Progress\":40,\"Room\":17,"
               "\"RoomName\":\"Living room\",\"Map\":0,\"MopAttached\":true,\"Parts\":{\"main_brush\":87,"
               "\"filter\":0},\"Tanks\":{\"clean_water\":\"ok\",\"dirty_water\":\"check\"},\"Online\":true,"
               "\"Local\":true}");
    check_json(mqr_ha_vacuum(&v, &ROOMS),
               "{\"state\":\"cleaning\",\"fan_speed\":\"balanced\",\"segments\":{\"16\":\"Kitchen\","
               "\"17\":\"Living room\",\"18\":\"Bath, small\",\"19\":\"\xe6\x9b\xb8\xe6\x88\xbf\"}}");
}

static void test_state_plain(void)
{
    // A robot that only vacuums, just added: nothing it lacks is there.
    chb_vac_t v = {.model = "roborock.vacuum.s4"};
    const rr_features_t f = {.model = v.model, .dock = 0};
    rr_model_read(&f, &v.can);
    v.st = (rr_status_t){.phase = RR_OFFLINE, .battery = -1, .fan = -1, .water = -1, .route = -1, .progress = -1,
                         .map = -1, .error = 8};
    for (int i = 0; i < RR_PARTS; i++) {
        v.parts[i] = -1;
    }
    const chb_rooms_t none = {0};
    check_json(mqr_state(&v, &none),
               "{\"Phase\":\"offline\",\"Mode\":\"vacuum\",\"Error\":8,\"ErrorName\":\"robot_trapped\",\"DockError\":0,"
               "\"DockErrorName\":\"none\",\"Area\":0,\"Time\":0,\"MopAttached\":false,\"Parts\":{},\"Tanks\":{},"
               "\"Online\":false,\"Local\":false}");
    check_json(mqr_ha_vacuum(&v, &none), "{\"state\":null}");
}

// ---- Rooms ------------------------------------------------------------------------

static const char *rooms(const char *text, const chb_rooms_t *have)
{
    static char out[200];
    mqr_rooms_t r;
    const char *bad = mqr_rooms_parse(text, have, &r);
    if (bad) {
        return bad;
    }
    size_t n = 0;
    for (int i = 0; i < r.n; i++) {
        n += (size_t)snprintf(out + n, sizeof(out) - n, "%s%u", i ? "," : "", r.id[i]);
    }
    snprintf(out + n, sizeof(out) - n, " x%d", r.repeat);
    return out;
}

static void test_rooms(void)
{
    CHECK_STR(rooms("16", &ROOMS), "16 x0");
    CHECK_STR(rooms("17,16", &ROOMS), "17,16 x0");
    CHECK_STR(rooms(" kitchen , 17 ", &ROOMS), "16,17 x0");
    CHECK_STR(rooms("Living room", &ROOMS), "17 x0");
    CHECK_STR(rooms("\xe6\x9b\xb8\xe6\x88\xbf,Kitchen", &ROOMS), "19,16 x0");
    // A name with a comma, alone or in a list.
    CHECK_STR(rooms("Bath, small", &ROOMS), "18 x0");
    CHECK_STR(rooms("[\"Bath, small\",16]", &ROOMS), "18,16 x0");
    // As Home Assistant sends them.
    CHECK_STR(rooms("[\"16\",\"17\"]", &ROOMS), "16,17 x0");
    CHECK_STR(rooms("{\"rooms\":[16,\"Living room\"],\"repeat\":2}", &ROOMS), "16,17 x2");
    CHECK_STR(rooms("{\"rooms\":17}", &ROOMS), "17 x0");
    CHECK_STR(rooms("{\"rooms\":\"Kitchen,17\",\"repeat\":3}", &ROOMS), "16,17 x3");
    CHECK_STR(rooms("16,16,Kitchen", &ROOMS), "16 x0");
    // One that isn't there stops them all: half of a list is no answer.
    CHECK_STR(rooms("16,Garage", &ROOMS), "unknown_room");
    CHECK_STR(rooms("16,99", &ROOMS), "unknown_room");
    CHECK_STR(rooms("[16.5]", &ROOMS), "unknown_room");
    CHECK_STR(rooms("[-16]", &ROOMS), "unknown_room");
    CHECK_STR(rooms("16,", &ROOMS), "bad_value");
    CHECK_STR(rooms(",16", &ROOMS), "bad_value");
    CHECK_STR(rooms(" ", &ROOMS), "bad_value");
    CHECK_STR(rooms("[]", &ROOMS), "bad_value");
    CHECK_STR(rooms("[16", &ROOMS), "bad_value");
    CHECK_STR(rooms("[16] 17", &ROOMS), "bad_value");
    CHECK_STR(rooms("[[16]]", &ROOMS), "bad_value");
    CHECK_STR(rooms("{\"repeat\":2}", &ROOMS), "bad_value");
    CHECK_STR(rooms("{\"rooms\":[]}", &ROOMS), "bad_value");
    CHECK_STR(rooms("{\"rooms\":[16],\"repeat\":4}", &ROOMS), "bad_value");
    CHECK_STR(rooms("{\"rooms\":[16],\"repeat\":0}", &ROOMS), "bad_value");
    CHECK_STR(rooms("{\"rooms\":[16],\"repeat\":1.5}", &ROOMS), "bad_value");
    CHECK_STR(rooms("{\"rooms\":[16],\"repeat\":\"2\"}", &ROOMS), "bad_value");
    // Before the robot's rooms were read only numbers can be told apart.
    const chb_rooms_t none = {0};
    CHECK_STR(rooms("16,17", &none), "16,17 x0");
    CHECK_STR(rooms("Kitchen", &none), "unknown_room");
    CHECK_STR(rooms("70000", &none), "unknown_room");
    // No more than a robot can have, however long the list.
    char many[256] = "1";
    for (int i = 2; i <= CHB_ROOMS_MAX + 1; i++) {
        snprintf(many + strlen(many), sizeof(many) - strlen(many), ",%d", i);
    }
    CHECK_STR(rooms(many, &none), "bad_value");
}

static void test_routines(void)
{
    const chb_scene_t list[] = {
        {.id = 101, .name = "Morning", .vacs = 1}, {.id = 102, .name = "Evening", .vacs = 2},
        {.id = 103, .name = "Morning", .vacs = 2}, {.id = 104, .name = "101", .vacs = 1},
        {.id = 4000000000u, .name = "\xe6\x97\xa9\xe4\xb8\x8a", .vacs = 3}};
    CHECK_INT(mqr_routine_find("101", list, 5, 0xff), 0); // the ID before a name like it
    CHECK_INT(mqr_routine_find("morning", list, 5, 0xff), 0);
    CHECK_INT(mqr_routine_find("Morning", list, 5, 2), 2); // the robot's own
    CHECK_INT(mqr_routine_find("Evening", list, 5, 1), -1);
    CHECK_INT(mqr_routine_find("4000000000", list, 5, 1), 4);
    CHECK_INT(mqr_routine_find("\xe6\x97\xa9\xe4\xb8\x8a", list, 5, 2), 4);
    CHECK_INT(mqr_routine_find("", list, 5, 0xff), -1);
    CHECK_INT(mqr_routine_find("Morning", list, 0, 0xff), -1);
}

static const char *rpc(const char *text)
{
    static char out[200];
    char method[48], *params;
    if (!mqr_rpc_parse(text, method, sizeof(method), &params)) {
        CHECK(!params);
        return "bad";
    }
    snprintf(out, sizeof(out), "%s %s", method, params ? params : "-");
    cJSON_free(params);
    return out;
}

static void test_rpc(void)
{
    CHECK_STR(rpc("get_status"), "get_status -");
    CHECK_STR(rpc(" get_status\n"), "get_status -");
    CHECK_STR(rpc("{\"method\":\"get_status\"}"), "get_status -");
    CHECK_STR(rpc("{\"method\":\"get_status\",\"params\":null}"), "get_status -");
    CHECK_STR(rpc("{\"id\":1,\"method\":\"set_custom_mode\",\"params\":[102]}"), "set_custom_mode [102]");
    CHECK_STR(rpc("{\"method\":\"x\",\"params\":{\"a\":[1,\"b\"]}}"), "x {\"a\":[1,\"b\"]}");
    // What Home Assistant's send_command makes of its parameters.
    CHECK_STR(rpc("{\"command\":\"set_custom_mode\",\"params\":[102]}"), "set_custom_mode [102]");
    CHECK_STR(rpc("{\"command\":\"app_set_dryer_status\",\"status\":1}"), "app_set_dryer_status {\"status\":1}");
    CHECK_STR(rpc("{\"command\":\"get_status\"}"), "get_status -");
    CHECK_STR(rpc(""), "bad");
    CHECK_STR(rpc("get status"), "bad");
    CHECK_STR(rpc("{\"params\":[1]}"), "bad");
    CHECK_STR(rpc("{\"method\":5,\"params\":[1]}"), "bad");
    CHECK_STR(rpc("{\"method\":\"\"}"), "bad");
    CHECK_STR(rpc("{\"method\":\"get_status\""), "bad");
    CHECK_STR(rpc("a_name_longer_than_any_method_a_robot_has_ever_known"), "bad");
}

// ---- Home Assistant discovery --------------------------------------------------------

#define SEEN_MAX 64
static struct {
    char topic[160];
    char *text; // NULL: cleared
} s_pub[SEEN_MAX];
static int s_pubs;

static void on_publish(const char *topic, cJSON *config)
{
    CHECK(s_pubs < SEEN_MAX);
    snprintf(s_pub[s_pubs].topic, sizeof(s_pub[0].topic), "%s", topic);
    s_pub[s_pubs++].text = config ? cJSON_PrintUnformatted(config) : NULL;
    // CHB_DUMP=1 lists them, to be checked against Home Assistant's schemas.
    if (getenv("CHB_DUMP")) {
        printf("%s %s\n", topic, config ? s_pub[s_pubs - 1].text : "");
    }
    cJSON_Delete(config);
}

static void forget(void)
{
    while (s_pubs) {
        cJSON_free(s_pub[--s_pubs].text);
    }
}

// "" when it was cleared, NULL when nothing was said of it.
static const char *published(const char *topic)
{
    for (int i = 0; i < s_pubs; i++) {
        if (strcmp(s_pub[i].topic, topic) == 0) {
            return s_pub[i].text ? s_pub[i].text : "";
        }
    }
    return NULL;
}

static void has(const char *topic, const char *key, const char *want)
{
    const char *t = published(topic);
    cJSON *o = t ? cJSON_Parse(t) : NULL;
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    char *have = v ? cJSON_PrintUnformatted(v) : NULL;
    CHECK_STR(have, want);
    cJSON_free(have);
    cJSON_Delete(o);
}

static const mqh_bridge_t BRIDGE = {.id = "7F3A", .topic = "chiri_7F3A", .version = "1.0.0",
                                    .page = "http://chiribridge32-7f3a.local", .publish = on_publish};
#define HA(component, object) "homeassistant/" component "/chiri_7F3A/" object "/config"

static void test_discovery(void)
{
    chb_vac_t v = mopping();
    mqh_robot(&BRIDGE, &v, mqh_seen(&v));
    has(HA("vacuum", "upstairs"), "name", "null");
    has(HA("vacuum", "upstairs"), "unique_id", "\"chiribridge32_7F3A_upstairs\"");
    has(HA("vacuum", "upstairs"), "fan_speed_list",
        "[\"quiet\",\"balanced\",\"turbo\",\"max\",\"max_plus\",\"off\"]");
    has(HA("vacuum", "upstairs"), "state_topic", "\"tele/chiri_7F3A/upstairs/HASTATE\"");
    has(HA("vacuum", "upstairs"), "clean_segments_command_topic", "\"cmnd/chiri_7F3A/upstairs/CleanRooms\"");
    has(HA("vacuum", "upstairs"), "device",
        "{\"identifiers\":[\"chiribridge32_7F3A_upstairs\"],\"name\":\"Upstairs\",\"manufacturer\":\"Roborock\","
        "\"model\":\"S7 MaxV\",\"model_id\":\"roborock.vacuum.a27\",\"sw_version\":\"02.0.1\","
        "\"via_device\":\"chiribridge32_7F3A\"}");
    has(HA("select", "upstairs_mode"), "options", "[\"vacuum\",\"vacuum_mop\",\"mop\",\"custom\"]");
    has(HA("select", "upstairs_water"), "value_template",
        "\"{{ value_json.Water if value_json.Water | default('') in ['off','low','medium','high'] else 'None' }}\"");
    has(HA("button", "upstairs_wash"), "payload_press", "\"wash\"");
    has(HA("sensor", "upstairs_progress"), "unit_of_measurement", "\"%\"");
    has(HA("sensor", "upstairs_main_brush"), "value_template",
        "\"{{ value_json.Parts.main_brush | default('') }}\"");
    has(HA("binary_sensor", "upstairs_tank_dirty"), "device_class", "\"problem\"");
    // Not reported so far: neither shown nor taken away.
    CHECK(!published(HA("sensor", "upstairs_side_brush")));
    // What 0.3.0 made up is taken away.
    CHECK_STR(published(HA("sensor", "upstairs_dust_bag")), "");
    CHECK(!published(HA("binary_sensor", "upstairs_tank_bag")));
    forget();

    // A dock that only charges: the buttons go.
    const uint32_t before = mqh_signature(&v, mqh_seen(&v));
    v.can.caps &= ~(uint32_t)(RR_CAP_DUST | RR_CAP_WASH | RR_CAP_DRY);
    CHECK(mqh_signature(&v, mqh_seen(&v)) != before);
    mqh_robot(&BRIDGE, &v, mqh_seen(&v));
    CHECK_STR(published(HA("button", "upstairs_wash")), "");
    CHECK_STR(published(HA("sensor", "upstairs_dock_fault")), "");
    forget();
}

static void test_discovery_plain(void)
{
    // No mop, no rooms: nothing to choose.
    chb_vac_t v = {.model = "roborock.vacuum.s4", .slug = "robot_abcdef", .name = "\xe6\x8e\x83\xe5\x9c\xb0"};
    const rr_features_t f = {.model = v.model, .dock = 0};
    rr_model_read(&f, &v.can);
    for (int i = 0; i < RR_PARTS; i++) {
        v.parts[i] = -1;
    }
    mqh_robot(&BRIDGE, &v, mqh_seen(&v));
    CHECK_STR(published(HA("select", "robot_abcdef_mode")), "");
    CHECK_STR(published(HA("select", "robot_abcdef_water")), "");
    CHECK_STR(published(HA("binary_sensor", "robot_abcdef_mop")), "");
    CHECK(strstr(published(HA("vacuum", "robot_abcdef")), "clean_segments") == NULL);
    has(HA("vacuum", "robot_abcdef"), "fan_speed_list", "[\"quiet\",\"balanced\",\"turbo\",\"max\",\"gentle\"]");
    forget();
}

static void test_discovery_slider(void)
{
    chb_vac_t v = mopping();
    v.can.caps |= RR_CAP_SLIDER;
    mqh_robot(&BRIDGE, &v, 0);
    const char *t = published(HA("select", "upstairs_water"));
    CHECK(t && strstr(t, "\"options\":[\"off\",\"1\",\"2\","));
    CHECK(t && strstr(t, "'29','30'] else 'None' }}")); // the whole template fits
    forget();
}

static void test_discovery_cleared(void)
{
    chb_vac_t v = mopping();
    mqh_robot(&BRIDGE, &v, UINT32_MAX);
    static char topics[SEEN_MAX][160];
    const int n = s_pubs;
    for (int i = 0; i < n; i++) {
        strcpy(topics[i], s_pub[i].topic);
    }
    forget();
    // Every topic a robot can have, whatever it was able to do.
    mqh_robot_clear(&BRIDGE, "upstairs");
    CHECK_INT(s_pubs, n);
    for (int i = 0; i < n; i++) {
        CHECK_STR(published(topics[i]), "");
    }
    forget();
}

static void test_discovery_rest(void)
{
    chb_vac_t v = mopping();
    const chb_scene_t r = {.id = 4000000000u, .name = "Before \"dinner\"", .vacs = 1};
    mqh_routine(&BRIDGE, &v, &r);
    has(HA("button", "upstairs_routine_4000000000"), "name", "\"Before \\\"dinner\\\"\"");
    has(HA("button", "upstairs_routine_4000000000"), "payload_press", "\"4000000000\"");
    has(HA("button", "upstairs_routine_4000000000"), "command_topic", "\"cmnd/chiri_7F3A/upstairs/Routine\"");
    forget();
    mqh_routine_clear(&BRIDGE, "upstairs", 4000000000u);
    CHECK_STR(published(HA("button", "upstairs_routine_4000000000")), "");
    forget();
    mqh_bridge(&BRIDGE);
    has(HA("binary_sensor", "connection"), "state_topic", "\"tele/chiri_7F3A/LWT\"");
    has(HA("sensor", "rssi"), "state_topic", "\"tele/chiri_7F3A/STATE\"");
    CHECK_INT(s_pubs, 2);
    forget();
    mqh_bridge_clear(&BRIDGE);
    CHECK_STR(published(HA("binary_sensor", "connection")), "");
    CHECK_STR(published(HA("sensor", "rssi")), "");
    forget();
}

int main(void)
{
    test_names();
    test_topic();
    test_split();
    test_codes();
    test_takes();
    test_errors();
    test_ha_state();
    test_state();
    test_state_plain();
    test_rooms();
    test_routines();
    test_rpc();
    test_discovery();
    test_discovery_plain();
    test_discovery_slider();
    test_discovery_cleared();
    test_discovery_rest();
    return check_done();
}
