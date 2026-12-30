// SPDX-License-Identifier: GPL-3.0-or-later
//
// chb_crypto.h's SHA-256, HMAC-SHA256 and MD5 (FIPS 180-4, RFC 2104, RFC 1321) in plain C,
// for the host tests. The firmware runs them on mbedTLS instead
// (components/chb_base/src/chb_crypto.c).

#include <stdlib.h>
#include <string.h>

#include "chb_crypto.h"

typedef struct {
    uint32_t h[8];
    uint8_t buf[64];
    size_t buf_len;
    uint64_t total;
} sha256_ctx;

static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void block(sha256_ctx *c, const uint8_t *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3], e = c->h[4], f = c->h[5], g = c->h[6], h = c->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & cc) ^ (b & cc));
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = cc;
        cc = b;
        b = a;
        a = t1 + t2;
    }
    c->h[0] += a;
    c->h[1] += b;
    c->h[2] += cc;
    c->h[3] += d;
    c->h[4] += e;
    c->h[5] += f;
    c->h[6] += g;
    c->h[7] += h;
}

static void init(sha256_ctx *c)
{
    static const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(c->h, iv, sizeof(iv));
    c->buf_len = 0;
    c->total = 0;
}

static void update(sha256_ctx *c, const void *data, size_t len)
{
    const uint8_t *p = data;
    c->total += len;
    while (len) {
        size_t n = 64 - c->buf_len;
        if (n > len) {
            n = len;
        }
        memcpy(c->buf + c->buf_len, p, n);
        c->buf_len += n;
        p += n;
        len -= n;
        if (c->buf_len == 64) {
            block(c, c->buf);
            c->buf_len = 0;
        }
    }
}

static void final(sha256_ctx *c, uint8_t out[32])
{
    uint64_t bits = c->total * 8;
    uint8_t pad = 0x80;
    update(c, &pad, 1);
    pad = 0;
    while (c->buf_len != 56) {
        update(c, &pad, 1);
    }
    uint8_t len[8];
    for (int i = 0; i < 8; i++) {
        len[i] = (uint8_t)(bits >> (56 - 8 * i));
    }
    update(c, len, 8);
    for (int i = 0; i < 8; i++) {
        out[4 * i] = (uint8_t)(c->h[i] >> 24);
        out[4 * i + 1] = (uint8_t)(c->h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(c->h[i] >> 8);
        out[4 * i + 3] = (uint8_t)c->h[i];
    }
}

bool chb_sha256(const void *data, size_t len, uint8_t out[CHB_SHA256_LEN])
{
    sha256_ctx c;
    init(&c);
    update(&c, data, len);
    final(&c, out);
    return true;
}

struct chb_hmac {
    uint8_t ipad[64], opad[64];
};

chb_hmac_t *chb_hmac_sha256_new(const uint8_t *key, size_t key_len)
{
    chb_hmac_t *h = malloc(sizeof(*h));
    if (!h) {
        return NULL;
    }
    uint8_t k[64] = {0};
    if (key_len > 64) {
        chb_sha256(key, key_len, k);
    } else {
        memcpy(k, key, key_len);
    }
    for (int i = 0; i < 64; i++) {
        h->ipad[i] = k[i] ^ 0x36;
        h->opad[i] = k[i] ^ 0x5c;
    }
    return h;
}

bool chb_hmac_sha256_run(chb_hmac_t *h, const void *msg, size_t len, uint8_t out[CHB_SHA256_LEN])
{
    if (!h) {
        return false;
    }
    uint8_t inner[32];
    sha256_ctx c;
    init(&c);
    update(&c, h->ipad, 64);
    update(&c, msg, len);
    final(&c, inner);
    init(&c);
    update(&c, h->opad, 64);
    update(&c, inner, 32);
    final(&c, out);
    return true;
}

void chb_hmac_sha256_free(chb_hmac_t *h)
{
    free(h);
}

// MD5 (RFC 1321).
static const uint32_t MD5_K[64] = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a,
    0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be,
    0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340,
    0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8,
    0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c,
    0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa,
    0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92,
    0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
    0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
};

bool chb_md5(const void *data, size_t len, uint8_t out[CHB_MD5_LEN])
{
    static const uint8_t SHIFT[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
    uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    size_t total = (len + 8) / 64 * 64 + 64;
    for (size_t at = 0; at < total; at += 64) {
        uint32_t w[16] = {0};
        for (size_t i = 0; i < 64; i++) {
            size_t pos = at + i;
            uint8_t b = pos < len ? ((const uint8_t *)data)[pos] : pos == len ? 0x80 : 0;
            if (pos >= total - 8) {
                b = (uint8_t)((uint64_t)len * 8 >> 8 * (pos - (total - 8)));
            }
            w[i / 4] |= (uint32_t)b << 8 * (i % 4);
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        for (int i = 0; i < 64; i++) {
            uint32_t f, g;
            switch (i / 16) {
            case 0: f = (b & c) | (~b & d); g = (uint32_t)i; break;
            case 1: f = (d & b) | (~d & c); g = (uint32_t)(5 * i + 1) % 16; break;
            case 2: f = b ^ c ^ d; g = (uint32_t)(3 * i + 5) % 16; break;
            default: f = c ^ (b | ~d); g = (uint32_t)(7 * i) % 16; break;
            }
            f += a + MD5_K[i] + w[g];
            a = d;
            d = c;
            c = b;
            uint8_t r = SHIFT[i / 16][i % 4];
            b += f << r | f >> (32 - r);
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
    }
    for (int i = 0; i < 16; i++) {
        out[i] = (uint8_t)(h[i / 4] >> 8 * (i % 4));
    }
    return true;
}
