# guest.mk — the resident monitor's client in a game that knows nothing of it.
#
#   make pitrex PITREX_WITH=<path to hardware/pitrex/netmon>/guest.mk
#
# The radios stay on when the menu starts it: the SDK's own once-a-frame call
# (uvm2_pitrex_menu_poll) is wrapped and calls netmon_poll first, which on the first Zero is
# what keeps Bluetooth and the WiFi going; and the card is read through the driver that can
# share the board with the radio (client.mk). Nothing in the game's makefile or source changes.
# A program that includes client.mk itself is left as it is.
ifeq ($(NETMON_CLIENT_SRCS),)
NETMON_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
include $(NETMON_DIR)/client.mk
PITREX_WITH_SRCS   := $(NETMON_CLIENT_SRCS)
PITREX_WITH_CFLAGS  = -DNETMON_GUEST -I$(NETMON_DIR) -I$(NETMON_WIFI)/src -I$(PITREX_BM)/pitrex/baremetal
PITREX_LDFLAGS += -Wl,--wrap=uvm2_pitrex_menu_poll
endif
