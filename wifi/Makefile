# WiFi on the PiTrex (Raspberry Pi Zero 2 W), a step per program:
#
#   make pitrex                -> build_pitrex/wifiprobe.img      step 1: is the chip there, which one
#   make pitrex PROG=wifiscan  -> build_pitrex_scan/wifiscan.img  step 2: firmware up, networks listed
#   make pitrex PROG=wifijoin  -> build_pitrex_join/wifijoin.img  step 3: joined, an address by DHCP, answers ping
#   make pitrex PROG=wifiload  -> build_pitrex_load/wifiload.img  step 4: takes an image over the network and starts it
#                                 (tools/wifipush.py <address> <image>)
#
# (the card's games/<name>.img). Each has its own build folder: they share source files and
# are compiled with different flags.
#
# Both read what they need from the card first, because the chip sits on the controller the SD
# card uses: once the pins are handed over the card cannot be read until the console is
# restarted. wifiscan needs, on the card: config/wifi.cfg and wifi/brcmfmac43436-sdio.{bin,txt,clm_blob}.
#
# wifiscan's driver is Plan 9's ether4330.c (plan9/, with its licence), compiled as Circle
# compiles it (-D__circle__) on this folder's own compatibility layer.
UVMC2_SDK ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../uvmc2-sdk)
PITREX_BM ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../build/baremetal)
PROG ?= wifiprobe
PITREX_CFLAGS = -std=gnu11 -Isrc -I$(PITREX_BM)/pitrex/baremetal
ifeq ($(PROG),wifiscan)
UVM2_NAME     = wifiscan
UVM2_SRCS     = src/scan_main.c src/sdio.c plan9/ether4330.c plan9/p9compat.c plan9/p9emmc.c
PITREX_BUILD  = build_pitrex_scan
PITREX_CFLAGS += -Iplan9 -D__circle__
# ten lines of 30 characters: the default list held about seven of them (seen on the console)
PITREX_CMD_CAPACITY = 32768
else ifeq ($(PROG),wifijoin)
# step 3: wifiscan, then joins config/wifi.cfg's network (the firmware does WPA) and asks for an address
UVM2_NAME     = wifijoin
UVM2_SRCS     = src/scan_main.c src/net.c src/sdio.c plan9/ether4330.c plan9/p9compat.c plan9/p9emmc.c
PITREX_BUILD  = build_pitrex_join
PITREX_CFLAGS += -Iplan9 -D__circle__ -DWIFI_JOIN -DPITREX_JOIN
PITREX_CMD_CAPACITY = 32768
else ifeq ($(PROG),wifiload)
# step 4: wifijoin, then takes a program image from tools/wifipush.py and starts it
UVM2_NAME     = wifiload
UVM2_SRCS     = src/scan_main.c src/net.c src/load.c src/bootmarks.c src/sdio.c plan9/ether4330.c plan9/p9compat.c plan9/p9emmc.c
PITREX_BUILD  = build_pitrex_load
PITREX_CFLAGS += -Iplan9 -D__circle__ -DWIFI_JOIN -DPITREX_JOIN -DWIFI_LOAD $(if $(LOAD_PAD),-DLOAD_PAD_BYTES=$(LOAD_PAD))
PITREX_BUILD  := $(PITREX_BUILD)$(if $(LOAD_PAD),_pad)
PITREX_CMD_CAPACITY = 32768
else ifeq ($(PROG),nettest)
# the network inside a program (src/netsvc.h, net.mk) and the card with WiFi up, on trial
UVM2_NAME     = nettest
WIFI_DIR     := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
include $(WIFI_DIR)/net.mk
UVM2_SRCS     = src/nettest.c $(NET_SRCS)
PITREX_BUILD  = build_pitrex_nettest
PITREX_CMD_CAPACITY = 32768
else ifeq ($(PROG),core2probe)
# the network inside a program (src/netsvc.h, net.mk) and the card with WiFi up, on trial
UVM2_NAME     = core2probe
WIFI_DIR     := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
include $(WIFI_DIR)/net.mk
UVM2_SRCS     = src/core2probe.c $(NET_SRCS)
PITREX_BUILD  = build_pitrex_core2probe
PITREX_CMD_CAPACITY = 32768
else ifeq ($(PROG),busprobe)
# what the board does with requests that do not wait for RDY (src/busprobe.c)
UVM2_NAME     = busprobe
WIFI_DIR     := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
include $(WIFI_DIR)/net.mk
UVM2_SRCS     = src/busprobe.c $(NET_SRCS)
PITREX_BUILD  = build_pitrex_busprobe
PITREX_CMD_CAPACITY = 32768
else ifeq ($(PROG),sdprobe)
# a diagnosis sent with WiFi Load: can the card be mounted after WiFi used its controller
UVM2_NAME     = sdprobe
UVM2_SRCS     = src/sdprobe.c
PITREX_BUILD  = build_pitrex_sdprobe
PITREX_CMD_CAPACITY = 32768
else ifeq ($(PROG),wifiprobe)
UVM2_NAME     = wifiprobe
UVM2_SRCS     = src/main.c src/sdio.c
else
$(error PROG is wifiprobe, wifiscan, wifijoin, wifiload, nettest, core2probe, busprobe or sdprobe)
endif
include $(UVMC2_SDK)/pitrex/pitrex.mk
