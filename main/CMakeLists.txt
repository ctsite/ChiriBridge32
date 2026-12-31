# SPDX-License-Identifier: GPL-3.0-or-later
set(reqs chb_base chb_core chb_settings chb_log chb_net chb_web chb_ota chb_mqtt chb_button chb_usage chb_homekit log esp_timer)
if("$ENV{CHB_WITH_MATTER}" STREQUAL "1")
    list(APPEND reqs chb_matter)
endif()
idf_component_register(SRCS "chiribridge32.c" PRIV_REQUIRES ${reqs})
