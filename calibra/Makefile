# calibra — the console's calibration screen as a standalone image.
#
#   make pitrex    -> build_pitrex/kernel7l.img, for a PiTrex (Pi Zero 2 W)
#
# The .um2 is built by ../build_uvm2.sh calibra.
UVMC2_SDK ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../uvmc2-sdk)
PITREX_BM ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../build/baremetal)
UVM2_NAME  = calibra
UVM2_SRCS  = src/main.c
include $(UVMC2_SDK)/pitrex/pitrex.mk
