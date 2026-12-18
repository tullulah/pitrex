# vi_on_sdk.mk — for a project that builds a program of the baremetal tree on the uvmc2-sdk:
# include it BEFORE pitrex.mk, after UVM2_SRCS is set.
#
#   the layer's source joins the project's;
#   the tree's headers declare the names (USPi's are included by them);
#   the programs' v_directDraw32 goes through the layer's clipping (vi_on_sdk.c).
VI_ON_SDK_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
PITREX_BM     ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../build/baremetal)
# puff.c is zlib's inflate, as the tree carries it (vi_on_sdk_files.c reads the romsets with it)
UVM2_SRCS     += $(VI_ON_SDK_DIR)/vi_on_sdk.c $(VI_ON_SDK_DIR)/vi_on_sdk_files.c \
                 $(VI_ON_SDK_DIR)/vi_on_sdk_ym.c \
                 $(PITREX_BM)/pitrex/vectrex/puff.c
PITREX_CFLAGS += -I$(VI_ON_SDK_DIR) -I$(PITREX_BM)/pitrex/vectrex/uspi/include
PITREX_LDFLAGS += -Wl,--wrap=v_directDraw32
# ...and their own vectrexinit(), which would take the bus from under core 1, answers with
# what the SDK's start-up already got (vi_on_sdk.c)
PITREX_LDFLAGS += -Wl,--wrap=vectrexinit
# ...and v_WaitRecal reads the controller a program enabled, as his library does (vi_on_sdk.c)
PITREX_LDFLAGS += -Wl,--wrap=v_WaitRecal
# ...and v_init, which every one of his programs calls first, is where his picture's field is
# declared for the SDK to fit to the tube (vi_on_sdk.c)
PITREX_LDFLAGS += -Wl,--wrap=v_init
PITREX_V_API   = 1

# VI_GADGET_LISTS = 1: the tree's lists of text lines with a cursor (itemListAdd,
# itemListDisplay...) and its vector-list display (v_displayAbsolutList_8), for a program whose
# screens are made of them (Elite). They are a stretch of one file of its library,
# vectrexInterface_gadgets.c, that draws only through calls this layer provides — but the file
# as a whole is not a source of its own (the library includes it into another, among its
# keyboard, DIP-switch and tune loaders). So that stretch is copied out, from its first
# function to the line that pulls the tune loader in, behind the headers it needs. If either
# end is not where it is expected, nothing is written and the build stops. (The patterns
# below avoid a lone parenthesis or a hash: inside $(shell ...) make would take them as its own.)
ifeq ($(VI_GADGET_LISTS),1)
VI_GADGETS     := $(PITREX_BM)/pitrex/vectrex/vectrexInterface_gadgets.c
VI_GADGETS_GEN := build_pitrex/gen/vi_gadget_lists.c
VI_GADGETS_OK  := $(shell mkdir -p build_pitrex/gen; \
    a=$$(grep -n '^void v_displayAbsolutList_8.const signed char list' $(VI_GADGETS) | cut -d: -f1); \
    b=$$(grep -n 'include "ymStuff.i"' $(VI_GADGETS) | cut -d: -f1); \
    [ -n "$$a" ] && [ -n "$$b" ] && [ "$$a" -lt "$$b" ] && \
    { cat $(VI_ON_SDK_DIR)/vi_gadget_lists_head.h; sed -n "$${a},$$((b - 1))p" $(VI_GADGETS); } > $(VI_GADGETS_GEN).new && \
    { cmp -s $(VI_GADGETS_GEN).new $(VI_GADGETS_GEN) || cp $(VI_GADGETS_GEN).new $(VI_GADGETS_GEN); echo ok; })
ifneq ($(VI_GADGETS_OK),ok)
$(error vi_on_sdk: the list gadgets are not where expected in $(VI_GADGETS): look at what changed there)
endif
UVM2_SRCS += $(VI_GADGETS_GEN)
endif

# HIS PROGRAMS START IN THEIR OWN FOLDER, gamedata/<name>/ (the image's name without _sdk): they
# open their files by bare name at the top, and the card keeps each program's files together
# (prune_card.py). A program that shares a folder with others (the Vectrex emulator: vectrex/)
# or that is not a game (the menu) sets PITREX_GAME_DIR empty before including this.
PITREX_GAME_DIR ?= /gamedata/$(patsubst %_sdk,%,$(UVM2_NAME))
