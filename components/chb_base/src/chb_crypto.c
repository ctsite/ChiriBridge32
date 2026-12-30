// SPDX-License-Identifier: GPL-3.0-or-later
//
// chb_crypto.h's hashes and AES on ESP-IDF's mbedTLS (firmware only): the
// hashes through its message digest interface, HMAC and AES through PSA
// Crypto, since mbedTLS 4 keeps no public interface of its own for them.

#include "chb_crypto.h"

#include <stdlib.h>
#include <string.h>

#include "mbedtls/md.h"
#include "psa/crypto.h"

struct chb_hmac {
    psa_key_id_t key;
};

#define HMAC_ALG PSA_ALG_HMAC(PSA_ALG_SHA_256)

static bool digest(mbedtls_md_type_t type, const void *data, size_t len, uint8_t *out)
{
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(type);
    return info && mbedtls_md(info, (const unsigned char *)data, len, out) == 0;
}

bool chb_md5(const void *data, size_t len, uint8_t out[CHB_MD5_LEN])
{
    return digest(MBEDTLS_MD_MD5, data, len, out);
}

bool chb_sha256(const void *data, size_t len, uint8_t out[CHB_SHA256_LEN])
{
    return digest(MBEDTLS_MD_SHA256, data, len, out);
}

chb_hmac_t *chb_hmac_sha256_new(const uint8_t *key, size_t key_len)
{
    chb_hmac_t *h = malloc(sizeof(*h));
    if (!h) {
        return NULL;
    }
    // A key longer than the block is hashed first, as HMAC asks; PSA takes
    // an empty key only as a key of zero bytes it refuses, so it gets one
    // zero byte, which HMAC pads to the same block.
    uint8_t zero = 0, hashed[CHB_SHA256_LEN];
    if (key_len > 64) {
        if (!chb_sha256(key, key_len, hashed)) {
            free(h);
            return NULL;
        }
        key = hashed;
        key_len = sizeof(hashed);
    } else if (!key_len) {
        key = &zero;
        key_len = 1;
    }
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_HMAC);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attr, HMAC_ALG);
    h->key = PSA_KEY_ID_NULL;
    if (psa_import_key(&attr, key, key_len, &h->key) != PSA_SUCCESS) {
        free(h);
        h = NULL;
    }
    memset(hashed, 0, sizeof(hashed));
    return h;
}

bool chb_hmac_sha256_run(chb_hmac_t *h, const void *msg, size_t len, uint8_t out[CHB_SHA256_LEN])
{
    size_t n = 0;
    return h && psa_mac_compute(h->key, HMAC_ALG, msg, len, out, CHB_SHA256_LEN, &n) == PSA_SUCCESS &&
           n == CHB_SHA256_LEN;
}

void chb_hmac_sha256_free(chb_hmac_t *h)
{
    if (h) {
        psa_destroy_key(h->key);
        free(h);
    }
}

bool chb_aes_cbc(bool encrypt, const uint8_t *key, size_t key_len, const uint8_t iv[16], const uint8_t *in,
                size_t len, uint8_t *out)
{
    if (len % 16 || (key_len != 16 && key_len != 24 && key_len != 32)) {
        return false;
    }
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&attr, key_len * 8);
    psa_set_key_usage_flags(&attr, encrypt ? PSA_KEY_USAGE_ENCRYPT : PSA_KEY_USAGE_DECRYPT);
    psa_set_key_algorithm(&attr, PSA_ALG_CBC_NO_PADDING);
    psa_key_id_t id = PSA_KEY_ID_NULL;
    if (psa_import_key(&attr, key, key_len, &id) != PSA_SUCCESS) {
        return false;
    }
    psa_cipher_operation_t op = PSA_CIPHER_OPERATION_INIT;
    size_t n = 0, last = 0;
    psa_status_t s = encrypt ? psa_cipher_encrypt_setup(&op, id, PSA_ALG_CBC_NO_PADDING)
                             : psa_cipher_decrypt_setup(&op, id, PSA_ALG_CBC_NO_PADDING);
    if (s == PSA_SUCCESS) {
        s = psa_cipher_set_iv(&op, iv, 16);
    }
    if (s == PSA_SUCCESS) {
        s = psa_cipher_update(&op, in, len, out, len, &n);
    }
    if (s == PSA_SUCCESS) {
        s = psa_cipher_finish(&op, out + n, len - n, &last);
    }
    if (s != PSA_SUCCESS) {
        psa_cipher_abort(&op);
    }
    psa_destroy_key(id);
    return s == PSA_SUCCESS && n + last == len;
}

static psa_key_id_t aes_key(const uint8_t *key, size_t key_len, psa_algorithm_t alg, bool encrypt)
{
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&attr, key_len * 8);
    psa_set_key_usage_flags(&attr, encrypt ? PSA_KEY_USAGE_ENCRYPT : PSA_KEY_USAGE_DECRYPT);
    psa_set_key_algorithm(&attr, alg);
    psa_key_id_t id = PSA_KEY_ID_NULL;
    return psa_import_key(&attr, key, key_len, &id) == PSA_SUCCESS ? id : PSA_KEY_ID_NULL;
}

bool chb_aes_ecb(bool encrypt, const uint8_t *key, size_t key_len, const uint8_t *in, size_t len, uint8_t *out)
{
    if (len % 16 || (key_len != 16 && key_len != 32)) {
        return false;
    }
    psa_key_id_t id = aes_key(key, key_len, PSA_ALG_ECB_NO_PADDING, encrypt);
    if (id == PSA_KEY_ID_NULL) {
        return false;
    }
    psa_cipher_operation_t op = PSA_CIPHER_OPERATION_INIT;
    size_t n = 0, last = 0;
    psa_status_t s = encrypt ? psa_cipher_encrypt_setup(&op, id, PSA_ALG_ECB_NO_PADDING)
                             : psa_cipher_decrypt_setup(&op, id, PSA_ALG_ECB_NO_PADDING);
    if (s == PSA_SUCCESS) {
        s = psa_cipher_update(&op, in, len, out, len, &n);
    }
    if (s == PSA_SUCCESS) {
        s = psa_cipher_finish(&op, out + n, len - n, &last);
    }
    if (s != PSA_SUCCESS) {
        psa_cipher_abort(&op);
    }
    psa_destroy_key(id);
    return s == PSA_SUCCESS && n + last == len;
}

bool chb_aes_gcm(bool encrypt, const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aad_len,
                 const uint8_t *in, size_t len, uint8_t *out)
{
    if (!encrypt && len < 16) {
        return false;
    }
    psa_key_id_t id = aes_key(key, 32, PSA_ALG_GCM, encrypt);
    if (id == PSA_KEY_ID_NULL) {
        return false;
    }
    size_t n = 0, want = encrypt ? len + 16 : len - 16;
    psa_status_t s = encrypt ? psa_aead_encrypt(id, PSA_ALG_GCM, nonce, 12, aad, aad_len, in, len, out, want, &n)
                             : psa_aead_decrypt(id, PSA_ALG_GCM, nonce, 12, aad, aad_len, in, len, out, want, &n);
    psa_destroy_key(id);
    return s == PSA_SUCCESS && n == want;
}
