# VMMenu (Chad Gray's Vector Mame Menu, GPL v3) as the PiTrex's bare-metal menu, drawn with the
# uvmc2-sdk. third_party/VMMenu/README-HERE.md says where the sources come from; src/vmm_uvm2.c
# is the host layer they expect, written for this SDK.
#
#   make pitrex    -> build_pitrex/loader.pit, which goes on the card as piZero2/loader.pit
UVMC2_SDK ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../uvmc2-sdk)
PITREX_BM ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../build/baremetal)
VMM_HERE  := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
VMM       := third_party/VMMenu
UVM2_NAME  = vmmenu
UVM2_SRCS  = src/vmm_uvm2.c \
             src/vmm_music.c src/vmm_logo.c src/vmm_text.c gen/pitrex_logo.c gen/side_logos.c \
             gen/vmm_menu.c $(VMM)/VMMSrc/gamelist.c $(VMM)/VMMSrc/editlist.c \
             $(VMM)/VMMSrc/vchars.c $(VMM)/iniparser/iniparser.c $(VMM)/iniparser/dictionary.c
# -Dlinux: the menu's "which host" switch; its Linux build is the one with a host layer of
#          plain C functions (declared in Linux/LinuxVMM.h and VMMSDL/VMM-SDL.h).
# -DPITREX: its own PiTrex choices (brighter lines).
# -include vmm_host.h: the sources use the C library's file calls (fopen, fgets, fprintf);
#          on this board those are the baremetal tree's wrapper over the card, which that
#          header names and ../vi_on_sdk provides.
# SETTINGS_DIR: where vmmenu.ini (the games) and vmmenu.cfg (the settings) are on the card:
#          its top folder. (The sources join it to the names with and without a slash.)
PITREX_CFLAGS = -std=gnu11 -Dlinux=1 -DPITREX -DSETTINGS_DIR='""' \
                -Isrc -I$(VMM)/VMMSrc -I$(VMM)/iniparser -I$(VMM)/Linux -I$(VMM)/VMMSDL \
                -include src/vmm_host.h
# (not a game in a folder of its own: it starts at the card's top, vi_on_sdk.mk)
PITREX_GAME_DIR =
# the network, switched on and off from Settings (src/vmm_uvm2.c, "WIFI")...
WIFI_DIR := $(VMM_HERE)/../wifi
include $(dir $(lastword $(MAKEFILE_LIST)))../vi_on_sdk/vi_on_sdk.mk
# ...which is the resident monitor's (../netmon): the menu links only its client, and the
# card's driver for the Pi's other controller (the radio takes the first)
NETMON_DIR := $(VMM_HERE)/../netmon
include $(NETMON_DIR)/client.mk
UVM2_SRCS += $(NETMON_CLIENT_SRCS) $(NETMON_DIR)/psg_bt.c
# the menu's `rotation` setting is answered by the host layer (src/vmm_uvm2.c says why)
PITREX_LDFLAGS += -Wl,--wrap=iniparser_getint -Wl,--wrap=createlist
# VMMenu's vmmenu.c, its credits(), intro(), author() and reallyescape() renamed so the host's
# are the ones called
# (gen_vmmenu.sh), and the PiTrex logo taken from the baremetal tree (gen_logo.sh). Written
# while this file is read, so that they are there when make looks for the sources.
GEN_MENU := $(shell sh $(VMM_HERE)/gen_vmmenu.sh $(VMM)/VMMSrc/vmmenu.c gen/vmm_menu.c)
ifneq ($(GEN_MENU),ok)
$(error vmmenu: credits(), intro(), author(), reallyescape() or the logo block is not in $(VMM)/VMMSrc/vmmenu.c as gen_vmmenu.sh expects: look at what changed there)
endif
# the system logos beside the list, from their .vec files (assets/logos, gen_logos.py)
GEN_LOGOS := $(shell python3 -I $(VMM_HERE)/gen_logos.py $(VMM_HERE)/assets/logos gen/side_logos.c)
ifneq ($(GEN_LOGOS),ok)
$(error vmmenu: the logos in assets/logos did not convert (gen_logos.py))
endif
GEN_LOGO := $(shell sh $(VMM_HERE)/gen_logo.sh $(PITREX_BM)/pitrex/loader/icons.i gen/pitrex_logo.c)
ifneq ($(GEN_LOGO),ok)
$(error vmmenu: the PiTrex logo is not in $(PITREX_BM)/pitrex/loader/icons.i as gen_logo.sh expects)
endif
# THE VERSION under the list (src/vmm_logo.c, vmm_version_mark): the card's release tag, given
# by the release build (.github/workflows/card.yml), else what git says of this checkout
# (a tag, or a commit, "-dirty" with changes not committed). In gen/vmm_version.h, rewritten only
# when it changes, so that a new version rebuilds the one file that prints it.
ifeq ($(strip $(PITREX_VERSION)),)
PITREX_VERSION := $(shell git -C $(VMM_HERE) describe --tags --always --dirty 2>/dev/null)
endif
GEN_VERSION := $(shell sh $(VMM_HERE)/gen_version.sh '$(PITREX_VERSION)' gen/vmm_version.h)
ifneq ($(GEN_VERSION),ok)
$(error vmmenu: gen/vmm_version.h was not written)
endif
# resident: the card's bootstrap loads it at LOADER_START
PITREX_LOADER = 1
include $(UVMC2_SDK)/pitrex/pitrex.mk
