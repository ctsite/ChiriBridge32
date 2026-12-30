// SPDX-License-Identifier: GPL-3.0-or-later
//
// rr_sched.h: both kinds of schedules, read and written.

#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "rr_sched.h"

static rr_scheds_t s_l;

static bool same(cJSON *got, const char *want)
{
    cJSON *w = cJSON_Parse(want);
    const bool ok = w && cJSON_Compare(got, w, true);
    if (!ok) {
        char *t = cJSON_PrintUnformatted(got);
        printf("  got  %s\n  want %s\n", t, want);
        free(t);
    }
    cJSON_Delete(got);
    cJSON_Delete(w);
    return ok;
}

static void test_cron(void)
{
    rr_sched_t s = {0};
    char t[48];
    CHECK(rr_sched_cron_read("30 9 * * 1,2,3", &s));
    CHECK_INT(s.h, 9);
    CHECK_INT(s.m, 30);
    CHECK_INT(s.days, 0x0e);
    CHECK(!s.once && !s.other);
    rr_sched_cron(&s, false, t, sizeof(t));
    CHECK_STR(t, "30 9 * * 1,2,3");
    rr_sched_cron(&s, true, t, sizeof(t));
    CHECK_STR(t, "30 9 ? * 1,2,3");
    CHECK(rr_sched_cron_read("00 11 ? * 5-7", &s)); // Friday to Sunday
    CHECK_INT(s.days, 0x61);
    CHECK(rr_sched_cron_read("0 7 * * *", &s));
    CHECK_INT(s.days, 0x7f);
    // Once
    CHECK(rr_sched_cron_read("15 23 18 10 *", &s));
    CHECK(s.once);
    CHECK_INT(s.day, 18);
    CHECK_INT(s.month, 10);
    rr_sched_cron(&s, true, t, sizeof(t));
    CHECK_STR(t, "15 23 18 10 ?");
    // More than the page can show
    static const char *const OTHER[] = {"*/5 9 * * 1", "0 9 1 * *", "0 9 * * MON", "0 9 * * 1,", "0 9 * * 5-2", "0 9 * *",
                                        "0 9 * * 1 2026", "0 24 * * 1", "60 1 * * 1", "", "0 9 1 1 1", "0 9 * * 8"};
    for (size_t i = 0; i < sizeof(OTHER) / sizeof(OTHER[0]); i++) {
        CHECK(!rr_sched_cron_read(OTHER[i], &s) && s.other);
    }
    CHECK(!rr_sched_cron_read(NULL, &s));
}

static void test_older(void)
{
    cJSON *j = cJSON_Parse(
        "[[\"1488667794\",\"on\",[\"30 9 * * 1,2\",[\"start_clean\",{\"fan_power\":104,\"water_box_mode\":203,"
        "\"mop_mode\":300,\"repeat\":2,\"segments\":\"16,17\",\"new\":7}]]],"
        "[\"3549434\",\"off\",[\"00 11 * * 0,6\",[\"start_clean\",\"\"]]],"
        "[\"5\",\"on\",[\"0 8 * * 1\",[\"start_clean\",102,\"16\"]]],"
        "[\"6\",\"on\",[\"0 8 * * 1\",[\"app_start_patrol\",{}]]],"
        "[\"only-an-id\"],\"junk\"]");
    CHECK(rr_scheds_read(j, &s_l));
    cJSON_Delete(j);
    CHECK_INT(s_l.n, 4);
    rr_sched_t *s = &s_l.s[0];
    CHECK_STR(s->id, "1488667794");
    CHECK(s->on && !s->other);
    CHECK_INT(s->fan, 104);
    CHECK_INT(s->water, 203);
    CHECK_INT(s->route, 300);
    CHECK_INT(s->repeat, 2);
    CHECK_INT(s->n_rooms, 2);
    CHECK_INT(s->rooms[1], 17);
    CHECK(!s_l.s[1].on && !s_l.s[1].other);
    CHECK_INT(s_l.s[1].fan, -1);
    CHECK_INT(s_l.s[1].n_rooms, 0);
    CHECK(s_l.s[2].other); // settings by position
    CHECK(s_l.s[3].other); // not a cleaning
    // What wasn't changed stays, unknown settings too.
    s->n_rooms = 0;
    s->fan = 102;
    CHECK(same(rr_sched_params(s, false, 0),
               "[[\"1488667794\",[\"30 9 * * 1,2\",[\"start_clean\",{\"fan_power\":102,\"water_box_mode\":203,"
               "\"mop_mode\":300,\"repeat\":2,\"segments\":\"0\",\"new\":7}]]]]"));
    // One that says nothing goes on saying nothing.
    CHECK(same(rr_sched_params(&s_l.s[1], false, 0),
               "[[\"3549434\",[\"0 11 * * 0,6\",[\"start_clean\",{}]]]]"));
    rr_scheds_free(&s_l);
    CHECK(!rr_scheds_read(NULL, &s_l));
    cJSON *u = cJSON_CreateString("unknown_method");
    CHECK(!rr_scheds_read(u, &s_l));
    cJSON_Delete(u);
}

