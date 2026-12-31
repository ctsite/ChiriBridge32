# SPDX-License-Identifier: GPL-3.0-or-later
TESTS += test_usage
test_usage_SRCS := test_usage.c $(ROOT)/components/chb_usage/src/chb_usage_report.c \
                   $(ROOT)/components/chb_settings/src/chb_restarts.c
test_usage_CFLAGS := -I$(ROOT)/components/chb_usage/src -I$(ROOT)/components/chb_settings/include

# The choice itself, with the real chb_usage.c over a made-up bridge.
TESTS += test_usage_choice
test_usage_choice_SRCS := test_usage_choice.c $(ROOT)/components/chb_usage/src/chb_usage_report.c \
                          $(ROOT)/components/chb_settings/src/chb_restarts.c
test_usage_choice_CFLAGS := -Istub_usage $(foreach c,usage core rr settings ota net mqtt,-I$(ROOT)/components/chb_$(c)/include) \
                            -I$(ROOT)/components/chb_usage/src
