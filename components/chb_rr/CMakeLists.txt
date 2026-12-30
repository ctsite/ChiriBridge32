# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/rr_proto.c" "src/rr_model.c" "src/rr_sched.c" "src/rr_link.c" "src/rr_cloud.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_common
    PRIV_REQUIRES chb_base esp_http_client esp-tls esp_timer esp_hw_support freertos log lwip mbedtls mqtt vfs)
