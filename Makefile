# Everything a PiTrex's card needs, for both boards (Pi Zero W and Pi Zero 2 W):
#
#   make            build/card/: copy its contents to an empty FAT32 card
#   make clean
#
# One piece:  make menu | monitor | programs | emulators | bootstrap | firmware
#   PITREX_TOOLCHAIN   GCC 10.3 (gnu-rm), its bin folder; Rust is needed too (README.md)
ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
export UVMC2_SDK        ?= $(ROOT)/uvmc2-sdk
export PITREX_BM        ?= $(ROOT)/build/baremetal
export PITREX_TOOLCHAIN ?= /opt/arm-toolchain/bin
BAREMETAL := third_party/pitrex-baremetal
CARD      := build/card
BOARDS    := zero1 zero2
ZERO1     := build_pitrex1
ZERO2     := build_pitrex
PROGRAMS  := radio podcasts calibra
# his rules: the compiler from the PATH, and no copying to his card or down his serial cable
HIS       := PATH="$(PITREX_TOOLCHAIN):$$PATH" $(MAKE) MAKE_IMAGE= SERIAL_TRANSFER=

.PHONY: card baremetal bootstrap menu monitor programs emulators settings firmware clean
card: bootstrap menu monitor programs emulators settings firmware
	rm -rf $(CARD); mkdir -p $(CARD)/piZero1 $(CARD)/piZero2 $(CARD)/games
	cp -R card/. build/firmware/. $(CARD)/
	cp $(PITREX_BM)/pitrex/loader/pitrex.img $(PITREX_BM)/pitrex/loader/pitrex7.img $(CARD)/
	sed -E 's/^(rotation[[:space:]]*=[[:space:]]*).*/\11/' vmmenu/third_party/VMMenu/vmmenu.cfg > $(CARD)/vmmenu.cfg
	cp vmmenu/$(ZERO1)/loader.pit netmon/build_zero1/netmon.bin $(CARD)/piZero1/
	cp vmmenu/$(ZERO2)/loader.pit netmon/build/netmon.bin $(CARD)/piZero2/
	for p in $(PROGRAMS); do cp $$p/$(ZERO1)/$$p.img $(CARD)/piZero1/ && cp $$p/$(ZERO2)/$$p.img $(CARD)/games/ || exit 1; done
	cp build/malban_vecx/zero1/*.img $(CARD)/piZero1/
	cp build/malban_vecx/zero2/*.img malban-settings/build/visettings.img $(CARD)/games/
	@echo "card: $$(du -sh $(CARD) | cut -f1) in $(CARD)"

# MALBAN'S TREE IS BUILT IN A COPY: the submodule stays as he published it
baremetal: build/baremetal/.built
build/baremetal/.built: $(BAREMETAL)/Rules.mk
	rm -rf build/baremetal; mkdir -p build/baremetal
	cp -R $(BAREMETAL)/pitrex $(BAREMETAL)/Rules.mk $(BAREMETAL)/vectrexBase $(BAREMETAL)/vecx.* build/baremetal/
	for b in $(BOARDS); do for d in baremetal vectrex; do \
	  $(HIS) -C build/baremetal/pitrex/$$d BUILD_FOR=$$b || exit 1; done; done
	touch $@
bootstrap: baremetal
	$(HIS) -C $(PITREX_BM)/pitrex/loader BUILD_FOR=zero1 pitrex.img
	$(HIS) -C $(PITREX_BM)/pitrex/loader BUILD_FOR=zero2 pitrex7.img

# one after another: the two boards share the SDK's Rust build folder
menu: baremetal
	$(MAKE) -C vmmenu pitrex PITREX_BOARD=zero1 PITREX_BUILD=$(ZERO1)
	$(MAKE) -C vmmenu pitrex PITREX_BOARD=zero2 PITREX_BUILD=$(ZERO2)
monitor:
	$(MAKE) -C netmon BOARD=zero1 SDK=$(UVMC2_SDK)
	$(MAKE) -C netmon SDK=$(UVMC2_SDK)
programs: baremetal
	for p in $(PROGRAMS); do \
	  with=; [ $$p = calibra ] && with=PITREX_WITH=$(ROOT)/netmon/guest.mk; \
	  $(MAKE) -C $$p pitrex PITREX_BOARD=zero1 PITREX_BUILD=$(ZERO1) $$with && \
	  $(MAKE) -C $$p pitrex PITREX_BOARD=zero2 PITREX_BUILD=$(ZERO2) $$with || exit 1; done
emulators: baremetal
	bash malban_vecx/build.sh build/malban_vecx
settings: baremetal
	$(MAKE) -C malban-settings
firmware:
	tools/fetch_firmware.sh firmware.lst build/firmware

clean:
	rm -rf build netmon/build netmon/build_zero1 malban-settings/build
	for p in vmmenu $(PROGRAMS); do rm -rf $$p/$(ZERO1) $$p/$(ZERO2) $$p/build_gen $$p/gen; done
