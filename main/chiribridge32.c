// SPDX-License-Identifier: GPL-3.0-or-later
//
// Boot sequence: settings and logs first, then the network, the robots,
// the web page, the chosen platform (HomeKit or Matter) and MQTT.
// docs/architecture.md describes the pieces.

#include <string.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "chb_button.h"
#include "chb_config_gen.h"
#include "chb_core.h"
#include "chb_homekit.h"
#include "chb_log.h"
#include "chb_mqtt.h"
#include "chb_net.h"
#include "chb_ota.h"
#include "chb_platform.h"
#include "chb_settings.h"
#include "chb_settings_doc.h"
#include "chb_tls.h"
#include "chb_usage.h"
#include "chb_web.h"
#include "sdkconfig.h"

#if CHB_HAVE_MATTER
#include "chb_matter.h"
#endif

static const char *TAG = "boot";

// Allocations that fail are counted where they happen and reported from
// a timer: logging inside the allocator could itself need memory.
#define MEM_CAPS (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
static volatile uint32_t s_fail_count, s_fail_size;
static const char *volatile s_fail_where;
static uint32_t s_fail_reported;

static void on_alloc_failed(size_t size, uint32_t caps, const char *fn)
{
    (void)caps;
    s_fail_count++;
    chb_core_alloc_failed();
    s_fail_size = size;
    s_fail_where = fn;
}

static void report_failed_allocs(void *arg)
{
    (void)arg;
    uint32_t n = s_fail_count;
    if (n != s_fail_reported) {
        ESP_LOGW(TAG, "Out of memory: %u allocations failed, the last of %u bytes in %s; %u bytes free, largest block %u",
                 (unsigned)(n - s_fail_reported), (unsigned)s_fail_size, s_fail_where ? s_fail_where : "?",
                 (unsigned)heap_caps_get_free_size(MEM_CAPS), (unsigned)heap_caps_get_largest_free_block(MEM_CAPS));
        s_fail_reported = n;
    }
}

static void on_net(void *ctx)
{
    (void)ctx;
    static bool was; // the listener also hears of other changes
    bool up = chb_net_connected();
    if (up && !was) {
        chb_core_network_up();
    }
    was = up;
}

static bool setup_done(void)
{
    cJSON *setup = chb_settings_load_obj("setup");
    bool done = setup && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(setup, "done"));
    cJSON_Delete(setup);
    return done;
}

// HomeKit accessory IDs start at 2; 1 is the bridge itself.
static void seed_platform_doc(void)
{
    cJSON *plat = chb_settings_load_obj("plat");
    if (plat && !cJSON_GetObjectItemCaseSensitive(plat, "next_aid")) {
        cJSON_AddNumberToObject(plat, "next_aid", 2);
        chb_settings_save("plat", plat);
    }
    cJSON_Delete(plat);
}

// Presets from the build options (config/user_config.h) seed a bridge
// that has no settings of its own yet. Saved settings always win, so a
// preset never undoes what someone changed on the bridge.
static void seed_presets(void)
{
    char ssid[33] = "";
    if (CHB_CFG_WIFI_SSID[0] && (!chb_settings_get_str("net", "ssid", ssid, sizeof(ssid)) || !ssid[0])) {
        cJSON *net = chb_settings_load_obj("net");
        if (net) {
            chb_json_set_str(net, "ssid", CHB_CFG_WIFI_SSID);
            chb_json_set_str(net, "pass", CHB_CFG_WIFI_PASSWORD);
            if (chb_settings_save("net", net) == ESP_OK) {
                ESP_LOGI(TAG, "Wi-Fi network preset from the build options");
            }
        }
        cJSON_Delete(net);
    }
    if (CHB_CFG_MQTT_HOST[0] && !chb_settings_exists("mqtt")) {
        cJSON *mq = cJSON_CreateObject();
        if (mq) {
            cJSON_AddBoolToObject(mq, "enabled", true);
            cJSON_AddStringToObject(mq, "host", CHB_CFG_MQTT_HOST);
            cJSON_AddBoolToObject(mq, "tls", CHB_CFG_MQTT_TLS != 0);
            cJSON_AddNumberToObject(mq, "port", CHB_CFG_MQTT_PORT ? CHB_CFG_MQTT_PORT : (CHB_CFG_MQTT_TLS ? 8883 : 1883));
            cJSON_AddStringToObject(mq, "user", CHB_CFG_MQTT_USER);
            cJSON_AddStringToObject(mq, "pass", CHB_CFG_MQTT_PASSWORD);
            if (CHB_CFG_MQTT_PREFIX[0]) {
                cJSON_AddStringToObject(mq, "prefix", CHB_CFG_MQTT_PREFIX);
            }
            if (chb_settings_save("mqtt", mq) == ESP_OK) {
                ESP_LOGI(TAG, "MQTT preset from the build options");
            }
        }
        cJSON_Delete(mq);
    }
}

