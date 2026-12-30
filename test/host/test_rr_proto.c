// SPDX-License-Identifier: GPL-3.0-or-later
//
// rr_proto.h against frames, keys and signatures made by another
// implementation of the protocol, with made-up keys.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "rr_proto.h"

static const rr_keys_t KEYS = {.local_key = "0123456789abcdef", .connect_nonce = 12345, .ack_nonce = 23456};
static const char PAYLOAD[] =
    "{\"dps\":{\"101\":\"{\\\"id\\\":7,\\\"method\\\":\\\"get_status\\\",\\\"params\\\":[]}\"},\"t\":1767000000}";
#define TS 1767000000u

static const char V1[] =
    "312e300000000100001267695247c000650060104288cc362eb374a9d7e78c4c60740384b1c179a125dfd72a80fb500b7589ccd8fef11ff96f"
    "d14d7f2a5472d9850ac940b8219ca294967b8a7c8e17ab3acd0fe24a4bf593763d0493a00319aa9acb57465e6d0b3dc7d1bb9984b30752878d"
    "edcf88d4b1";
static const char L01[] =
    "4c30310000000200001268695247c000040063f284f57b86277d75aff4e1c2ad4e5d3173f873d14b309a58f0b6f67ac0292d272c2540a39626"
    "1a48ae010ffd3c6c077b36a91471d5334cdeba48e4a373ac8c3479eae379559929d26ab986381be229a572aa17bdeabe74d0dd06c28929a90d"
    "3e3a6ce7f67509be";
static const char HELLO[] = "4c30310000000100003039695247c0000006099b03";
static const char ANNOUNCE[] =
    "312e300000000900010030773ca9f1cdfe55acae004b63eee88e20a89c88ac873d619d284520c4319115743602d3c5b5aa0c67d49083811c49"
    "eb0cbda6b319";
static const char MAP[] =
    "676969357159796800000000000000002a00000000000000a1217a8d343ff95519a5f2499bd44abf5c64d2f5d37106acf7bf521a54a52bfead"
    "20db0d780c5dafd3511736afada489";
static const char GZ[] = "1f8b08000000000000132b2a52c84d2c5048cecf2b49cd2b01003de63ad70e000000";

static size_t unhex(const char *s, uint8_t *out)
{
    size_t n = strlen(s) / 2;
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        sscanf(s + 2 * i, "%2x", &v);
        out[i] = (uint8_t)v;
    }
    return n;
}

static void test_frame(const char *hex, rr_version_t v, uint16_t protocol, uint32_t seq, uint32_t random)
{
    uint8_t want[256];
    size_t want_len = unhex(hex, want), len = 0, n = 0;
    uint8_t *got = rr_frame_build(v, &KEYS, protocol, seq, random, TS, PAYLOAD, strlen(PAYLOAD), false, &len);
    CHECK_INT(len, want_len);
    CHECK(got && len == want_len && memcmp(got, want, len) == 0);
    free(got);

    got = rr_frame_build(v, &KEYS, protocol, seq, random, TS, PAYLOAD, strlen(PAYLOAD), true, &len);
    CHECK(got && len == want_len + 4 && got[2] == 0 && got[3] == want_len && memcmp(got + 4, want, want_len) == 0);
    free(got);

    rr_frame_t f;
    CHECK(rr_frame_parse(want, want_len, &f));
    CHECK_INT(f.version, v);
    CHECK_INT(f.protocol, protocol);
    CHECK_INT(f.seq, seq);
    CHECK_INT(f.random, random);
    CHECK_INT(f.ts, TS);
    uint8_t *text = rr_frame_open(&f, &KEYS, &n);
    CHECK_STR((char *)text, PAYLOAD);
    CHECK_INT(n, strlen(PAYLOAD));
    free(text);

    rr_keys_t other = KEYS;
    other.local_key[0] = 'x';
    CHECK(!rr_frame_open(&f, &other, &n));
    // Cut short, and with one bit wrong.
    CHECK(!rr_frame_parse(want, want_len - 1, &f));
    want[30] ^= 1;
    CHECK(!rr_frame_parse(want, want_len, &f));
}

