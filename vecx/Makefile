# The baremetal tree's Vectrex emulator (vectrexBase/), drawn with the uvmc2-sdk.
#
#   make pitrex    -> build_pitrex/vecx_sdk.img (the card's piZero2/vecx_sdk.img)
#
# His sources, compiled from his tree as they are, on ../vi_on_sdk in place of his drawing
# library — and built as the emulator that follows the beam and hands over lines, not the one
# that passes VIA writes through: vectrexConfig.h, here, says which and why.
UVMC2_SDK ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../uvmc2-sdk)
PITREX_BM ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../build/baremetal)
VECX      := $(PITREX_BM)/vectrexBase
UVM2_NAME  = vecx_sdk
GEN       := build_pitrex/gen
UVM2_SRCS  = $(addprefix $(VECX)/, e8910.c e6809.c) $(GEN)/vecx_edac.c $(GEN)/vecx_main.c $(GEN)/vecx_psg.c $(GEN)/vecx_via.c vecx_dump.c
# this folder first: its vectrexConfig.h is the one the sources include.
# -fgnu89-inline: e6522.c defines functions `inline` and calls them from other files, which
# only links if the compiler happens to inline every call; this makes them ordinary functions.
PITREX_CFLAGS = -std=gnu11 -fgnu89-inline -I. -I$(VECX)

