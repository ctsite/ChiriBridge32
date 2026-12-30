#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Copy a TLS source of mbedTLS, and ESP-IDF's certificate bundle, into the
build with two changes. The SDK stays as it is: the build compiles this copy in
its place.

1. With CONFIG_MBEDTLS_DYNAMIC_BUFFER, ESP-IDF sizes the receive buffer for
   one record. A handshake message may come in several: the buffer now grows
   to its full size when the next one doesn't fit, and reads know its size.
   ssl_msg.c then includes esp_mbedtls_dynamic_impl.h, so the mbedtls target
   needs ESP-IDF's components/mbedtls/port/dynamic in its include path.
2. With CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_CROSS_SIGNED_VERIFY, ESP-IDF 6.0
   hands mbedTLS a root made of copies that mbedTLS never frees: about 200
   bytes of internal RAM gone with every checked connection. The root now
   points at the bundle and at the certificate being checked, which both
   outlive it. ESP-IDF 6.1.1 does the same, so this change goes with it.

Each edit names the text it changes, which must occur exactly once. When an
SDK update moves that text, the script stops the build and says which edit
needs a look.

    patch_mbedtls.py --src <mbedtls>/library --out DIR
    patch_mbedtls.py --src <mbedtls>/library --check
"""

import argparse
import re
import sys
from pathlib import Path

# The edits were reviewed against this version only.
VERSION = "4.1.0"

MSG_C = "ssl_msg.c"
BUNDLE_C = "esp_crt_bundle.c" # ESP-IDF's, beside mbedTLS; copied to port/


MSG_INCLUDE = '#include "ssl_misc.h"\n'

MSG_INCLUDE_PORT = MSG_INCLUDE + """#if defined(CONFIG_MBEDTLS_DYNAMIC_BUFFER)
#include "esp_mbedtls_dynamic_impl.h"
#endif
"""

FETCH_COMMENT = """/*
 * Fill the input message buffer by appending data to it.
"""

RX_HELPERS = """#if defined(CONFIG_MBEDTLS_DYNAMIC_BUFFER)
/* ESP-IDF's dynamic buffer allocates in_buf for one record, with its state
 * and size in front. The functions below keep reading inside that size. */
static struct esp_mbedtls_ssl_buf *chb_rx_block(const mbedtls_ssl_context *ssl)
{
    return (struct esp_mbedtls_ssl_buf *) (void *) (ssl->in_buf - SSL_BUF_HEAD_OFFSET_SIZE);
}

/* How much of in_buf may be used: what it has, and no more than mbedTLS would
 * use without the dynamic buffer. */
static size_t chb_rx_size(const mbedtls_ssl_context *ssl)
{
    size_t const len = chb_rx_block(ssl)->len;

    return len < MBEDTLS_SSL_IN_BUFFER_LEN ? len : MBEDTLS_SSL_IN_BUFFER_LEN;
}

/* Where in_hdr is in in_buf, or SIZE_MAX if it is elsewhere: the port first
 * reads a record's header into a variable of its own. Compared as numbers,
 * since the two can be unrelated. */
static size_t chb_rx_offset(const mbedtls_ssl_context *ssl)
{
    uintptr_t const start = (uintptr_t) ssl->in_buf;
    uintptr_t const hdr = (uintptr_t) ssl->in_hdr;

    if (ssl->in_buf == NULL || hdr < start || hdr - start > chb_rx_block(ssl)->len) {
        return SIZE_MAX;
    }
    return hdr - start;
}

/* How many bytes fit at in_hdr. */
static size_t chb_rx_room(const mbedtls_ssl_context *ssl)
{
    size_t const offset = chb_rx_offset(ssl);

    if (offset == SIZE_MAX) {
        return ssl->in_hdr == NULL ? 0 : mbedtls_ssl_in_hdr_len(ssl);
    }
    return offset < chb_rx_size(ssl) ? chb_rx_size(ssl) - offset : 0;
}

/* Before nb_want bytes are read at in_hdr: give in_buf its full size if they
 * don't fit now and will then. Otherwise mbedtls_ssl_fetch_input() decides, as
 * without the dynamic buffer. Everything that points into in_buf moves with
 * it. */
