# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/chb_crypto.c" "src/chb_crypto_util.c" "src/chb_identity.c" "src/chb_slug.c" "src/chb_tls.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES freertos mbedtls)
