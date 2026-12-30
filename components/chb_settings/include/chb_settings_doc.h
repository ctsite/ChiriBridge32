// SPDX-License-Identifier: GPL-3.0-or-later
//
// The storage-independent part of chb_settings: field helpers that edit a
// parsed document in place (so unknown keys survive), and the settings
// backup format. No ESP-IDF headers here, so the host tests build it.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CHB_BACKUP_MAGIC "chiribridge32_backup"
#define CHB_BACKUP_FORMAT 1

// Field access with defaults. A field of the wrong type counts as missing.
const char *chb_json_str(const cJSON *obj, const char *name, const char *def);
double chb_json_num(const cJSON *obj, const char *name, double def);
bool chb_json_bool(const cJSON *obj, const char *name, bool def);
cJSON *chb_json_obj(cJSON *obj, const char *name); // the child object, created when missing

// Replace a field or add it, keeping the order and every other field.
// chb_json_set_str with NULL removes the field.
void chb_json_set_str(cJSON *obj, const char *name, const char *value);
void chb_json_set_num(cJSON *obj, const char *name, double value);
void chb_json_set_bool(cJSON *obj, const char *name, bool value);
void chb_json_set_null(cJSON *obj, const char *name);
void chb_json_set_item(cJSON *obj, const char *name, cJSON *item); // takes ownership

// Compare dotted versions ("0.4.1"): <0, 0, >0. Pre-release suffixes after
// '-' sort before the release and among themselves as semantic versioning
// orders them ("0.5.0-beta.2" < "0.5.0-beta.10" < "0.5.0").
int chb_version_compare(const char *a, const char *b);

// Whether a document key may be stored and restored: 1..15 characters of
// [A-Za-z0-9_].
bool chb_settings_key_valid(const char *key);

// Whether a UI language code may be stored (ui.lang): a language tag of at
// most 15 characters, 2-3 lowercase letters then "-" subtags of 1-8 letters
// or digits ("en", "zh-Hant", "pt-BR"). Only the form is checked: the
// languages themselves are data of the web page (i18n/languages.json), so a
// new one needs no firmware change, and a page that doesn't know a stored
// code follows the browser instead.
#define CHB_LANG_MAX 15
bool chb_settings_lang_valid(const char *code);

// A key is a unit slot ("u00".."u99").
bool chb_settings_is_vac_key(const char *key);

// Build a backup. `docs` maps document keys to their stored text; keys
// starting with "t_" are left out. A stored text that isn't valid JSON is
// kept verbatim under "raw". Takes no ownership of `docs`.
cJSON *chb_backup_build(const char *bridge_id, const char *firmware, int64_t now, const cJSON *docs_text);

// Parse and validate a backup file. NULL when it isn't one.
cJSON *chb_backup_parse(const char *text, size_t len);

// What a backup holds, as /api/restore/check reports it.
cJSON *chb_backup_summary(const cJSON *backup, const char *my_bridge_id, const char *my_firmware);

#ifdef __cplusplus
}
#endif
