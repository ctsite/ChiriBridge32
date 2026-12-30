// SPDX-License-Identifier: GPL-3.0-or-later
//
// How many TLS connections are open at once. Each needs tens of KB while it
// opens, so whoever wants one takes a slot first and waits when none is free.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void chb_tls_init(void);
bool chb_tls_acquire(uint32_t timeout_ms);
void chb_tls_release(void);

#ifdef __cplusplus
}
#endif
