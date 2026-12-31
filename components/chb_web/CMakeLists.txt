# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/chb_web.c" "src/chb_web_api.c" "src/chb_web_auth.c" "src/chb_web_json.c" "src/chb_web_vacs.c" "src/chb_web_ws.c"
         "src/chb_web_qr.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES chb_base chb_core chb_settings chb_log chb_net chb_mqtt chb_ota chb_usage esp_app_format esp_http_server esp_timer esp_system
                  esp_hw_support heap mbedtls lwip log freertos spi_flash espressif__qrcode)

# The one-file web UI, built from web/src/ and the language data in i18n/
# by tools/build_web.py at build time, with the languages the build
# options pick (CHB_UI_LANGUAGES in config/user_config.h; empty: all).
idf_build_get_property(python PYTHON)
set(page_dir "${CMAKE_CURRENT_BINARY_DIR}/page")
set(page "${page_dir}/index.html.gz")
file(GLOB_RECURSE page_sources CONFIGURE_DEPENDS
    "${PROJECT_DIR}/web/src/*" "${PROJECT_DIR}/i18n/ui/*")
add_custom_command(
    OUTPUT "${page}"
    COMMAND ${python} "${PROJECT_DIR}/tools/build_web.py" --out "${page_dir}"
            --langs "${CHB_CFG_UI_LANGUAGES}" --default-lang "${CHB_CFG_UI_DEFAULT_LANGUAGE}"
    DEPENDS ${page_sources} "${PROJECT_DIR}/i18n/languages.json" "${PROJECT_DIR}/tools/build_web.py"
            "${PROJECT_DIR}/tools/i18n.py" "${PROJECT_DIR}/tools/shrink_page.mjs" "${PROJECT_DIR}/site/assets/icon.svg"
    COMMENT "Building the web UI"
    VERBATIM)
add_custom_target(chb_web_page DEPENDS "${page}")
add_dependencies(${COMPONENT_LIB} chb_web_page)
target_add_binary_data(${COMPONENT_LIB} "${page}" BINARY DEPENDS chb_web_page)
