// SPDX-License-Identifier: GPL-3.0-or-later
//
// Settings documents across versions: unknown keys survive an edit,
// missing keys take their default, and backups round-trip.

#include <stdlib.h>

#include "check.h"
#include "chb_settings_doc.h"

// A document as a newer version might have written it.
static const char *NEWER_MQTT =
    "{\"enabled\":true,\"host\":\"broker.example\",\"port\":1883,\"future_key\":{\"a\":[1,2]},"
    "\"prefix\":\"chiri\",\"zz_new\":\"keep me\"}";

static void test_unknown_keys_survive(void)
{
    cJSON *doc = cJSON_Parse(NEWER_MQTT);
    CHECK(doc != NULL);
    // An older version changes only what it knows.
    chb_json_set_num(doc, "port", 8883);
    chb_json_set_bool(doc, "tls", true);
    char *text = cJSON_PrintUnformatted(doc);
    cJSON *again = cJSON_Parse(text);
    CHECK_INT(chb_json_num(again, "port", 0), 8883);
    CHECK(chb_json_bool(again, "tls", false));
    CHECK_STR(chb_json_str(again, "zz_new", ""), "keep me");
    const cJSON *future = cJSON_GetObjectItemCaseSensitive(again, "future_key");
    CHECK(cJSON_IsObject(future));
    CHECK_INT(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(future, "a")), 2);
    free(text);
    cJSON_Delete(again);
    cJSON_Delete(doc);
}

static void test_defaults_and_types(void)
{
    cJSON *doc = cJSON_Parse("{\"port\":\"not a number\",\"enabled\":1}");
    CHECK_INT(chb_json_num(doc, "port", 1883), 1883);
    CHECK(chb_json_bool(doc, "enabled", false) == false); // wrong type counts as missing
    CHECK_STR(chb_json_str(doc, "prefix", "chiri"), "chiri");
    chb_json_set_str(doc, "prefix", "x");
    chb_json_set_str(doc, "prefix", NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "prefix") == NULL);
    cJSON *sub = chb_json_obj(doc, "cfg");
    chb_json_set_str(sub, "ip", "192.0.2.10");
    CHECK_STR(chb_json_str(chb_json_obj(doc, "cfg"), "ip", ""), "192.0.2.10");
    cJSON_Delete(doc);
}

static void test_versions(void)
{
    CHECK(chb_version_compare("0.4.1", "0.4.1") == 0);
    CHECK(chb_version_compare("0.4.10", "0.4.9") > 0);
    CHECK(chb_version_compare("1.0", "0.9.9") > 0);
    CHECK(chb_version_compare("0.5.0-beta1", "0.5.0") < 0);
    CHECK(chb_version_compare("0.5.0", "0.5.0-rc1") > 0);
    CHECK(chb_version_compare("0.5.0.1", "0.5.0") > 0);
    // Beta releases (docs/firmware-update.md#channels).
    CHECK(chb_version_compare("0.5.0-beta.1", "0.4.0") > 0);
    CHECK(chb_version_compare("0.5.0-beta.2", "0.5.0-beta.1") > 0);
    CHECK(chb_version_compare("0.5.0-beta.10", "0.5.0-beta.9") > 0);
    CHECK(chb_version_compare("0.5.0-beta.9", "0.5.0-beta.10") < 0);
    CHECK(chb_version_compare("0.5.0-beta.1", "0.5.0-beta.1") == 0);
    CHECK(chb_version_compare("0.5.0-beta", "0.5.0-beta.1") < 0);
    CHECK(chb_version_compare("0.5.0-beta.2", "0.5.0-rc.1") < 0);
    CHECK(chb_version_compare("0.5.0-1", "0.5.0-beta") < 0);
    CHECK(chb_version_compare("0.5.0-beta.01", "0.5.0-beta.1") == 0);
    CHECK(chb_version_compare("0.5.0-beta.3", "0.5.0") < 0);
    CHECK(chb_version_compare("0.5.1-beta.1", "0.5.0") > 0);
    CHECK(chb_version_compare("0.5.0-beta.1+abc", "0.5.0-beta.1") == 0);
}

static void test_keys(void)
{
    CHECK(chb_settings_key_valid("u00"));
    CHECK(chb_settings_key_valid("a_roborock"));
    CHECK(!chb_settings_key_valid("a_very_long_key_name"));
    CHECK(!chb_settings_key_valid("bad-key"));
    CHECK(chb_settings_is_vac_key("u07"));
    CHECK(!chb_settings_is_vac_key("u7"));
    CHECK(!chb_settings_is_vac_key("ui"));
}