static void test_newer(void)
{
    cJSON *j = cJSON_Parse(
        "[{\"id\":42001,\"cron\":\"15 23 ? * 0,1,2,3,4,5,6\",\"repeated\":true,\"enabled\":true,\"param\":{\"id\":1,"
        "\"method\":\"server_scheduled_start\",\"params\":[{\"repeat\":1,\"water_box_mode\":202,\"segments\":\"0\","
        "\"fan_power\":102,\"mop_mode\":300,\"clean_mop\":1,\"map_index\":-1,\"name\":\"1792329301298\"}]}},"
        // The settings as text, the ID too
        "{\"id\":\"42002\",\"cron\":\"0 9 ? * 1\",\"enabled\":false,\"param\":\"{\\\"method\\\":\\\"server_scheduled_start\\\","
        "\\\"params\\\":[{\\\"segments\\\":\\\"20,17\\\",\\\"map_index\\\":1,\\\"name\\\":\\\"1792291817258\\\"}]}\"},"
        // Its schedule is gone from the robot
        "{\"id\":42003,\"cron\":\"0 9 ? * 1\",\"enabled\":true,\"param\":{\"method\":\"server_scheduled_start\","
        "\"params\":[{\"name\":\"3\"}]}},"
        // Not one of a robot
        "{\"id\":42004,\"cron\":\"0 9 ? * 1\",\"param\":null}]");
    CHECK(rr_scheds_read_jobs(j, &s_l));
    cJSON_Delete(j);
    CHECK_INT(s_l.n, 3);
    CHECK_STR(s_l.s[0].id, "1792329301298");
    CHECK_STR(s_l.s[0].job, "42001");
    CHECK_STR(s_l.s[1].job, "42002");
    CHECK_INT(s_l.s[1].rooms[0], 20);
    // What the robot says decides whether they are on. The second is listed
    // the S6 MaxV's way.
    j = cJSON_Parse("[[\"1792329301298\",\"off\",-1],[\"Y 1792291817258 1 1 0 9 * * 1 app_start\",0]]");
    CHECK(rr_scheds_read_robot(j, &s_l));
    cJSON_Delete(j);
    CHECK(!s_l.s[0].on && s_l.s[1].on);
    CHECK_STR(s_l.s[1].wire, "Y 1792291817258 1 1 0 9 * * 1 app_start");
    CHECK(!s_l.s[2].on && s_l.s[2].other);

    // As the maker's app writes them.
    CHECK(same(rr_sched_params(&s_l.s[0], true, 0),
               "{\"data\":[[\"1792329301298\",[\"15 23 * * 0,1,2,3,4,5,6\",[\"start_clean\",{\"repeat\":1,"
               "\"water_box_mode\":202,\"segments\":\"0\",\"fan_power\":102,\"mop_mode\":300,\"clean_mop\":1,"
               "\"map_index\":-1}]]]],\"need_retry\":1}"));
    // Every setting is there, and the rooms keep their floor.
    CHECK(same(rr_sched_job(&s_l.s[1], false, RR_SCHED_SAME),
               "{\"cron\":\"0 9 ? * 1\",\"repeated\":true,\"enabled\":true,\"param\":{\"id\":1,\"method\":"
               "\"server_scheduled_start\",\"params\":[{\"segments\":\"20,17\",\"map_index\":1,\"fan_power\":102,"
               "\"water_box_mode\":202,\"mop_mode\":300,\"repeat\":1,\"clean_mop\":1,\"name\":\"1792291817258\"}]}}"));
    rr_scheds_free(&s_l);
    // A new one
    rr_sched_t s = {.id = "1792329301298", .on = true, .once = true, .h = 23, .m = 15, .day = 18, .month = 10,
                    .fan = 102, .water = 202, .route = 300, .repeat = 1};
    CHECK(same(rr_sched_job(&s, true, 0),
               "{\"id\":\"\",\"cron\":\"15 23 18 10 ?\",\"repeated\":false,\"enabled\":true,\"param\":{\"id\":1,"
               "\"method\":\"server_scheduled_start\",\"params\":[{\"repeat\":1,\"water_box_mode\":202,\"segments\":\"0\","
               "\"fan_power\":102,\"mop_mode\":300,\"clean_mop\":1,\"map_index\":-1,\"name\":\"1792329301298\"}]}}"));
}

static int newer_of(const char *text)
{
    cJSON *j = cJSON_Parse(text);
    const int n = rr_sched_newer(j);
    cJSON_Delete(j);
    return n;
}

static void test_kind(void)
{
    CHECK_INT(newer_of("[{\"local_info\":{\"featureset\":1}}]"), 1);
    CHECK_INT(newer_of("[{\"local_info\":{\"featureset\":2}}]"), 0);
    CHECK_INT(newer_of("{\"local_info\":{\"featureset\":\"4294967297\"}}"), 1);
    CHECK_INT(newer_of("[{\"local_info\":{\"featureset\":4294967296}}]"), 0);
    CHECK_INT(newer_of("[{\"local_info\":{}}]"), -1);
    CHECK_INT(newer_of("[]"), -1);
    CHECK_INT(newer_of("null"), -1);
    cJSON *e = cJSON_Parse("{\"code\":-10005,\"message\":\"timer type error\"}");
    CHECK(rr_sched_wrong_kind(e));
    cJSON_Delete(e);
    e = cJSON_Parse("{\"code\":-10005,\"message\":\"Param error\"}");
    CHECK(!rr_sched_wrong_kind(e));
    cJSON_Delete(e);
    CHECK(!rr_sched_wrong_kind(NULL));
}

static void test_job_id(void)
{
    static const struct {
        const char *json, *id;
    } T[] = {{"\"42001\"", "42001"}, {"42001", "42001"}, {"{\"id\":42001}", "42001"}, {"\"done\"", ""}, {"true", ""}, {"null", ""}};
    for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++) {
        char id[24];
        cJSON *j = cJSON_Parse(T[i].json);
        CHECK(rr_sched_job_id(j, id, sizeof(id)) == (T[i].id[0] != 0));
        CHECK_STR(id, T[i].id);
        cJSON_Delete(j);
    }
}

int main(void)
{
    test_cron();
    test_older();
    test_newer();
    test_kind();
    test_job_id();
    return check_done();
}
