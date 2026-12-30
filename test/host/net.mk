# SPDX-License-Identifier: GPL-3.0-or-later
TESTS += test_net_rules
test_net_rules_SRCS := test_net_rules.c $(ROOT)/components/chb_net/src/chb_net_rules.c
test_net_rules_CFLAGS := -I$(ROOT)/components/chb_net/src
