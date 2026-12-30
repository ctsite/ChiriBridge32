# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/chb_ota.c" "src/chb_ota_rules.c" "src/chb_ota_slot.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_common
    PRIV_REQUIRES chb_base chb_core chb_net chb_settings app_update esp_https_ota esp_http_client bootloader_support
                  esp_app_format esp_partition esp_rom mbedtls esp_timer log freertos)

# The project's public key in every build, whoever signs it (chb_ota_slot.c):
# its hash, as the signature carries the key.
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_secure_boot_init_checks")
configure_file("${PROJECT_DIR}/config/certs/signing_key_rsa3072_digest.bin"
               "${CMAKE_CURRENT_BINARY_DIR}/chb_project_key.bin" COPYONLY)
target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_BINARY_DIR}/chb_project_key.bin" BINARY)

# Versions of the SDKs, for Bridge information.
file(STRINGS "${PROJECT_DIR}/tools/sdk_versions.sh" sdk_lines REGEX "^CHB_(MATTER_BRANCH|HOMEKIT_COMMIT)=")
foreach(line ${sdk_lines})
    if(line MATCHES "^CHB_MATTER_BRANCH=\"?([^\"]*)\"?")
        set(matter_ref "${CMAKE_MATCH_1}")
    elseif(line MATCHES "^CHB_HOMEKIT_COMMIT=\"?([0-9a-f]+)\"?")
        string(SUBSTRING "${CMAKE_MATCH_1}" 0 7 homekit_ref)
    endif()
endforeach()
if(NOT "$ENV{CHB_WITH_MATTER}" STREQUAL "0")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CHB_MATTER_REF="${matter_ref}")
endif()
target_compile_definitions(${COMPONENT_LIB} PRIVATE CHB_HOMEKIT_REF="${homekit_ref}")