static void test_headers(void)
{
    uint8_t want[64], got[RR_HEADER_LEN];
    CHECK_INT(unhex(HELLO, want), RR_HEADER_LEN);
    rr_header_build(got, RR_L01, RR_HELLO, 1, 12345, TS);
    CHECK(memcmp(got, want, sizeof(got)) == 0);
    rr_frame_t f;
    CHECK(rr_frame_parse(got, sizeof(got), &f));
    CHECK(f.version == RR_L01 && f.protocol == RR_HELLO && f.seq == 1 && f.random == 12345 && !f.payload);
    // Robots answer a hello with zeros where the checksum would be.
    rr_header_build(got, RR_L01, RR_HELLO_REPLY, 1, 0x4000abcd, TS);
    memset(got + 17, 0, 4);
    CHECK(rr_frame_parse(got, sizeof(got), &f));
    CHECK(f.version == RR_L01 && f.protocol == RR_HELLO_REPLY && f.random == 0x4000abcd && !f.payload);
    got[20] = 1;
    CHECK(!rr_frame_parse(got, sizeof(got), &f));
    rr_header_build(got, RR_L01, RR_HELLO, 1, 12345, TS);
    memcpy(got, "B01", 3); // a protocol of other models
    CHECK(!rr_frame_parse(got, sizeof(got), &f));
}

static void test_announce(void)
{
    uint8_t raw[128];
    size_t n = unhex(ANNOUNCE, raw);
    char duid[48], ip[16];
    CHECK(rr_announce_parse(raw, n, duid, sizeof(duid), ip, sizeof(ip)));
    CHECK_STR(duid, "abc123");
    CHECK_STR(ip, "192.0.2.7");
    CHECK(!rr_announce_parse(raw, n - 1, duid, sizeof(duid), ip, sizeof(ip)));
    CHECK(!rr_announce_parse(raw, 3, duid, sizeof(duid), ip, sizeof(ip)));
    raw[20] ^= 4;
    CHECK(!rr_announce_parse(raw, n, duid, sizeof(duid), ip, sizeof(ip)));
}

static void test_json(void)
{
    char *s = rr_request_json(7, "get_status", NULL, TS, NULL, NULL);
    CHECK_STR(s, PAYLOAD);
    free(s);
    static const uint8_t NONCE[16] = {0, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd,
                                      0xee, 0xff};
    s = rr_request_json(42, "get_map_v1", "{}", TS, "gii5qYyh", NONCE);
    CHECK_STR(s, "{\"dps\":{\"101\":\"{\\\"id\\\":42,\\\"method\\\":\\\"get_map_v1\\\",\\\"params\\\":{},\\\"security"
                 "\\\":{\\\"endpoint\\\":\\\"gii5qYyh\\\",\\\"nonce\\\":\\\"00112233445566778899aabbccddeeff\\\"}}\"},"
                 "\"t\":1767000000}");
    free(s);

    rr_reply_t r;
    CHECK(rr_reply_parse("{\"t\":1,\"dps\":{\"102\":\"{\\\"id\\\":7,\\\"result\\\":[\\\"ok\\\"]}\"}}", &r));
    CHECK_INT(r.id, 7);
    CHECK(cJSON_IsArray(r.result) && !r.error && !r.dps);
    rr_reply_free(&r);
    CHECK(rr_reply_parse("{\"dps\":{\"102\":\"{\\\"id\\\":8,\\\"error\\\":{\\\"code\\\":-10007}}\"}}", &r));
    CHECK(r.id == 8 && !r.result && r.error);
    rr_reply_free(&r);
    // What the robot says by itself.
    CHECK(rr_reply_parse("{\"dps\":{\"121\":8,\"122\":100},\"t\":2}", &r));
    CHECK(r.id == -1 && !r.result && cJSON_GetObjectItem(r.dps, "121"));
    rr_reply_free(&r);
    CHECK(!rr_reply_parse("{\"t\":2}", &r));
    CHECK(!rr_reply_parse("nonsense", &r));
    CHECK(!rr_reply_parse("{\"dps\":{}}", &r));
}

// `data` as the payload of a map message, freshly allocated.
static uint8_t *copy(const uint8_t *data, size_t len)
{
    uint8_t *p = malloc(len);
    memcpy(p, data, len);
    return p;
}