static void test_backup_round_trip(void)
{
    cJSON *texts = cJSON_CreateObject();
    cJSON_AddStringToObject(texts, "net", "{\"ssid\":\"Home Network\",\"pass\":\"secret\"}");
    cJSON_AddStringToObject(texts, "u00", "{\"id\":\"0AbCdEfGhIjKlMnOpQrStU\",\"name\":\"Living Room\",\"x_new\":1}");
    cJSON_AddStringToObject(texts, "u01", "{\"id\":\"1AbCdEfGhIjKlMnOpQrStU\"}");
    cJSON_AddStringToObject(texts, "t_roborock", "{\"token\":\"never in a backup\"}");
    cJSON_AddStringToObject(texts, "odd", "not json");
    cJSON *b = chb_backup_build("0A1B", "0.1.0", 1765700000, texts);
    char *file = cJSON_Print(b);

    cJSON *parsed = chb_backup_parse(file, strlen(file));
    CHECK(parsed != NULL);
    const cJSON *docs = cJSON_GetObjectItemCaseSensitive(parsed, "docs");
    CHECK(cJSON_GetObjectItemCaseSensitive(docs, "t_roborock") == NULL);
    CHECK_INT(chb_json_num(cJSON_GetObjectItemCaseSensitive(docs, "u00"), "x_new", 0), 1);
    CHECK_STR(chb_json_str(cJSON_GetObjectItemCaseSensitive(parsed, "raw"), "odd", ""), "not json");

    cJSON *s = chb_backup_summary(parsed, "0a1b", "0.0.9");
    CHECK_STR(chb_json_str(s, "network", ""), "Home Network");
    CHECK_INT(chb_json_num(s, "vacs", 0), 2);
    CHECK(chb_json_bool(s, "same_bridge", false));
    CHECK(chb_json_bool(s, "newer", false));
    cJSON_Delete(s);
    s = chb_backup_summary(parsed, "FFFF", "0.2.0");
    CHECK(!chb_json_bool(s, "same_bridge", true));
    CHECK(!chb_json_bool(s, "newer", true));
    cJSON_Delete(s);

    CHECK(chb_backup_parse("{\"docs\":{}}", 11) == NULL);
    CHECK(chb_backup_parse("[1,2]", 5) == NULL);
    const char *bad_key = "{\"chiribridge32_backup\":1,\"docs\":{\"a-b\":{}}}";
    CHECK(chb_backup_parse(bad_key, strlen(bad_key)) == NULL);

    cJSON_Delete(parsed);
    free(file);
    cJSON_Delete(b);
    cJSON_Delete(texts);
}

// Every document a release wrote must still be readable (upgrade). The
// fixtures under fixtures/settings/<version>/ are what that version wrote.
static void test_release_fixtures(void)
{
    const char *files[] = {
        "fixtures/settings/0.1.0/backup.json",
    };
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        size_t len = 0;
        char *text = check_read_file(files[i], &len);
        if (!text) {
            continue;
        }
        cJSON *b = chb_backup_parse(text, len);
        CHECK(b != NULL);
        const cJSON *docs = cJSON_GetObjectItemCaseSensitive(b, "docs");
        const cJSON *mqtt = cJSON_GetObjectItemCaseSensitive(docs, "mqtt");
        CHECK(chb_json_num(mqtt, "port", 0) > 0);
        CHECK(chb_json_str(cJSON_GetObjectItemCaseSensitive(docs, "u00"), "id", NULL) != NULL);
        cJSON_Delete(b);
        free(text);
    }
}

static void test_lang_codes(void)
{
    // The form only: codes the firmware has never heard of are fine.
    CHECK(chb_settings_lang_valid("en"));
    CHECK(chb_settings_lang_valid("zh-Hant"));
    CHECK(chb_settings_lang_valid("pt-BR"));
    CHECK(chb_settings_lang_valid("yue-Hant-HK"));
    CHECK(chb_settings_lang_valid("en-XA"));
    CHECK(chb_settings_lang_valid("abc-12345678"));
    CHECK(!chb_settings_lang_valid(NULL));
    CHECK(!chb_settings_lang_valid(""));
    CHECK(!chb_settings_lang_valid("e"));
    CHECK(!chb_settings_lang_valid("EN"));
    CHECK(!chb_settings_lang_valid("engl"));
    CHECK(!chb_settings_lang_valid("en-"));
    CHECK(!chb_settings_lang_valid("en--US"));
    CHECK(!chb_settings_lang_valid("en_US"));
    CHECK(!chb_settings_lang_valid("en-123456789"));
    CHECK(chb_settings_lang_valid("zh-Hant-TW-xyz1")); // 15 characters
    CHECK(!chb_settings_lang_valid("zh-Hant-TW-xyz12"));
    CHECK(!chb_settings_lang_valid("en\"><script>"));
}

int main(void)
{
    test_unknown_keys_survive();
    test_defaults_and_types();
    test_versions();
    test_lang_codes();
    test_keys();
    test_backup_round_trip();
    test_release_fixtures();
    return check_done();
}
