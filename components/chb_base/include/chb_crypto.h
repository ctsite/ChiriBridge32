// SPDX-License-Identifier: GPL-3.0-or-later
//
// The few cryptographic functions the integrations and the web UI share.
// The firmware runs the hashes and AES on ESP-IDF's mbedTLS (chb_crypto.c);
// base64 and PBKDF2 are plain C (chb_crypto_util.c), so the host tests run
// them as the firmware does, over a reference SHA-256 of their own.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CHB_MD5_LEN 16
#define CHB_SHA256_LEN 32

bool chb_md5(const void *data, size_t len, uint8_t out[CHB_MD5_LEN]);
bool chb_sha256(const void *data, size_t len, uint8_t out[CHB_SHA256_LEN]);

// HMAC-SHA256 with a key set once, for many messages (PBKDF2).
typedef struct chb_hmac chb_hmac_t;
chb_hmac_t *chb_hmac_sha256_new(const uint8_t *key, size_t key_len);
bool chb_hmac_sha256_run(chb_hmac_t *h, const void *msg, size_t len, uint8_t out[CHB_SHA256_LEN]);
void chb_hmac_sha256_free(chb_hmac_t *h);

// One message.
bool chb_hmac_sha256(const uint8_t *key, size_t key_len, const void *msg, size_t len, uint8_t out[CHB_SHA256_LEN]);

// PBKDF2-HMAC-SHA256 (RFC 8018), the salt at most 64 bytes.
bool chb_pbkdf2_sha256(const void *password, size_t password_len, const uint8_t *salt, size_t salt_len,
                      uint32_t iterations, uint8_t *out, size_t out_len);

// AES-CBC without padding: `len` a multiple of 16, a key of 16, 24 or 32
// bytes. `out` holds `len` bytes and must not overlap `in`.
bool chb_aes_cbc(bool encrypt, const uint8_t *key, size_t key_len, const uint8_t iv[16], const uint8_t *in,
                size_t len, uint8_t *out);

// AES-ECB without padding, for the frames of Roborock's protocol 1.0. `len`
// is a multiple of 16; `out` may be `in`.
bool chb_aes_ecb(bool encrypt, const uint8_t *key, size_t key_len, const uint8_t *in, size_t len, uint8_t *out);

// AES-256-GCM with a 12-byte nonce and a 16-byte tag, for protocol L01.
// Encrypting writes len + 16 bytes; decrypting takes the tag at the end of
// `in` (len counts it), writes len - 16 bytes and fails when it is wrong.
bool chb_aes_gcm(bool encrypt, const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aad_len,
                 const uint8_t *in, size_t len, uint8_t *out);

// Lower-case hexadecimal, NUL-terminated: `out` holds 2 * len + 1.
void chb_hex(char *out, const uint8_t *in, size_t len);

// Base64 (RFC 4648, padded). The text's length for `len` bytes, not
// counting the NUL encode writes after it.
size_t chb_base64_len(size_t len);
bool chb_base64_encode(char *out, size_t cap, const void *in, size_t len);
// Spaces and line breaks are skipped; false for any other character not of
// the alphabet, or when `cap` is too small.
bool chb_base64_decode(uint8_t *out, size_t cap, size_t *out_len, const char *in, size_t len);

#ifdef __cplusplus
}
#endif
