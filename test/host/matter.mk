# SPDX-License-Identifier: GPL-3.0-or-later
TESTS += test_mt_map
test_mt_map_SRCS := test_mt_map.c $(addprefix $(ROOT)/components/,chb_matter/src/mt_map.c chb_rr/src/rr_model.c)
test_mt_map_CFLAGS := $(addprefix -I$(ROOT)/components/,chb_matter/src chb_rr/include)
