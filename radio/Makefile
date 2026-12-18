# radio — internet radio on the PiTrex (src/radio.c): MP3 stations over HTTP or HTTPS
# (../netaudio) through the menu's network monitor, heard on a Bluetooth device or the console's speaker, and drawn by
# the beam as an oscilloscope.
#
#   make pitrex   -> build_pitrex/radio.img (make_card.sh puts it in the menu's Multimedia)
#   make host-test -> the stream, TLS and the monitor's TCP checked on this machine (../netaudio/test)
#
# stations.cfg is the list the image is built with; config/radio.cfg on the card replaces it.
UVMC2_SDK ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../uvmc2-sdk)
PITREX_BM ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../build/baremetal)
NETMON_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../netmon)
NETAUDIO_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../netaudio)
UVM2_NAME   = radio
UVM2_SRCS   = src/radio.c
PITREX_CFLAGS += -Isrc -Ibuild_gen
include $(NETMON_DIR)/client.mk
UVM2_SRCS  += $(NETMON_CLIENT_SRCS)
include $(NETAUDIO_DIR)/netaudio.mk
UVM2_SRCS  += $(NETAUDIO_SRCS)

# the built-in stations, as a C string; written again only when stations.cfg changes
RADIO_GEN := $(shell sh gen_stations.sh stations.cfg build_gen/stations.h)

include $(UVMC2_SDK)/pitrex/pitrex.mk

.PHONY: host-test
host-test:
	$(MAKE) -C $(NETAUDIO_DIR)/test check
