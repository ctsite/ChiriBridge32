// SPDX-License-Identifier: GPL-3.0-or-later
//
// The JSON shapes of docs/http-api.md, and the plain-text blocks behind
// "Copy Information" and "Copy Debug Info".

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "chb_mqtt.h"
#include "chb_net.h"
#include "chb_ota.h"
#include "chb_platform.h"
#include "chb_settings.h"
#include "chb_usage.h"
#include "chb_web_priv.h"

static void add_str_or_null(cJSON *o, const char *name, const char *v)
{
    if (v && v[0]) {
        cJSON_AddStringToObject(o, name, v);
    } else {
        cJSON_AddNullToObject(o, name);
    }
}

int json_controllers(void)
{
    const chb_platform_t *p = chb_platform_active();
    return p && p->controllers ? p->controllers() : 0;
}

static const char *rssi_level_or_null(int rssi)
{
    return rssi ? chb_net_rssi_level(rssi) : NULL;
}

cJSON *json_bridge_status(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "version", chb_ota_version());
    cJSON_AddNumberToObject(o, "uptime_s", (double)(esp_timer_get_time() / 1000000));
    int rssi = chb_net_rssi();
    if (rssi) {
        cJSON_AddNumberToObject(o, "rssi", rssi);
    } else {
        cJSON_AddNullToObject(o, "rssi");
    }
    add_str_or_null(o, "rssi_level", rssi_level_or_null(rssi));
    cJSON_AddNumberToObject(o, "heap_free", heap_caps_get_free_size(HEAP_INTERNAL));
    cJSON_AddNumberToObject(o, "heap_min", heap_caps_get_minimum_free_size(HEAP_INTERNAL));
    cJSON_AddNumberToObject(o, "heap_total", heap_caps_get_total_size(HEAP_INTERNAL));
    add_str_or_null(o, "platform", chb_platform_chosen());
    cJSON_AddNumberToObject(o, "controllers", json_controllers());
    cJSON_AddStringToObject(o, "mqtt", chb_mqtt_state_name(chb_mqtt_state()));
    cJSON_AddBoolToObject(o, "hotspot", chb_net_hotspot_on());
    return o;
}

cJSON *json_info(const web_ctx_t *ctx)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", "ChiriBridge32");
    cJSON_AddStringToObject(o, "bridge_id", chb_net_bridge_id());
    char host[48];
    chb_net_hostname(host, sizeof(host));
    cJSON_AddStringToObject(o, "hostname", host);
    char ip[16], ssid[33];
    if (chb_net_sta_ip(ip, sizeof(ip))) {
        cJSON_AddStringToObject(o, "ip", ip);
        cJSON_AddStringToObject(o, "wifi_ssid", chb_net_current_ssid(ssid, sizeof(ssid)) ? ssid : chb_net_join_ssid());
    } else {
        cJSON_AddNullToObject(o, "ip");
        cJSON_AddNullToObject(o, "wifi_ssid");
    }
    add_str_or_null(o, "hotspot", chb_net_hotspot_on() ? chb_net_hotspot_ssid() : NULL);
    cJSON_AddStringToObject(o, "via", ctx->hotspot ? "hotspot" : "home");
    cJSON_AddStringToObject(o, "version", chb_ota_version());
    cJSON_AddStringToObject(o, "chip", chb_ota_chip_name());
    cJSON_AddStringToObject(o, "mode", ctx->setup ? "setup" : "normal");
    char screen[16] = "";
    chb_settings_get_str("setup", "screen", screen, sizeof(screen));
    add_str_or_null(o, "setup_screen", ctx->setup ? screen : NULL);
    char lang[CHB_LANG_MAX + 1] = "";
    chb_settings_get_str("ui", "lang", lang, sizeof(lang));
    add_str_or_null(o, "lang", lang);
    add_str_or_null(o, "platform", chb_platform_chosen());
    char vac[CHB_ID_LEN];
    chb_platform_matter_vac(vac, sizeof(vac));
    add_str_or_null(o, "matter_vac", ctx->session ? vac : NULL);
    cJSON *plats = cJSON_AddArrayToObject(o, "platforms");
    for (int i = 0; i < chb_platform_count(); i++) {
        cJSON_AddItemToArray(plats, cJSON_CreateString(chb_platform_get(i)->id));
    }
    // The robots need PSRAM: maps and the cloud take too much for the chip alone.
    cJSON_AddBoolToObject(o, "psram", heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0);
    cJSON_AddStringToObject(o, "admin", auth_admin_name(auth_admin()));
    cJSON_AddBoolToObject(o, "admin_set", auth_admin_set());
    cJSON_AddBoolToObject(o, "logged_in", ctx->session);
    cJSON_AddItemToObject(o, "account", json_account(ctx->session));
    char(*ids)[CHB_ID_LEN] = malloc(CHB_VACS_MAX * CHB_ID_LEN);
    cJSON_AddNumberToObject(o, "vacs", ids ? chb_core_vacs(ids) : 0);
    free(ids);
    if (ctx->session) {
        char update[32];
        chb_ota_update(update, sizeof(update));
        add_str_or_null(o, "update", update);
    }
    // The question about usage statistics is for the bridge's owner, at home.
    cJSON *usage = ctx->session && !ctx->hotspot ? chb_usage_info_json() : NULL;
    if (usage) {
        cJSON_AddItemToObject(o, "usage", usage);
    }
    return o;
}

