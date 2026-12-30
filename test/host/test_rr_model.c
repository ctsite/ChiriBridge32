// SPDX-License-Identifier: GPL-3.0-or-later
//
// rr_model.h: what models can do, their settings, and get_status.

#include <string.h>

#include "check.h"
#include "rr_model.h"

static rr_model_t model(const char *name, uint64_t features, const char *more, int dock)
{
    rr_model_t m;
    rr_features_t f = {.model = name, .features = features, .more = more, .dock = dock};
    rr_model_read(&f, &m);
    return m;
}

static void test_caps(void)
{
    // S7 MaxV with its washing dock.
    rr_model_t m = model("roborock.vacuum.a27", 636084721975295ull, "0000000000002000", 3);
    CHECK(m.caps & RR_CAP_ROOMS);
    CHECK(m.caps & RR_CAP_MOP);
    CHECK(m.caps & RR_CAP_MOP_ONLY);
    CHECK(m.caps & RR_CAP_CAMERA);
    CHECK(m.caps & RR_CAP_DUST);
    CHECK(m.caps & RR_CAP_WASH);
    CHECK(!(m.caps & (RR_CAP_SMART | RR_CAP_SLIDER)));
    CHECK_INT(m.n_fan, 6);
    CHECK_INT(m.fan[4], 108);
    CHECK_INT(m.fan[5], 105);
    CHECK_INT(m.n_water, 4);
    // A vacuum without a mop, on a plain dock, then on one that empties it.
    m = model("roborock.vacuum.a34", 0, "", 0);
    CHECK(!(m.caps & (RR_CAP_MOP | RR_CAP_ROUTE | RR_CAP_DUST | RR_CAP_WASH | RR_CAP_DRY | RR_CAP_CAMERA)));
    CHECK_INT(m.n_water, 0);
    CHECK(model("roborock.vacuum.a34", 0, "", 5).caps & RR_CAP_DUST);
    CHECK(!(model("roborock.vacuum.a34", 0, "", 5).caps & RR_CAP_WASH));
    // Before the dock is known it has none.
    CHECK(!(model("roborock.vacuum.a27", 0, "", -1).caps & RR_CAP_DUST));
    // S4: rooms only when it says so.
    static const uint16_t IDS[] = {111, 116, 119};
    rr_features_t f = {.model = "roborock.vacuum.s4", .ids = IDS, .n_ids = 3, .dock = 0};
    rr_model_read(&f, &m);
    CHECK((m.caps & RR_CAP_ROOMS) && (m.caps & RR_CAP_LED));
    f.n_ids = 1;
    rr_model_read(&f, &m);
    CHECK(!(m.caps & (RR_CAP_ROOMS | RR_CAP_LED)));
    // Bit 106 is the third bit of the 27th digit from the end.
    char more[33] = "00000000000000000000000000000000";
    more[32 - 27] = '4';
    m = model("roborock.vacuum.a144", 8, more, 14);
    CHECK(m.caps & RR_CAP_SLIDER);
    CHECK(m.caps & RR_CAP_CAMERA);
    CHECK_INT(m.water[1], 221);
    CHECK_INT(m.n_water, 8);
    CHECK(m.caps & RR_CAP_DRY);
    // One nobody has seen yet.
    m = model("roborock.vacuum.a999", 0, NULL, 14);
    CHECK((m.caps & RR_CAP_MOP) && (m.caps & RR_CAP_ROOMS));
    CHECK_STR(rr_model_name("roborock.vacuum.a27"), "S7 MaxV");
    CHECK(!rr_model_name("roborock.vacuum.a999"));
    CHECK(!rr_model_name(NULL));
    for (int i = 0; i < RR_CAP_COUNT; i++) {
        CHECK(rr_cap_name((rr_cap_ix_t)i)[0]);
    }
}

