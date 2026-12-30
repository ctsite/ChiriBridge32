// SPDX-License-Identifier: GPL-3.0-or-later
//
// Settings for the Matter SDK itself (CONFIG_CHIP_PROJECT_CONFIG), included
// before its defaults.

#pragma once

// Announce the robot's name while it can be commissioned, so controllers
// list it by name rather than as a generic Matter accessory. The SDK takes
// the name from a macro; chb_matter fills the array before Matter starts.
#define CHIP_DEVICE_CONFIG_ENABLE_COMMISSIONABLE_DEVICE_NAME 1
#ifdef __cplusplus
extern "C" {
#endif
extern char chb_matter_device_name[33];
#ifdef __cplusplus
}
#endif
#define CHIP_DEVICE_CONFIG_DEVICE_NAME chb_matter_device_name
