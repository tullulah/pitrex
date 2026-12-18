# One fixed frame of the emulator's output, drawn as the emulator draws it (src/main.c).
#   make pitrex -> build_pitrex/vecx_frame.img
UVMC2_SDK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../../../../../uvmc2-sdk)
PITREX_BM ?= $(HOME)/projects/pitrex-baremetal
UVM2_NAME  = vecx_frame
UVM2_SRCS  = src/main.c
# (FRAME_TEST_CFLAGS: the variants below. Here, before pitrex.mk reads the flags.)
PITREX_CFLAGS = -std=gnu11 -Isrc $(FRAME_TEST_CFLAGS)
include $(dir $(lastword $(MAKEFILE_LIST)))../../../vi_on_sdk/vi_on_sdk.mk
include $(UVMC2_SDK)/pitrex/pitrex.mk

# The variants (src/main.c): vecx_fT.img, vecx_fP.img, vecx_fB.img, and all three in vecx_fA.img.
VARIANT = $(MAKE) pitrex UVM2_NAME=vecx_f$(1) PITREX_BUILD=build_f$(1) FRAME_TEST_CFLAGS="$(2)"
.PHONY: variants
variants:
	$(call VARIANT,T,-DFRAME_TEXT)
	$(call VARIANT,P,-DFRAME_PSG)
	$(call VARIANT,B,-DFRAME_BUSY)
	$(call VARIANT,A,-DFRAME_TEXT -DFRAME_PSG -DFRAME_BUSY)
