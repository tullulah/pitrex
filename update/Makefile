# update - the system updated over the WiFi (src/update.c, issue #1): the versions from GitHub's
# releases, the one picked downloaded over HTTPS through the menu's network monitor, checked
# (size, SHA-256, every file's CRC) and written at the card's top, config/ kept.
#
#   make pitrex                      -> build_pitrex/update.img (the Zero 2)
#   make pitrex PITREX_BOARD=zero1   -> build_pitrex1/update.img
UVMC2_SDK ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../uvmc2-sdk)
PITREX_BM ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../build/baremetal)
NETMON_DIR   := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../netmon)
NETAUDIO_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../netaudio)

# the version this card runs, as the menu says it (vmmenu/Makefile): a tag from the CI, else git's
ifeq ($(strip $(PITREX_VERSION)),)
PITREX_VERSION := $(shell git -C $(dir $(lastword $(MAKEFILE_LIST))) describe --tags --always --dirty 2>/dev/null)
endif

UVM2_NAME   = update
UVM2_SRCS   = src/update.c
PITREX_CFLAGS += -Isrc '-DUPDATE_VERSION="$(PITREX_VERSION)"'
include $(NETMON_DIR)/client.mk
UVM2_SRCS  += $(NETMON_CLIENT_SRCS)
include $(NETAUDIO_DIR)/netaudio.mk
UVM2_SRCS  += $(NETAUDIO_SRCS)

include $(UVMC2_SDK)/pitrex/pitrex.mk
