// SPDX-License-Identifier: GPL-3.0-or-later

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "chb_identity.h"

// The name's ASCII letters and digits, lowercased, every run of other
// characters between them one "_", at most about 24 characters. Returns how
// many letters and digits it kept.
static int name_slug(const char *name, char *out, size_t out_len)
{
    size_t n = 0;
    int alnum = 0;
    bool sep = false;
    for (const char *p = name ? name : ""; *p && n + 1 < out_len && n < 24; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x80 && isalnum(c)) {
            if (sep && n > 0) {
                out[n++] = '_';
                if (n + 1 >= out_len) {
                    break;
                }
            }
            out[n++] = (char)tolower(c);
            alnum++;
            sep = false;
        } else {
            sep = true;
        }
    }
    out[n] = '\0';
    return alnum;
}

void chb_slug(const char *id, const char *name, char *out, size_t out_len)
{
    if (name_slug(name, out, out_len) >= 3) {
        return;
    }
    size_t n = strlen(id);
    snprintf(out, out_len, "robot_%s", n > 6 ? id + n - 6 : id);
    for (char *p = out; *p; p++) {
        *p = isalnum((unsigned char)*p) ? (char)tolower((unsigned char)*p) : '_';
    }
}
