// SPDX-License-Identifier: GPL-3.0-or-later

#include "chb_platform.h"

#include <string.h>
#include <sys/lock.h>

#include "esp_log.h"
#include "chb_settings.h"

#define MAX_PLATFORMS 2

static const chb_platform_t *s_platforms[MAX_PLATFORMS];
static int s_count;
static const chb_platform_t *s_active;
static char s_chosen[12];
static bool s_loaded;

esp_err_t chb_platform_register(const chb_platform_t *platform)
{
    if (!platform || s_count >= MAX_PLATFORMS) {
        return ESP_ERR_INVALID_ARG;
    }
    s_platforms[s_count++] = platform;
    return ESP_OK;
}

int chb_platform_count(void)
{
    return s_count;
}

const chb_platform_t *chb_platform_get(int index)
{
    return index >= 0 && index < s_count ? s_platforms[index] : NULL;
}

const chb_platform_t *chb_platform_find(const char *id)
{
    for (int i = 0; id && i < s_count; i++) {
        if (strcmp(s_platforms[i]->id, id) == 0) {
            return s_platforms[i];
        }
    }
    return NULL;
}

const char *chb_platform_chosen(void)
{
    if (!s_loaded) {
        s_loaded = true;
        chb_settings_get_str("plat", "platform", s_chosen, sizeof(s_chosen));
    }
    if (s_chosen[0]) {
        return s_chosen;
    }
    return s_count == 1 ? s_platforms[0]->id : NULL;
}

bool chb_platform_stored(void)
{
    chb_platform_chosen();
    return s_chosen[0] != '\0';
}

esp_err_t chb_platform_choose(const char *id)
{
    if (id && strcmp(id, CHB_PLATFORM_OFF) != 0 && !chb_platform_find(id)) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    esp_err_t err = chb_settings_set_str("plat", "platform", id ? id : "");
    if (err == ESP_OK) {
        strlcpy(s_chosen, id ? id : "", sizeof(s_chosen));
        s_loaded = true;
    }
    return err;
}

static esp_err_t start_once(void)
{
    if (s_active) {
        return ESP_OK;
    }
    const char *id = chb_platform_chosen();
    const chb_platform_t *p = chb_platform_find(id);
    if (!p) {
        if (id && strcmp(id, CHB_PLATFORM_OFF) == 0) {
            ESP_LOGI("boot", "HomeKit and Matter are off");
        } else if (id) {
            ESP_LOGW("boot", "Platform %s is not in this image", id);
        }
        return ESP_ERR_NOT_FOUND;
    }
    esp_err_t err = p->start();
    if (err == ESP_OK) {
        s_active = p;
    }
    return err;
}

// The bridge's start and the pairing page may both ask, and starting takes
// seconds: the second waits for the first.
esp_err_t chb_platform_start(void)
{
    static _lock_t lock;
    _lock_acquire(&lock);
    const esp_err_t err = start_once();
    _lock_release(&lock);
    return err;
}

const chb_platform_t *chb_platform_active(void)
{
    return s_active;
}

void chb_platform_matter_vac(char *id, size_t len)
{
    id[0] = '\0';
    chb_settings_get_str("plat", "matter_vac", id, len);
}

esp_err_t chb_platform_set_matter_vac(const char *id)
{
    return chb_settings_set_str("plat", "matter_vac", id);
}
