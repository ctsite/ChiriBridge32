// SPDX-License-Identifier: GPL-3.0-or-later

#include "chb_tls.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

// The Roborock and MQTT sessions keep one each; two are left for requests.
#define SLOTS 4

static SemaphoreHandle_t s_slots;
static StaticSemaphore_t s_mem;

void chb_tls_init(void)
{
    s_slots = xSemaphoreCreateCountingStatic(SLOTS, SLOTS, &s_mem);
}

bool chb_tls_acquire(uint32_t timeout_ms)
{
    return xSemaphoreTake(s_slots, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

void chb_tls_release(void)
{
    xSemaphoreGive(s_slots);
}
