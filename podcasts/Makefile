# podcasts — podcasts on the PiTrex (src/podcasts.c): a podcast's RSS feed read over HTTP or
# HTTPS (../netaudio) through the menu's network monitor, its MP3 episodes played with their
# places kept, heard on a Bluetooth device or the console's speaker, and drawn by the beam.
#
#   make pitrex   -> build_pitrex/podcasts.img (make_card.sh puts it in the menu's Multimedia)
#   make host-test -> feeds, TLS, places in an episode, checked on this machine (../netaudio/test)
#
# podcasts.cfg is the list the image is built with; config/podcasts.cfg on the card replaces it.
UVMC2_SDK ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../uvmc2-sdk)
PITREX_BM ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../build/baremetal)
NETMON_DIR   := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../netmon)
NETAUDIO_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../netaudio)
UVM2_NAME   = podcasts
UVM2_SRCS   = src/podcasts.c $(NETAUDIO_DIR)/src/feed.c
PITREX_CFLAGS += -Isrc -Ibuild_gen
include $(NETMON_DIR)/client.mk
UVM2_SRCS  += $(NETMON_CLIENT_SRCS)
include $(NETAUDIO_DIR)/netaudio.mk
UVM2_SRCS  += $(NETAUDIO_SRCS)

# the built-in podcasts, as a C string; written again only when podcasts.cfg changes
PODCASTS_GEN := $(shell sh gen_list.sh podcasts.cfg build_gen/podcasts_list.h)

include $(UVMC2_SDK)/pitrex/pitrex.mk

.PHONY: host-test
host-test:
	$(MAKE) -C $(NETAUDIO_DIR)/test check
