# SPDX-License-Identifier: GPL-3.0-or-later
TESTS += test_mqtt_rules
test_mqtt_rules_SRCS := test_mqtt_rules.c $(addprefix $(ROOT)/components/,chb_mqtt/src/chb_mqtt_rules.c \
                        chb_mqtt/src/chb_mqtt_ha.c chb_rr/src/rr_model.c)
test_mqtt_rules_CFLAGS := $(addprefix -I$(ROOT)/components/,chb_mqtt/src chb_core/include chb_rr/include)
TESTS += test_mqtt_slug
test_mqtt_slug_SRCS := test_mqtt_slug.c $(ROOT)/components/chb_base/src/chb_slug.c
