# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/chb_usage.c" "src/chb_usage_report.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_common
    PRIV_REQUIRES chb_base chb_core chb_net chb_settings chb_ota chb_mqtt esp_http_client mbedtls esp_timer esp_hw_support heap
                  log freertos)
