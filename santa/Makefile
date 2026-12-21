# santa - where Santa is on Christmas Eve, on the PiTrex (src/santa.c): the route downloaded
# over HTTPS (../netaudio's http) through the menu's network monitor, and a globe drawn as curves.
#
#   make pitrex                      -> build_pitrex/santa.img (the Zero 2)
#   make pitrex PITREX_BOARD=zero1   -> build_pitrex1/santa.img
#
# src/coast.h is written by tools/gen_coast.py (its header says from what).
UVMC2_SDK ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../uvmc2-sdk)
PITREX_BM ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../build/baremetal)
NETMON_DIR   := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../netmon)
NETAUDIO_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../netaudio)
UVM2_NAME   = santa
UVM2_SRCS   = src/santa.c
PITREX_CFLAGS += -Isrc
include $(NETMON_DIR)/client.mk
UVM2_SRCS  += $(NETMON_CLIENT_SRCS)
include $(NETAUDIO_DIR)/netaudio.mk
UVM2_SRCS  += $(NETAUDIO_SRCS)

include $(UVMC2_SDK)/pitrex/pitrex.mk

# ---- the web's simulator (WASM) ---------------------------------------------------------------
#   make web   -> build_wasm/game.js + game.wasm + game.data (the sounds, at /santa/ in its file
#                 system): the folder vectrex-studio-web serves as public/play/santa/.
# santa.c with SANTA_WEB (no network: the built-in route on the browser's clock) on top of the
# simulator's v_* contract through src/web/santa_web.c, as hardware/pitrex/abisal does.
EMSDK      ?= $(HOME)/emsdk
EMSDK_PY   := $(firstword $(wildcard $(EMSDK)/python/*/bin))
EMCC_PATH  := $(if $(EMSDK_PY),$(EMSDK_PY):,)$(EMSDK)/upstream/emscripten:$(PATH)
WEB_SRCS    = src/santa.c src/web/santa_web.c $(UVMC2_SDK)/uvm2-sdk/uvm2_text.c $(UVMC2_SDK)/pitrex-sim/sdk_host.c
WEB_CFLAGS  = -std=gnu11 -O2 -w -DUVM2_HOST -DUVM2_BENCH_NO_CORE1 -DSANTA_WEB -Isrc -I$(UVMC2_SDK)/uvm2-sdk -I$(UVMC2_SDK)/pitrex-sim/include
WEB_LDFLAGS = -sASYNCIFY -sASYNCIFY_STACK_SIZE=65536 \
              -sINITIAL_MEMORY=67108864 -sALLOW_MEMORY_GROWTH=1 \
              -sINVOKE_RUN=0 -sEXIT_RUNTIME=0 \
              -sMODULARIZE=1 -sEXPORT_NAME=createSimModule \
              -sEXPORTED_RUNTIME_METHODS=callMain,FS,HEAPU8,HEAP16 \
              -sEXPORTED_FUNCTIONS=_main,_malloc,_free,_jack_render_lr,_jack_rate,_jack_buffer \
              $(foreach f,$(wildcard build_audio/*.RAW),--preload-file $(f)@/santa/$(notdir $(f)))
web:
	mkdir -p build_wasm
	PATH="$(EMCC_PATH)" emcc $(WEB_CFLAGS) $(WEB_SRCS) $(WEB_LDFLAGS) -o build_wasm/game.js
	@echo "=== web build OK: build_wasm/ ==="
.PHONY: web
