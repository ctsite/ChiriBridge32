// SPDX-License-Identifier: GPL-3.0-or-later
//
// Texts as the home apps and MQTT want them. Plain C, tested on the host.
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// At most n - 1 bytes of s, never cutting a UTF-8 character in two.
void chb_utf8_cut(char *out, size_t n, const char *s);

// HomeKit's Firmware Revision is "x[.y[.z]]", numbers only. The first run
// of up to three numbers in a device's own version, without leading zeros:
// "3.12.3" as it is, "ECG2PF.02.04.003.0005" as "2.4.3". false, and "",
// when the version holds none.
bool chb_fw_numeric(const char *version, char *out, size_t n);

// The ASCII topic part of a robot for MQTT. Names are often Chinese, so a
// name with fewer than three ASCII letters or digits falls back to "robot_"
// and the end of its ID. It is fixed when the robot is added and never
// changes on its own, because automations depend on it.
void chb_slug(const char *id, const char *name, char *out, size_t out_len);

#ifdef __cplusplus
}
#endif
