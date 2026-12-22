# Everything a PiTrex's card needs, for both boards (Pi Zero W and Pi Zero 2 W):
#
#   make            build/card/: copy its contents to an empty FAT32 card
#   make zip        the same as one file, build/pitrex-card.zip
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
PROGRAMS  := radio podcasts calibra update
# the ones that need the monitor's client put in (the others link it themselves)
GUESTS    := calibra
# his rules: the compiler from the PATH, and no copying to his card or down his serial cable
HIS       := PATH="$(PITREX_TOOLCHAIN):$$PATH" $(MAKE) MAKE_IMAGE= SERIAL_TRANSFER=

.PHONY: card zip baremetal bootstrap menu monitor programs emulators settings firmware clean
card: bootstrap menu monitor programs emulators settings firmware
	rm -rf $(CARD); mkdir -p $(CARD)/piZero1 $(CARD)/piZero2 $(CARD)/games
	cp -R card/. build/firmware/. $(CARD)/
	cp $(PITREX_BM)/pitrex/loader/pitrex.img $(PITREX_BM)/pitrex/loader/pitrex7.img $(CARD)/
	sed -E 's/^(rotation[[:space:]]*=[[:space:]]*).*/\11/' vmmenu/third_party/VMMenu/vmmenu.cfg > $(CARD)/vmmenu.cfg
	cp vmmenu/$(ZERO1)/loader.pit netmon/build_zero1/netmon.bin $(CARD)/piZero1/
	cp vmmenu/$(ZERO2)/loader.pit netmon/build/netmon.bin $(CARD)/piZero2/
	cp $(foreach p,$(PROGRAMS),$(p)/$(ZERO1)/$(p).img) $(CARD)/piZero1/
	cp $(foreach p,$(PROGRAMS),$(p)/$(ZERO2)/$(p).img) $(CARD)/games/
	# the cartridges, played by Malban's exact emulator (malban_vecx/paths.c says where they go)
	mkdir -p $(CARD)/roms/vectrex && cp -R cartridges/*.BIN cartridges/bios $(CARD)/roms/vectrex/
	mkdir -p $(CARD)/gamedata/vecx && mv $(CARD)/vectrex.ini $(CARD)/gamedata/vecx/
	# and the homebrew and demos (homebrew/), the demos in a group of their own; a cartridge
	# named twice (card-extra/ again) is listed once
	cp -R homebrew/. $(CARD)/roms/vectrex/ && rm -f $(CARD)/roms/vectrex/titles.lst $(CARD)/roms/vectrex/README.md
	awk -F'|' '!/^[[:space:]]*(#|$$)/ && !seen[$$1]++ { g = ($$2 ~ /\(demo\)$$/) ? "Vectrex Demos" : "Vectrex"; \
	  print g "|" $$2 "|" $$1 "|" ($$3 ? $$3 : "vectrexexact.img") "," $$1 }' \
	  cartridges/titles.lst homebrew/titles.lst $(wildcard card-extra/cartridges.lst) >> $(CARD)/vmmenu.base
	# Malban's Vectorblade: his emulator, and the cartridge it loads from "vectrex", which on this
	# card is roms/vectrex/ (malban_vecx/paths.c: his chdir("vectrex") goes there when it exists);
	# its high scores (VB_HS.SAV, VB_GS.SAV) are written beside it the first time it runs
	cp vectorblade/VECTORBLADE.NIB $(CARD)/roms/vectrex/
	echo "Vectrex|Vectorblade|vectorblade|vectorblade.img" >> $(CARD)/vmmenu.base
	cp build/malban_vecx/zero1/*.img $(CARD)/piZero1/
	cp build/malban_vecx/zero2/*.img malban-settings/build/visettings.img $(CARD)/games/
	python3 music/menu_tune.py $(CARD)/menu.ym
	cp card/pitrexSample.raw $(CARD)/
	# the packages in card/ come installed, as the menu installs them, and not as packages
	python3 tools/preinstall.py $(CARD) card/*.uvp && rm -f $(CARD)/*.uvp
	# the radio's stations as a file on the card, always (config/radio.cfg: edited there, no rebuild),
	# the same list the radio is built with (radio/stations.cfg)
	mkdir -p $(CARD)/config && cp radio/stations.cfg $(CARD)/config/radio.cfg
	# your own files, if any (card-extra/, not in git): config/wifi.cfg, packages, cartridges in
	# roms/vectrex/ with their lines for the menu in cartridges.lst, "FILE.BIN|Title"
	[ ! -d card-extra ] || cp -R card-extra/. $(CARD)/
	rm -f $(CARD)/cartridges.lst
	@echo "card: $$(du -sh $(CARD) | cut -f1) in $(CARD)"

# the files themselves at the zip's top: unpacked on an empty FAT32 card, it starts
zip: card
	rm -f build/pitrex-card.zip
	cd $(CARD) && zip -qrX ../pitrex-card.zip .
	@echo "zip: build/pitrex-card.zip ($$(du -h build/pitrex-card.zip | cut -f1))"

# MALBAN'S TREE IS BUILT IN A COPY: the submodule stays as he published it
baremetal: build/baremetal/.built
build/baremetal/.built: $(BAREMETAL)/Rules.mk
	rm -rf build/baremetal; mkdir -p build/baremetal
	cp -R $(BAREMETAL)/pitrex $(BAREMETAL)/Rules.mk $(BAREMETAL)/vectrexBase $(BAREMETAL)/vecx.* build/baremetal/
	# f_chmod, left out of his card library: the menu hides gamedata/ with it
	perl -pi -e 's/^(#define\s+_USE_CHMOD\s+)0/$${1}1/' build/baremetal/pitrex/baremetal/ffconf.h
	grep -qE '^#define[[:space:]]+_USE_CHMOD[[:space:]]+1' build/baremetal/pitrex/baremetal/ffconf.h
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
	  with=; case " $(GUESTS) " in *" $$p "*) with=PITREX_WITH=$(ROOT)/netmon/guest.mk;; esac; \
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
