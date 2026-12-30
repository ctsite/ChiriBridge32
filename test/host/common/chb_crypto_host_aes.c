// SPDX-License-Identifier: GPL-3.0-or-later
//
// AES for the host tests, on what ESP-IDF's mbedTLS builds in
// (TF-PSA-Crypto's own implementation, behind its private header); the
// firmware reaches the same code, or the chip's AES, through PSA Crypto.
// GCM is written out here on top of the block cipher: slow, and only a
// reference for the tests.

#define MBEDTLS_DECLARE_PRIVATE_IDENTIFIERS
#include "mbedtls/private/aes.h"

#include <string.h>

#include "chb_crypto.h"

bool chb_aes_cbc(bool encrypt, const uint8_t *key, size_t key_len, const uint8_t iv[16], const uint8_t *in,
                size_t len, uint8_t *out)
{
    if (len % 16 || (key_len != 16 && key_len != 24 && key_len != 32)) {
        return false;
    }
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    uint8_t chain[16];
    memcpy(chain, iv, 16);
    int rc = encrypt ? mbedtls_aes_setkey_enc(&aes, key, (unsigned)key_len * 8)
                     : mbedtls_aes_setkey_dec(&aes, key, (unsigned)key_len * 8);
    if (!rc) {
        rc = mbedtls_aes_crypt_cbc(&aes, encrypt ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT, len, chain, in, out);
    }
    mbedtls_aes_free(&aes);
    return rc == 0;
}

bool chb_aes_ecb(bool encrypt, const uint8_t *key, size_t key_len, const uint8_t *in, size_t len, uint8_t *out)
{
    if (len % 16) {
        return false;
    }
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    int rc = encrypt ? mbedtls_aes_setkey_enc(&aes, key, (unsigned)key_len * 8)
                     : mbedtls_aes_setkey_dec(&aes, key, (unsigned)key_len * 8);
    for (size_t i = 0; !rc && i < len; i += 16) {
        rc = mbedtls_aes_crypt_ecb(&aes, encrypt ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT, in + i, out + i);
    }
    mbedtls_aes_free(&aes);
    return rc == 0;
}

static void ghash(const uint8_t h[16], const uint8_t *p, size_t len, uint8_t y[16])
{
    for (size_t at = 0; at < len; at += 16) {
        for (size_t i = 0; i < 16 && at + i < len; i++) {
            y[i] ^= p[at + i];
        }
        uint8_t z[16] = {0}, v[16];
        memcpy(v, h, 16);
        for (int bit = 0; bit < 128; bit++) {
            if (y[bit / 8] >> (7 - bit % 8) & 1) {
                for (int i = 0; i < 16; i++) {
                    z[i] ^= v[i];
                }
            }
            int low = v[15] & 1;
            for (int i = 15; i > 0; i--) {
                v[i] = (uint8_t)(v[i] >> 1 | v[i - 1] << 7);
            }
            v[0] = (uint8_t)(v[0] >> 1 ^ (low ? 0xE1 : 0));
        }
        memcpy(y, z, 16);
    }
}

bool chb_aes_gcm(bool encrypt, const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aad_len,
                 const uint8_t *in, size_t len, uint8_t *out)
{
    if (!encrypt) {
        if (len < 16) {
            return false;
        }
        len -= 16;
    }
    uint8_t h[16] = {0}, ctr[16] = {0}, pad[16], tag[16] = {0}, first[16], sizes[16] = {0};
    chb_aes_ecb(true, key, 32, h, 16, h);
    memcpy(ctr, nonce, 12);
    ctr[15] = 1;
    chb_aes_ecb(true, key, 32, ctr, 16, first);
    ghash(h, aad, aad_len, tag);
    if (!encrypt) {
        ghash(h, in, len, tag);
    }
    for (size_t i = 0; i < len; i++) {
        if (i % 16 == 0) {
            for (int j = 15; j >= 12 && !++ctr[j]; j--) {
            }
            chb_aes_ecb(true, key, 32, ctr, 16, pad);
        }
        out[i] = in[i] ^ pad[i % 16];
    }
    if (encrypt) {
        ghash(h, out, len, tag);
    }
    for (int i = 0; i < 4; i++) {
        sizes[7 - i] = (uint8_t)(aad_len * 8 >> 8 * i);
        sizes[15 - i] = (uint8_t)(len * 8 >> 8 * i);
    }
    ghash(h, sizes, 16, tag);
    for (int i = 0; i < 16; i++) {
        tag[i] ^= first[i];
    }
    if (encrypt) {
        memcpy(out + len, tag, 16);
        return true;
    }
    return memcmp(in + len, tag, 16) == 0;
}