MBEDTLS_CHECK_RETURN_CRITICAL
static int chb_rx_make_room(mbedtls_ssl_context *ssl, size_t nb_want)
{
    size_t const full = MBEDTLS_SSL_IN_BUFFER_LEN;
    size_t const offset = chb_rx_offset(ssl);
    unsigned char *const from = ssl->in_buf;
    struct esp_mbedtls_ssl_buf *grown;

    if (offset == SIZE_MAX || nb_want <= chb_rx_room(ssl) ||
        chb_rx_size(ssl) == full || nb_want > full - offset) {
        return 0;
    }

    grown = mbedtls_calloc(1, SSL_BUF_HEAD_OFFSET_SIZE + full);
    if (grown == NULL) {
        MBEDTLS_SSL_DEBUG_MSG(1, ("no memory for a full-size receive buffer"));
        return MBEDTLS_ERR_SSL_ALLOC_FAILED;
    }
    MBEDTLS_SSL_DEBUG_MSG(2, ("receive buffer: %u bytes, now %" MBEDTLS_PRINTF_SIZET,
                              chb_rx_block(ssl)->len, full));
    /* It is about to hold a record, so it is not the port's idle one, which
     * the port replaces without looking inside. */
    grown->state = ESP_MBEDTLS_SSL_BUF_CACHED;
    grown->len = full;
    memcpy(grown->buf, from, chb_rx_block(ssl)->len);

    ssl->in_ctr = grown->buf + (ssl->in_ctr - from);
    ssl->in_hdr = grown->buf + offset;
#if defined(MBEDTLS_SSL_DTLS_CONNECTION_ID)
    ssl->in_cid = grown->buf + (ssl->in_cid - from);
#endif
    ssl->in_len = grown->buf + (ssl->in_len - from);
    ssl->in_iv = grown->buf + (ssl->in_iv - from);
    ssl->in_msg = grown->buf + (ssl->in_msg - from);
    if (ssl->in_offt != NULL) {
        ssl->in_offt = grown->buf + (ssl->in_offt - from);
    }
    ssl->in_buf = grown->buf;
    esp_mbedtls_free_buf(from);
    return 0;
}
#endif /* CONFIG_MBEDTLS_DYNAMIC_BUFFER */