# ONE LINE OF vecx.c IS CHANGED, by this rule and nowhere else. When the emulator does not pass
# VIA writes through, his source drops what the game writes to the sound chip (the chip is
# emulated, and nothing plays the emulation). Here the console has the real chip and the SDK
# writes to it, so the write goes on to v_writePSG. The rule refuses to build if that line is
# not there exactly once: a tree that changed must be looked at, not patched blind.
SOUND_LINE := if (!directEmulation) return;
SOUND_NEW  := if (!directEmulation) { VECX_PSG(snd_select, VIA.ora); return; }
# (its own name: objects are named by file name, and there are two vecx.c to find otherwise.
# Written while this file is read, so that it is there when make looks for the sources; and
# only when it differs, so that nothing is rebuilt for it.)
# WAIT_RECAL IS NOT EMULATED: at $$F192 the emulator hands the frame over and returns from the
# routine at once. On his boards that is right, because his library's own v_WaitRecal then does
# to the real console what the BIOS routine would have done. Here the console is the emulated
# one, and nothing does it: the integrators were never brought back to the centre between
# frames and the timer kept whatever scale the game last used, where the BIOS leaves the beam
# zeroed at the centre and the scale at $$7F. A game that zeroes for itself all the time hid
# it (Mine Storm); Web Wars came out as lines thrown across the tube (2026-11-24). The state
# the BIOS leaves is put in, the way his own PrintStr shortcut does after a string.
# TWO SEAMS FOR BISECTING A WRONG PICTURE ON THE CONSOLE (host/ says the core's list of lines
# is right, so what is wrong is in how it reaches the tube): the brightness of each line and
# the sound chip's writes. (A third, the strings, was a pattern that also caught
# v_printStringRasterFont and renamed it into nothing; it went unnoticed on the board because
# the linker drops that function. The host build found it.) Each is a macro that is the plain thing
# unless a test build says otherwise (VECX_TEST_CFLAGS, the variants at the end of this file).
# (from the bracket on: an opening one would start a character class in sed)
# THE BIOS'S OWN TEXT. At $$F495 (Print_Str) his source does not run the routine: it reads the
# string and hands it to his library, which draws it its own way — here, the layer's stroke
# font. VECX_PRINTSTR lets the emulated BIOS draw the string itself instead (vecx_seams.h).
PRINT_LINE := cycles = PrintStr(cycles);
PRINT_NEW  := VECX_PRINTSTR(cycles);
COLOR_LINE := ].color = color;
COLOR_NEW  := ].color = VECX_COLOR(color);
# THE INTRO'S DASHED BOXES: the line goes to VECX_PATTERNED with the scale, which cuts the
# dashes (vecx_seams.h says why).
PAT_LINE   := v_directDraw32Patterned(x0, y0, x1, y1, brightness, pattern);
PAT_NEW    := VECX_PATTERNED(x0, y0, x1, y1, brightness, pattern, scale);
VECX_HERE  := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
PITREX_CFLAGS += -include $(VECX_HERE)/vecx_seams.h $(VECX_TEST_CFLAGS)
RECAL_CASE := case 0xF192:
RECAL_LINE := CPU.reg_dp = 0xd0;
RECAL_NEW  := CPU.reg_dp = 0xd0; if (!directEmulation) { DAC.curr_x = DAC_MAX_X / 2; DAC.curr_y = DAC_MAX_Y / 2; DAC.ysh = DAC.xsh = 0; VIA.pcr = 0xcc; VIA.ca2 = 0; VIA.ora = 0; VIA.orb = 1; VIA.t1ll = 0x7f; }
# THE MEMORY A CARTRIDGE BRINGS (AnimAction's): malban_vecx/cart_ram.py, the same for both emulators
RAM_GEN := $(shell mkdir -p $(GEN); python3 -I $(VECX_HERE)/../malban_vecx/cart_ram.py $(VECX)/vecx.c $(GEN)/vecx_ram.c && echo ok)
ifneq ($(RAM_GEN),ok)
$(error vecx: the writes to the cartridge are not in $(VECX)/vecx.c as cart_ram.py expects)
endif
VECX_GEN := $(shell mkdir -p $(GEN); n=$$(grep -cF '$(SOUND_LINE)' $(VECX)/vecx.c); m=$$(grep -cF '$(RECAL_CASE)' $(VECX)/vecx.c); \
              [ "$$n" = 1 ] && [ "$$m" = 1 ] && sed -e 's|$(SOUND_LINE)|$(SOUND_NEW)|' \
                  -e 's|$(COLOR_LINE)|$(COLOR_NEW)|' -e 's|$(PRINT_LINE)|$(PRINT_NEW)|' -e 's|$(PAT_LINE)|$(PAT_NEW)|' \
                  -e '/$(RECAL_CASE)/,/break;/ s|$(RECAL_LINE)|$(RECAL_NEW)|' $(GEN)/vecx_ram.c > $(GEN)/vecx_psg.c.new && \
              grep -qF 'VIA.t1ll = 0x7f; }' $(GEN)/vecx_psg.c.new && grep -qF 'VECX_COLOR(color)' $(GEN)/vecx_psg.c.new && grep -qF 'VECX_PRINTSTR(cycles)' $(GEN)/vecx_psg.c.new && grep -qF 'VECX_PATTERNED' $(GEN)/vecx_psg.c.new && \
              { cmp -s $(GEN)/vecx_psg.c.new $(GEN)/vecx_psg.c || cp $(GEN)/vecx_psg.c.new $(GEN)/vecx_psg.c; echo ok; })
