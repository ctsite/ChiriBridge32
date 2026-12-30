# SPDX-License-Identifier: GPL-3.0-or-later
RR := $(ROOT)/components/chb_rr
TESTS += test_rr_proto
test_rr_proto_SRCS := test_rr_proto.c $(RR)/src/rr_proto.c $(CRYPTO_AES_SRCS)
test_rr_proto_CFLAGS := $(CRYPTO_AES_CFLAGS) -I$(RR)/include

TESTS += test_rr_model
test_rr_model_SRCS := test_rr_model.c $(RR)/src/rr_model.c
test_rr_model_CFLAGS := -I$(RR)/include

TESTS += test_rr_sched
test_rr_sched_SRCS := test_rr_sched.c $(RR)/src/rr_sched.c
test_rr_sched_CFLAGS := -I$(RR)/include