cJSON *json_bridge_info(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(o, "firmware", chb_ota_bridge_json());

    cJSON *run = cJSON_AddObjectToObject(o, "running");
    int64_t up = esp_timer_get_time() / 1000000;
    cJSON_AddNumberToObject(run, "uptime_s", (double)up);
    if (chb_net_time_synced()) {
        cJSON_AddNumberToObject(run, "started_at", (double)(time(NULL) - up));
    } else {
        cJSON_AddNullToObject(run, "started_at");
    }
    cJSON_AddStringToObject(run, "restart_reason", chb_sys_restart_reason());
    const chb_crash_t *crash = chb_sys_crash();
    if (crash) {
        char trace[CHB_CRASH_TRACE * 11 + 1];
        chb_sys_crash_trace(trace, sizeof(trace));
        cJSON *c = cJSON_AddObjectToObject(run, "crash");
        cJSON_AddStringToObject(c, "task", crash->task);
        cJSON_AddStringToObject(c, "why", crash->why);
        cJSON_AddNumberToObject(c, "pc", crash->pc);
        cJSON_AddStringToObject(c, "trace", trace);
        cJSON_AddNumberToObject(c, "uptime_s", crash->uptime_s);
    }
    cJSON_AddNumberToObject(run, "boot_count", chb_sys_boot_count());
    int64_t bo_at = 0;
    cJSON_AddNumberToObject(run, "brownouts", chb_sys_brownouts(&bo_at));
    if (bo_at) {
        cJSON_AddNumberToObject(run, "brownout_at", (double)bo_at);
    } else {
        cJSON_AddNullToObject(run, "brownout_at");
    }
    cJSON_AddBoolToObject(run, "clock_synced", chb_net_time_synced());

    cJSON *hw = cJSON_AddObjectToObject(o, "hardware");
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    cJSON_AddStringToObject(hw, "chip", chb_ota_chip_name());
    char rev[8];
    snprintf(rev, sizeof(rev), "%d.%d", chip.revision / 100, chip.revision % 100);
    cJSON_AddStringToObject(hw, "revision", rev);
    cJSON_AddNumberToObject(hw, "cores", chip.cores);
    cJSON_AddNumberToObject(hw, "mhz", CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ);
    uint32_t flash = 0;
    esp_flash_get_size(NULL, &flash);
    cJSON_AddNumberToObject(hw, "flash", flash);
    cJSON_AddNumberToObject(hw, "psram", heap_caps_get_total_size(MALLOC_CAP_SPIRAM));
    uint8_t mac[6];
    chb_net_base_mac(mac);
    char macs[18];
    snprintf(macs, sizeof(macs), "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    cJSON_AddStringToObject(hw, "mac", macs);
    cJSON_AddStringToObject(hw, "bridge_id", chb_net_bridge_id());

    cJSON *mem = cJSON_AddObjectToObject(o, "memory");
    cJSON_AddNumberToObject(mem, "heap_free", heap_caps_get_free_size(HEAP_INTERNAL));
    cJSON_AddNumberToObject(mem, "heap_min", heap_caps_get_minimum_free_size(HEAP_INTERNAL));
    cJSON_AddNumberToObject(mem, "heap_total", heap_caps_get_total_size(HEAP_INTERNAL));
    cJSON_AddNumberToObject(mem, "heap_largest", heap_caps_get_largest_free_block(HEAP_INTERNAL));
    if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM)) {
        cJSON_AddNumberToObject(mem, "psram_free", heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    } else {
        cJSON_AddNullToObject(mem, "psram_free");
    }

    cJSON_AddItemToObject(o, "network", chb_net_info_json());

    cJSON *svc = cJSON_AddObjectToObject(o, "services");
    add_str_or_null(svc, "platform", chb_platform_chosen());
    cJSON_AddNumberToObject(svc, "controllers", json_controllers());
    cJSON_AddItemToObject(svc, "mqtt", chb_mqtt_info_json());
    cJSON_AddItemToObject(svc, "account", json_account(true));
    return o;
}

// ---- Plain-text blocks -------------------------------------------------------------

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} sb_t;

