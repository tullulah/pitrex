# The baremetal tree's SETTINGS screen as a program (settings.c says why).
#
#   make    -> build/visettings.img, which goes on the card as piZero2/visettings.img
#
# This program is that tree's, not the SDK's: its libraries (lib7), and the flags, link order
# and toolchain of its Rules.mk for BUILD_FOR=zero2. The rules are written out here instead of
# including that file, whose own targets rebuild the libraries inside the tree.
PITREX_BM        ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))../build/baremetal)
PITREX_TOOLCHAIN ?= /opt/arm-toolchain/bin
CC      := $(PITREX_TOOLCHAIN)/arm-none-eabi-gcc
OBJCOPY := $(PITREX_TOOLCHAIN)/arm-none-eabi-objcopy
LIB_DIR := $(PITREX_BM)/pitrex/lib7
CFLAGS  := -fuse-ld=bfd -Ofast -I$(PITREX_BM)/pitrex -I$(PITREX_BM)/pitrex/vectrex/uspi/include \
           -L$(LIB_DIR) -mhard-float -mfloat-abi=hard -mfpu=neon-fp-armv8 -march=armv8-a \
           -mtune=cortex-a53 -ffreestanding -nostartfiles -DPITREX_DEBUG -DRASPPI=3 -DUSE_PL011_UART=1
LIBS    := -lvectrexInterface -luspi -lm -lc $(LIB_DIR)/linkerHeapDefBoot.ld -lbaremetal

# where his library's settings file is on this card (config/): ../malban_vecx/paths.c
PATHS   := ../malban_vecx/paths.c

build/visettings.img: settings.c $(PATHS)
	@mkdir -p build
	$(CC) $(CFLAGS) -o build/settings.o -c settings.c
	$(CC) $(CFLAGS) -DPATHS_HOME='"visettings"' -o build/paths.o -c $(PATHS)
	$(CC) $(CFLAGS) -Wl,--wrap=__fopen -Wl,--wrap=__chdir -o build/visettings.elf build/settings.o build/paths.o $(LIBS)
	$(OBJCOPY) build/visettings.elf -O binary $@
	@echo "$@ ($$(wc -c < $@ | tr -d ' ') bytes)"
