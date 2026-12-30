// SPDX-License-Identifier: GPL-3.0-or-later
//
// Between the node (chb_matter.cpp) and the robot on it (mt_vac.cpp).

#pragma once

#include <esp_matter.h>

#include "chb_core.h"

// Adds the robot's endpoint, before Matter starts, from what the bridge
// remembers of it: it needn't answer yet.
esp_err_t mt_vac_create(esp_matter::node_t *node, const chb_vac_t &v);
// Follows the robot from here on; after Matter started.
esp_err_t mt_vac_run(void);
// The robot makes a sound.
void mt_vac_locate(void);

// The name controllers show for the node (chb_matter.cpp).
void mt_set_label(const char *name);
