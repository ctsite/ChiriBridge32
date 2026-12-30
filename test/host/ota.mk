# SPDX-License-Identifier: GPL-3.0-or-later
TESTS += test_ota_rules
test_ota_rules_SRCS := test_ota_rules.c $(ROOT)/components/chb_ota/src/chb_ota_rules.c
test_ota_rules_CFLAGS := -I$(ROOT)/components/chb_ota/src
