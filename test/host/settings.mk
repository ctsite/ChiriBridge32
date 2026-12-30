# SPDX-License-Identifier: GPL-3.0-or-later
TESTS += test_settings
test_settings_SRCS := test_settings.c $(ROOT)/components/chb_settings/src/chb_settings_doc.c
test_settings_CFLAGS := -I$(ROOT)/components/chb_settings/include
