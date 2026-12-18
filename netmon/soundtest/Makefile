# soundtest — a game's sound through the SDK's jack (uvm2_jack.h), with nothing else: a
# rising scale, and the numbers that say where it is going (the console's speaker, or the
# Bluetooth device the menu's monitor has connected).
#
#   make pitrex   -> build_pitrex/soundtest.img
UVMC2_SDK  := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../../../../uvmc2-sdk)
NETMON_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))..)
UVM2_NAME   = soundtest
UVM2_SRCS   = src/soundtest.c
include $(NETMON_DIR)/client.mk
UVM2_SRCS  += $(NETMON_CLIENT_SRCS)
include $(UVMC2_SDK)/pitrex/pitrex.mk
