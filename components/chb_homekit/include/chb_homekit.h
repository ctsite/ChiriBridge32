// SPDX-License-Identifier: GPL-3.0-or-later
//
// chb_homekit: the HAP bridge, one bridged accessory per robot
// (docs/homekit.md).

#pragma once

#include "chb_platform.h"

#ifdef __cplusplus
extern "C" {
#endif

const chb_platform_t *chb_homekit_platform(void);

#ifdef __cplusplus
}
#endif