static void sb_add(sb_t *sb, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void sb_add(sb_t *sb, const char *fmt, ...)
{
    va_list ap;
    for (int pass = 0; pass < 2; pass++) {
        size_t room = sb->cap - sb->len;
        va_start(ap, fmt);
        int n = vsnprintf(sb->buf ? sb->buf + sb->len : NULL, sb->buf ? room : 0, fmt, ap);
        va_end(ap);
        if (n < 0) {
            return;
        }
        if (sb->buf && (size_t)n < room) {
            sb->len += (size_t)n;
            return;
        }
        size_t want = sb->len + (size_t)n + 256;
        char *nb = realloc(sb->buf, want);
        if (!nb) {
            return;
        }
        sb->buf = nb;
        sb->cap = want;
    }
}

static const char *num_or_dash(char *tmp, size_t len, const cJSON *o, const char *name, const char *unit)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, name);
    if (cJSON_IsNumber(v)) {
        snprintf(tmp, len, "%g%s", v->valuedouble, unit);
    } else {
        strlcpy(tmp, "-", len);
    }
    return tmp;
}

char *text_bridge_debug(void)
{
    cJSON *b = json_bridge_info();
    sb_t sb = {0};
    const cJSON *fw = cJSON_GetObjectItem(b, "firmware");
    const cJSON *run = cJSON_GetObjectItem(b, "running");
    const cJSON *hw = cJSON_GetObjectItem(b, "hardware");
    const cJSON *mem = cJSON_GetObjectItem(b, "memory");
    const cJSON *net = cJSON_GetObjectItem(b, "network");
    const cJSON *svc = cJSON_GetObjectItem(b, "services");
    char t1[32], t2[16];
    sb_add(&sb, "ChiriBridge32 %s\n", chb_json_str(fw, "version", "?"));
    sb_add(&sb, "Bridge ID: %s\n", chb_net_bridge_id());
    sb_add(&sb, "Slot: %s, built %s\n", chb_json_str(fw, "slot", "?"), chb_json_str(fw, "built", "?"));
    sb_add(&sb, "ESP-IDF %s, Matter %s, HomeKit %s\n", chb_json_str(fw, "idf", "?"), chb_json_str(fw, "matter", "-"),
           chb_json_str(fw, "homekit", "-"));
    sb_add(&sb, "Chip: %s rev %s, %d cores, %d MHz, flash %d bytes, PSRAM %d bytes\n", chb_json_str(hw, "chip", "?"),
           chb_json_str(hw, "revision", "?"), (int)chb_json_num(hw, "cores", 0), (int)chb_json_num(hw, "mhz", 0),
           (int)chb_json_num(hw, "flash", 0), (int)chb_json_num(hw, "psram", 0));
    sb_add(&sb, "Uptime: %d s, restart reason %s, boot %d\n", (int)chb_json_num(run, "uptime_s", 0),
           chb_json_str(run, "restart_reason", "?"), (int)chb_json_num(run, "boot_count", 0));
    sb_add(&sb, "Heap: free %d of %d, min %d, largest %d\n", (int)chb_json_num(mem, "heap_free", 0),
           (int)chb_json_num(mem, "heap_total", 0), (int)chb_json_num(mem, "heap_min", 0), (int)chb_json_num(mem, "heap_largest", 0));
    sb_add(&sb, "Wi-Fi: signal %s, channel %s, hotspot %s\n", num_or_dash(t1, sizeof(t1), net, "rssi", " dBm"),
           num_or_dash(t2, sizeof(t2), net, "channel", ""),
           chb_json_bool(net, "hotspot", false) ? "on" : "off");
    sb_add(&sb, "Platform: %s, controllers %d\n", chb_json_str(svc, "platform", "none"),
           (int)chb_json_num(svc, "controllers", 0));
    const cJSON *mq = cJSON_GetObjectItem(svc, "mqtt");
    sb_add(&sb, "MQTT: %s, TLS %s\n", chb_json_str(mq, "state", "off"), chb_json_bool(mq, "tls", false) ? "on" : "off");
    const cJSON *acc = cJSON_GetObjectItem(svc, "account");
    sb_add(&sb, "Account: %s, region %s, cloud %s\n", chb_json_str(acc, "state", "?"), chb_json_str(acc, "region", "?"),
           chb_json_bool(acc, "cloud", false) ? "connected" : "not connected");
    // Robots by number and model only: IDs and serial numbers stay out.
    char(*ids)[CHB_ID_LEN] = malloc(CHB_VACS_MAX * CHB_ID_LEN);
    chb_vac_t *v = malloc(sizeof(*v));
    const int n = ids && v ? chb_core_vacs(ids) : 0;
    for (int i = 0; i < n; i++) {
        if (chb_core_vac(ids[i], v)) {
            sb_add(&sb, "Robot %d: %s %s, dock %d, %s, state %d, error %d, dock error %d, abilities %08lx, via %s\n",
                   i + 1, v->model, v->firmware, v->st.dock, rr_phase_name(v->st.phase), v->st.state, v->st.error,
                   v->st.dock_error, (unsigned long)v->can.caps, v->local ? "the home network" : "the cloud");
        }
    }
    free(ids);
    free(v);
    cJSON_Delete(b);
    return sb.buf;
}
