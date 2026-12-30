# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/chb_homekit.c" "src/hk_robot.c"
    INCLUDE_DIRS "include"
    REQUIRES chb_core
    PRIV_REQUIRES esp_hap_core esp_hap_apple_profiles esp_hap_platform esp_http_server chb_base chb_net chb_ota
                  chb_settings esp_timer esp_hw_support heap log freertos)

# The HAP library's allocator goes to chb_homekit.c, which prefers PSRAM
# (see there).
target_link_libraries(${COMPONENT_LIB} INTERFACE
    "-Wl,--wrap=hap_platform_memory_malloc"
    "-Wl,--wrap=hap_platform_memory_calloc")
