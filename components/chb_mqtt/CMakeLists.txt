# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/chb_mqtt.c" "src/chb_mqtt_ha.c" "src/chb_mqtt_rules.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_common
    PRIV_REQUIRES chb_base chb_core chb_net chb_rr chb_settings mqtt mbedtls esp_app_format esp_timer log freertos)