static void test_map(void)
{
    static const uint8_t NONCE[16] = {0, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd,
                                      0xee, 0xff};
    uint8_t raw[128], gz[64];
    size_t n = unhex(MAP, raw), gz_len = unhex(GZ, gz), len = 0;
    rr_map_parts_t m = {0};
    rr_frame_t f = {.protocol = RR_MAP, .seq = 9, .random = 77, .ts = TS};
    uint8_t *whole = rr_map_add(&m, &f, copy(raw, n), n, "gii5qYyh", &len);
    CHECK(whole && len == n);
    size_t out_len = 0;
    uint8_t *out = rr_map_open(whole, len, NONCE, &out_len);
    CHECK_INT(rr_map_id(whole), 42);
    CHECK(out && out_len == gz_len && memcmp(out, gz, gz_len) == 0);
    free(out);
    uint8_t wrong[16] = {1};
    CHECK(!rr_map_open(whole, len, wrong, &out_len));
    free(whole);

    // Three parts, the last one first, one of them twice; and a part of an
    // answer given up before it.
    static const int ORDER[] = {2, 0, 0, 1};
    size_t third = n / 3;
    f = (rr_frame_t){.protocol = RR_MAP_PART, .seq = 3, .random = 70, .ts = TS};
    CHECK(!rr_map_add(&m, &f, copy(raw, 10), 10, "gii5qYyh", &len));
    whole = NULL;
    for (int i = 0; i < 4; i++) {
        int k = ORDER[i];
        f = (rr_frame_t){.protocol = k == 2 ? RR_MAP : RR_MAP_PART, .seq = 100 + (uint32_t)k, .random = 78, .ts = TS};
        size_t part = k == 2 ? n - 2 * third : third;
        CHECK(!whole);
        whole = rr_map_add(&m, &f, copy(raw + (size_t)k * third, part), part, "gii5qYyh", &len);
    }
    CHECK(whole && len == n && memcmp(whole, raw, n) == 0);
    free(whole);
    // Someone else's map, on the same topic.
    f = (rr_frame_t){.protocol = RR_MAP, .seq = 1, .random = 79, .ts = TS};
    CHECK(!rr_map_add(&m, &f, copy(raw, n), n, "AAAAAAAA", &len));
    rr_map_clear(&m);
}

static void test_cloud(void)
{
    const rr_rriot_t r = {.u = "user", .s = "secret", .k = "key", .h = "hmackey"};
    char user[9], password[17], endpoint[9], text[400];
    rr_mqtt_user(&r, user);
    rr_mqtt_password(&r, password);
    rr_endpoint(&r, endpoint);
    CHECK_STR(user, "c6d6afb9");
    CHECK_STR(password, "938f62d6603bde9c");
    CHECK_STR(endpoint, "gii5qYyh");
    rr_hawk(&r, "/v2/user/homes/12", NULL, NULL, "abcdef", TS, text, sizeof(text));
    CHECK_STR(text, "Hawk id=\"user\", s=\"secret\", ts=\"1767000000\", nonce=\"abcdef\", "
                    "mac=\"8Fl9k5amWQ+MNYp4MhfHRIErNXsifzuleSN8OQYBEPg=\"");
    CHECK(rr_password("pa55 word", "0123456789abcdef", text, sizeof(text)));
    CHECK_STR(text, "ZVWtQiftHc+RkvhHyLGsZQ==");
    CHECK(!rr_password("pa55 word", "short", text, sizeof(text)));
    rr_client_id("someone@example.com", "device", text, sizeof(text));
    CHECK_STR(text, "kmYti2PUNWQsTgFa5axOfg==");
    CHECK(rr_url_ok("https://usiot.roborock.com"));
    CHECK(rr_url_ok("ssl://mqtt-us-3.roborock.com:8883"));
    CHECK(rr_url_ok("https://roborock.com/x"));
    CHECK(!rr_url_ok("http://usiot.roborock.com"));
    CHECK(!rr_url_ok("https://evilroborock.com"));
    CHECK(!rr_url_ok("https://roborock.com.example.org"));
    CHECK(!rr_url_ok("https://example.org/roborock.com"));
    CHECK(!rr_url_ok("https://a.roborock.com@example.org"));
    CHECK(!rr_url_ok("https://usiot.roborock.com:1@example.org"));
}

int main(void)
{
    test_frame(V1, RR_V1, RR_CLOUD_REQUEST, 1, 4711);
    test_frame(L01, RR_L01, RR_LOCAL, 2, 4712);
    test_headers();
    test_announce();
    test_json();
    test_map();
    test_cloud();
    return check_done();
}