"""

FETCH_CHECK = """    if (nb_want > in_buf_len - (size_t) (ssl->in_hdr - ssl->in_buf)) {
        MBEDTLS_SSL_DEBUG_MSG(1, ("requesting more data than fits"));
"""

FETCH_CHECK_ROOM = """#if defined(CONFIG_MBEDTLS_DYNAMIC_BUFFER)
    size_t const in_room = chb_rx_room(ssl);
    (void) in_buf_len;
#else
    size_t const in_room = in_buf_len - (size_t) (ssl->in_hdr - ssl->in_buf);
#endif
    if (nb_want > in_room) {
        MBEDTLS_SSL_DEBUG_MSG(1, ("requesting more data than fits"));
"""

FRAGMENT_LEN = """#else
        size_t const in_buf_len = MBEDTLS_SSL_IN_BUFFER_LEN;
#endif
"""

FRAGMENT_LEN_REAL = """#elif defined(CONFIG_MBEDTLS_DYNAMIC_BUFFER)
        size_t const in_buf_len = chb_rx_size(ssl);
""" + FRAGMENT_LEN

READ_HEADER = """    /* Ensure that we have enough space available for the default form
     * of TLS / DTLS record headers (5 Bytes for TLS, 13 Bytes for DTLS,
     * with no space for CIDs counted in). */
"""

READ_HEADER_ROOM = """#if defined(CONFIG_MBEDTLS_DYNAMIC_BUFFER)
    /* The fragments read so far may have filled the buffer. */
    ret = chb_rx_make_room(ssl, mbedtls_ssl_in_hdr_len(ssl));
    if (ret != 0) {
        return ret;
    }
#endif

""" + READ_HEADER

READ_CONTENT = """        /*
         * Fetch record contents from underlying transport.
         */
"""

READ_CONTENT_ROOM = """#if defined(CONFIG_MBEDTLS_DYNAMIC_BUFFER)
        ret = chb_rx_make_room(ssl, rec.buf_len);
        if (ret != 0) {
            return ret;
        }
        /* The one part of rec that points into the buffer. */
        rec.buf = ssl->in_hdr;
#endif
""" + READ_CONTENT

COPY_OID = """    dst->oid.p = calloc(1, src->oid.len);
    if (dst->oid.p == NULL) {
        ESP_LOGE(TAG, "Failed to allocate memory for OID");
        return -1;
    }
    memcpy(dst->oid.p, src->oid.p, src->oid.len);
"""

POINT_OID = """    /* Not a copy: mbedtls_x509_crt_free() frees the list, not what it points
     * at. src is part of the certificate being checked, which outlives dst. */
    dst->oid.p = src->oid.p;
"""

COPY_VAL = """    dst->val.p = calloc(1, src->val.len);
    if (dst->val.p == NULL) {
        ESP_LOGE(TAG, "Failed to allocate memory for value");
        free(dst->oid.p);
        return -1;
    }
    memcpy(dst->val.p, src->val.p, src->val.len);
"""

POINT_VAL = """    dst->val.p = src->val.p;
"""

COPY_SUBJECT = """    new_cert->subject_raw.p = calloc(1, cert_name_len);
    if (new_cert->subject_raw.p == NULL) {
        ESP_LOGE(TAG, "Failed to allocate memory for subject");
        mbedtls_x509_crt_free(new_cert);
        free(new_cert);
        return MBEDTLS_ERR_X509_ALLOC_FAILED;
    }
    memcpy(new_cert->subject_raw.p, cert_name, cert_name_len);
"""

POINT_SUBJECT = """    /* Not a copy, which nothing would free: the bundle stays where it is. */
    new_cert->subject_raw.p = (unsigned char *) cert_name;
"""

# (file, what it does, anchor, replacement)
EDITS = [
    (MSG_C, "the dynamic buffer's header", MSG_INCLUDE, MSG_INCLUDE_PORT),
    (MSG_C, "the receive buffer's real size", FETCH_COMMENT, RX_HELPERS + FETCH_COMMENT),
    (MSG_C, "the bound of a read", FETCH_CHECK, FETCH_CHECK_ROOM),
    (MSG_C, "the bound of a fragment's move", FRAGMENT_LEN, FRAGMENT_LEN_REAL),
    (MSG_C, "room for a record's header", READ_HEADER, READ_HEADER_ROOM),
    (MSG_C, "room for a record's content", READ_CONTENT, READ_CONTENT_ROOM),
    (BUNDLE_C, "a root's name parts, not copied", COPY_OID, POINT_OID),
    (BUNDLE_C, "a root's name values, not copied", COPY_VAL, POINT_VAL),
    (BUNDLE_C, "a root's name, not copied", COPY_SUBJECT, POINT_SUBJECT),
]


def fail(message):
    sys.exit(f"patch_mbedtls.py: {message}")


def source(src, name):
    return src.parents[1] / "esp_crt_bundle" / name if name == BUNDLE_C else src / name


def patched(src):
    """The edited files' new text by name, or stop with the reason."""
    header = src.parent / "include" / "mbedtls" / "build_info.h"
    if not header.is_file():
        fail(f"{src} is not mbedTLS's library directory")
    found = re.search(r'#define\s+MBEDTLS_VERSION_STRING\s+"([^"]+)"', header.read_text(encoding="utf-8"))
    version = found.group(1) if found else "unknown"
    if version != VERSION:
        fail(f"mbedTLS is {version}, the edits were made for {VERSION}: review them, then change VERSION")
    texts = {}
    for name, what, old, new in EDITS:
        if name not in texts:
            path = source(src, name)
            if not path.is_file():
                fail(f"{path} is missing")
            texts[name] = path.read_text(encoding="utf-8")
        count = texts[name].count(old)
        if count != 1:
            fail(f"{name}: the place for \"{what}\" occurs {count} times, not once; the SDK changed there")
        texts[name] = texts[name].replace(old, new)
    return texts


def write_if_changed(path, data):
    """Leave an unchanged file alone, so it isn't compiled again."""
    if not path.is_file() or path.read_bytes() != data:
        path.write_bytes(data)


def main():
    ap = argparse.ArgumentParser(description="Copy mbedTLS's library and ESP-IDF's certificate bundle, changed.")
    ap.add_argument("--src", type=Path, required=True, help="mbedTLS's library directory")
    what = ap.add_mutually_exclusive_group(required=True)
    what.add_argument("--out", type=Path, help="write the copy here")
    what.add_argument("--check", action="store_true", help="only check that every edit has its place")
    args = ap.parse_args()

    texts = patched(args.src)
    if args.check:
        print(f"mbedTLS {VERSION}: all {len(EDITS)} edits have their place")
        return
    if args.out.resolve() == args.src.resolve():
        fail("the copy must not go over the SDK's own files")
    args.out.mkdir(parents=True, exist_ok=True)
    names = {p.name for p in args.src.iterdir() if p.suffix in (".c", ".h")}
    for old in args.out.iterdir():
        if old.suffix in (".c", ".h") and old.name not in names:
            old.unlink()
    for name in sorted(names):
        data = texts[name].encode("utf-8") if name in texts else (args.src / name).read_bytes()
        write_if_changed(args.out / name, data)
    port = args.out / "port"
    port.mkdir(exist_ok=True)
    write_if_changed(port / BUNDLE_C, texts[BUNDLE_C].encode("utf-8"))


if __name__ == "__main__":
    main()