static void test_modes(void)
{
    rr_model_t m = model("roborock.vacuum.a27", 0, "", 3);
    CHECK_INT(rr_mode_of(&m, 102, 200, 300), RR_VACUUM);
    CHECK_INT(rr_mode_of(&m, 102, 202, 300), RR_VACUUM_MOP);
    CHECK_INT(rr_mode_of(&m, 105, 202, 300), RR_MOP);
    CHECK_INT(rr_mode_of(&m, 106, 204, 302), RR_CUSTOM);
    CHECK_INT(rr_mode_of(&m, 110, 209, 306), RR_SMART);
    CHECK(rr_mode_has(&m, RR_MOP) && rr_mode_has(&m, RR_CUSTOM) && !rr_mode_has(&m, RR_SMART));
    CHECK(!rr_mode_has(&m, RR_MODE_UNKNOWN));

    int fan = 104, water = 203, route = 301;
    rr_mode_codes(&m, RR_MOP, &fan, &water, &route);
    CHECK(fan == 105 && water == 203 && route == 301);
    rr_mode_codes(&m, RR_VACUUM_MOP, &fan, &water, &route);
    CHECK(fan == 102 && water == 203 && route == 301);
    rr_mode_codes(&m, RR_VACUUM, &fan, &water, &route);
    CHECK(fan == 102 && water == 200 && route == 300);
    rr_mode_codes(&m, RR_VACUUM_MOP, &fan, &water, &route);
    CHECK(water == 202);
    rr_mode_codes(&m, RR_CUSTOM, &fan, &water, &route);
    CHECK(fan == 106 && water == 204 && route == 302);

    m = model("roborock.vacuum.a34", 0, "", 0);
    CHECK_INT(rr_mode_of(&m, 105, 0, -1), RR_VACUUM);
    fan = 104;
    rr_mode_codes(&m, RR_VACUUM, &fan, &water, &route);
    CHECK(fan == 104 && water == -1 && route == -1);
    CHECK_INT(rr_mode_from_name("vacuum_mop"), RR_VACUUM_MOP);
    CHECK_INT(rr_mode_from_name("nothing"), RR_MODE_UNKNOWN);

    // Suction on a slider: every strength comes back as itself.
    static const char *const MODELS[] = {"roborock.vacuum.a27", "roborock.vacuum.a34", "roborock.vacuum.a124"};
    for (int k = 0; k < 3; k++) {
        m = model(MODELS[k], 0, "", 0);
        int last = 0;
        for (int i = 0; i < m.n_fan; i++) {
            int p = rr_fan_percent(&m, m.fan[i]);
            if (p >= 0) {
                CHECK_INT(rr_fan_from_percent(&m, p), m.fan[i]);
                last = p > last ? p : last;
            }
        }
        CHECK_INT(last, 100);
        CHECK(rr_fan_from_percent(&m, 1) == rr_fan_from_percent(&m, 0));
    }
    CHECK_INT(rr_fan_percent(&m, 106), -1);
}

static rr_status_t status(const char *json)
{
    rr_status_t s;
    cJSON *j = cJSON_Parse(json);
    CHECK(rr_status_read(j, &s));
    cJSON_Delete(j);
    return s;
}