// The button hold cleared the admin password: the sessions it guarded
// end, and a static address that can't be reached gives way to DHCP.
static void on_button_reset(void)
{
    chb_web_end_sessions();
    chb_net_reset_ipv4();
}

// cJSON builds settings, device lists and API answers from many small
// blocks, which malloc puts in internal RAM. With PSRAM they go there
// first, leaving internal RAM to TLS, task stacks and the network; free()
// returns a block from either.
static void *json_alloc(size_t size)
{
    return heap_caps_malloc_prefer(size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

void app_main(void)
{
    heap_caps_register_failed_alloc_callback(on_alloc_failed);
    if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0) {
        cJSON_Hooks hooks = {.malloc_fn = json_alloc, .free_fn = free};
        cJSON_InitHooks(&hooks);
    }
    chb_log_init();
    // Without readable settings the bridge still starts, as a new one, so
    // the web UI and serial flashing stay reachable.
    if (chb_settings_init() != ESP_OK) {
        ESP_LOGE(TAG, "Starting without stored settings");
    }
    ESP_LOGI(TAG, "ChiriBridge32 %s on %s, start %u, restart reason %s", chb_ota_version(), chb_ota_chip_name(),
             (unsigned)chb_sys_boot_count(), chb_sys_restart_reason());
    const chb_crash_t *crash = chb_sys_crash();
    if (crash) {
        char trace[CHB_CRASH_TRACE * 11 + 1];
        chb_sys_crash_trace(trace, sizeof(trace));
        ESP_LOGE(TAG, "Crashed after %u s in task %s (core %u) at 0x%08x: %s", (unsigned)crash->uptime_s, crash->task,
                 crash->core, (unsigned)crash->pc, crash->why);
        if (trace[0]) {
            ESP_LOGE(TAG, "Backtrace: %s", trace);
        }
    }
    uint32_t brownouts = chb_sys_brownouts(NULL);
    if (brownouts) {
        ESP_LOGW(TAG, "%u low-voltage restart(s) since the power was connected: check the power supply and cable",
                 (unsigned)brownouts);
    }
    if (CHB_CFG_CHANGED[0]) {
        ESP_LOGI(TAG, "Custom build options: %s", CHB_CFG_CHANGED);
    }
    chb_ota_boot();

    seed_presets();
    chb_tls_init();
    ESP_ERROR_CHECK(chb_net_init()); // also applies the stored time zone
    seed_platform_doc();
    ESP_ERROR_CHECK(chb_core_init());

    chb_platform_register(chb_homekit_platform());
#if CHB_HAVE_MATTER
    chb_platform_register(chb_matter_platform());
#endif

    bool done = setup_done();
    chb_net_add_listener(on_net, NULL);
    ESP_ERROR_CHECK(chb_net_start(done));
    chb_net_improv_start(CONFIG_CHB_FIRMWARE_NAME, chb_ota_version(), chb_ota_chip_name());
    ESP_ERROR_CHECK(chb_web_start());
    ESP_ERROR_CHECK(chb_core_start());
    // During setup an image's only platform waits for `pair`, like a chosen one.
    if (chb_platform_chosen() && (done || chb_platform_stored())) {
        chb_platform_start();
    }
    chb_mqtt_start();
    chb_button_start(on_button_reset);
    chb_ota_self_test_start();
    chb_ota_look_start();
    chb_usage_start();
    ESP_LOGI(TAG, "Started; setup %s; %u bytes free, largest block %u", done ? "finished" : "not finished",
             (unsigned)heap_caps_get_free_size(MEM_CAPS), (unsigned)heap_caps_get_largest_free_block(MEM_CAPS));
    const esp_timer_create_args_t t = {.callback = report_failed_allocs, .name = "chb_mem"};
    esp_timer_handle_t timer;
    if (esp_timer_create(&t, &timer) == ESP_OK) {
        esp_timer_start_periodic(timer, 10 * 1000 * 1000);
    }
}