# THE EMULATED VIA REACHED THROUGH TO THE REAL ONE. e6522.c, even built without
# DIRECT_EMULATION, sends the game's accesses to timer 2 and to the interrupt registers on to
# the console's VIA (V_SET / V_GET, "only for T2"): reads of T2 and of IFR, writes of T2, IFR
# and IER. On his boards the program is the only one on the bus. Here core 1 is drawing the
# frame's list on that bus while core 0 emulates: every one of those accesses landed in the
# middle of a stroke, and the game's IER writes cleared the mark the SDK keeps there. The
# picture was wrong only while the emulator ran — a fixed list was perfect, and so was the
# game the moment it stopped (four buttons held: "it freezes and there are no glitches",
# 2026-11-24, which is what found this). The emulation of timer 2 is all there in the same
# file; it is left to do its job: the reads keep the emulated value, the writes go nowhere.
# (gen_via.sh and not a rule written out here: its patterns have parentheses that make's
# $(shell ...) cannot carry.)
VIA_GEN := $(shell mkdir -p $(GEN); sh $(VECX_HERE)/gen_via.sh $(VECX)/e6522.c $(GEN)/vecx_via.c)
MAIN_GEN := $(shell sh $(VECX_HERE)/gen_main.sh $(VECX)/main.c $(GEN)/vecx_main.c)
# THE BEAM ON THE TUBE LAGS THE INTEGRATORS: edac.c with its analog step's inputs a few cycles
# late (gen_edac.py says why: Aklabeth broken into dashes, Telengard's bright corners).
EDAC_GEN := $(shell mkdir -p $(GEN); python3 -I $(VECX_HERE)/gen_edac.py $(VECX)/edac.c $(GEN)/vecx_edac.c)
ifneq ($(EDAC_GEN),ok)
$(error vecx: edac.c's analog step is not as gen_edac.py expects: look at what changed there)
endif
ifneq ($(MAIN_GEN),ok)
$(error vecx: main.c does not read vectrex.ini the way gen_main.sh expects: look at what changed there)
endif
ifneq ($(VIA_GEN),ok)
$(error vecx: the accesses to the real VIA are not in $(VECX)/e6522.c as expected: look at what changed there)
endif
ifneq ($(VECX_GEN),ok)
$(error vecx: '$(SOUND_LINE)' or the Wait_Recal shortcut is not in $(VECX)/vecx.c as expected: look at what changed there)
endif

# IT STARTS IN roms/: the cartridges are roms, and it finds them as vectrex/<cartridge> from
# where it starts (main.c, loadVectrexBin), so they are in roms/vectrex/. Its settings file,
# which main.c reads by bare name, is its own data: VECX_INI (vecx_seams.h), by the rule below.
PITREX_GAME_DIR = /roms
# THE LIST'S ROOM, the Pi's and not the UVMC2's. The emulated BIOS draws its text dot by dot
# (about 90 lines a row of text), and the UVMC2's 8192 commands came from uvm2.mk: a screen of
# text filled the list and its lower lines were not drawn — the same as ESB's initials screen
# here (aae_esb's Makefile). 2 x 3 x 32768 = 192 KB of the Pi's memory.
PITREX_CMD_CAPACITY ?= 32768
# THE PICTURE AS THE VECTREX DRAWS IT: the emulated cartridge's units are the tube's own, so the
# layer does not fit it to the calibration's WIN X / WIN Y (vi_on_sdk.c, VI_PHYSICAL_PICTURE).
PITREX_CFLAGS += -DVI_PHYSICAL_PICTURE
include $(dir $(lastword $(MAKEFILE_LIST)))../vi_on_sdk/vi_on_sdk.mk
include $(UVMC2_SDK)/pitrex/pitrex.mk

# THE BISECTION'S VARIANTS: the same emulator with one thing taken out each, as images of
# their own (vecx_tA.img ... in build_tA/ ...), to be tried one after another on the console
# from the same card.  make variants
#   A  as it is            B  every line at one brightness      C  no redraw of the last frame
#   D  no sound            G  as it is, and 600 of the lines it draws go to logs/vecx_lines.txt
VARIANT = $(MAKE) pitrex UVM2_NAME=vecx_t$(1) PITREX_BUILD=build_t$(1) $(2)
.PHONY: variants
variants:
	$(call VARIANT,A,)
	$(call VARIANT,B,VECX_TEST_CFLAGS=-DVECX_TEST_FLAT)
	$(call VARIANT,C,PITREX_REPLAY_LAST=0)
	$(call VARIANT,D,VECX_TEST_CFLAGS=-DVECX_TEST_MUTE)
	$(call VARIANT,G,VECX_TEST_CFLAGS=-DVECX_TEST_DUMP)