static void test_status(void)
{
    rr_status_t s = status(
        "[{\"msg_ver\":2,\"msg_seq\":458,\"state\":8,\"battery\":100,\"clean_time\":1176,\"clean_area\":20965000,"
        "\"error_code\":0,\"map_present\":1,\"in_cleaning\":0,\"fan_power\":102,\"water_box_mode\":202,\"mop_mode\":300,"
        "\"water_box_carriage_status\":1,\"map_status\":3,\"dock_type\":3,\"dock_error_status\":0,\"dss\":168}]");
    CHECK_INT(s.phase, RR_CHARGED);
    CHECK(rr_phase_docked(s.phase));
    CHECK_INT(s.map, 0);
    CHECK_INT(s.area_cm2, 209650);
    CHECK_INT(s.time_s, 1176);
    CHECK_INT(s.progress, -1);
    CHECK(s.mop_on && !s.locked);
    // 168 = 10 10 10 00: all three are all right
    CHECK(s.clean_water == RR_TANK_OK && s.dirty_water == RR_TANK_OK && s.dust_bag == RR_TANK_OK);
    CHECK_INT(s.fluid, RR_TANK_UNKNOWN);
    // 84 = 01 01 01 00: all three want attention
    s = status("{\"state\":3,\"dss\":84}");
    CHECK(s.clean_water == RR_TANK_CHECK && s.dirty_water == RR_TANK_CHECK && s.dust_bag == RR_TANK_CHECK);

    s = status("{\"state\":18,\"battery\":80,\"map_status\":252,\"clean_percent\":37,\"in_cleaning\":3}");
    CHECK_INT(s.phase, RR_CLEANING);
    CHECK_INT(s.map, -1);
    CHECK_INT(s.progress, 37);
    CHECK_INT(s.cleaning, 3);
    CHECK_INT(s.fan, -1);
    CHECK_INT(s.dust_bag, RR_TANK_UNKNOWN);
    CHECK_INT(status("{\"state\":8,\"battery\":50}").phase, RR_CHARGING);
    CHECK_INT(status("{\"state\":8,\"battery\":50,\"dry_status\":1}").phase, RR_DRYING);
    CHECK_INT(status("{\"state\":10}").phase, RR_PAUSED);
    CHECK_INT(status("{\"state\":12,\"error_code\":5}").phase, RR_ERROR);
    CHECK_INT(status("{\"state\":26}").phase, RR_RETURNING);
    CHECK_INT(status("{\"state\":77}").phase, RR_BUSY);
    CHECK_INT(status("{\"state\":3,\"dss\":2049}").fluid, RR_TANK_OK);
    CHECK_INT(status("{\"state\":3,\"dss\":2049}").clean_water, RR_TANK_OK);

    cJSON *j = cJSON_Parse("[\"ok\"]");
    CHECK(!rr_status_read(j, &s));
    CHECK(!rr_status_read(NULL, &s));
    cJSON_Delete(j);
    for (int i = 0; i < RR_PHASES; i++) {
        CHECK(rr_phase_name((rr_phase_t)i)[0]);
    }
}

static void test_parts(void)
{
    int left[RR_PARTS];
    cJSON *j = cJSON_Parse("[{\"main_brush_work_time\":540000,\"side_brush_work_time\":9999999,"
                           "\"dust_collection_work_times\":1216}]");
    CHECK(rr_parts_read(j, left));
    CHECK_INT(left[RR_PART_MAIN_BRUSH], 50);
    CHECK_INT(left[RR_PART_SIDE_BRUSH], 0);
    CHECK_INT(left[RR_PART_FILTER], -1);
    cJSON_Delete(j);
    // How often the dock emptied the dustbin is no part's life.
    j = cJSON_Parse("[{\"dust_collection_work_times\":1216}]");
    CHECK(!rr_parts_read(j, left));
    cJSON_Delete(j);
    CHECK(!rr_parts_read(NULL, left));
}

static void test_methods(void)
{
    CHECK(rr_method_ok("get_status"));
    CHECK(rr_method_ok("app_start_wash"));
    CHECK(rr_method_ok("set_server_timer"));
    CHECK(rr_method_ok("load_multi_map"));
    CHECK(!rr_method_ok("app_delete_wifi"));
    CHECK(!rr_method_ok("del_map"));
    CHECK(!rr_method_ok("reset_homesec_password"));
    CHECK(!rr_method_ok("matter.reset"));
    CHECK(!rr_method_ok("miIO.anything"));
    CHECK(!rr_method_ok(""));
    CHECK(!rr_method_ok("x\",\"method\":\"del_map"));
    CHECK(rr_method_ok("map")); // part of a word on the list isn't the word
    CHECK(rr_method_once("app_rc_move"));
    CHECK(rr_method_once("check_homesec_password"));
    // A robot that doesn't take it at home gets it through the cloud.
    CHECK(rr_method_video("send_sdp_to_robot") && rr_method_video("get_turn_server") && !rr_method_video("get_status"));
    CHECK(!rr_method_once("send_sdp_to_robot") && !rr_method_once("send_ice_to_robot"));
    CHECK(!rr_method_once("get_status"));
}

int main(void)
{
    test_caps();
    test_modes();
    test_status();
    test_parts();
    test_methods();
    return check_done();
}
