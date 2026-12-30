# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/chb_button.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES chb_settings esp_driver_gpio esp_timer log)
