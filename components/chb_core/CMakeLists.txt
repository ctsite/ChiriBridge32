# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/chb_core.c" "src/chb_core_cmd.c" "src/chb_core_account.c" "src/chb_core_sched.c" "src/chb_platform.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_common chb_rr
    PRIV_REQUIRES chb_base chb_settings esp_timer esp_hw_support freertos log)
