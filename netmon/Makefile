# The resident network monitor (netmon.h): the WiFi driver and the small IP stack of
# ../wifi, built as an image of their own for core 2.
#
#   make    -> build/netmon.bin, which goes on the card as piZero2/netmon.bin
WIFI  := ../wifi
SDK   ?= ../uvmc2-sdk
PITREX_TOOLCHAIN ?= /opt/arm-toolchain/bin
CC    := $(PITREX_TOOLCHAIN)/arm-none-eabi-gcc
OBJCOPY := $(PITREX_TOOLCHAIN)/arm-none-eabi-objcopy
# the board: zero2 (default; the image core 2 runs) or zero1 (the first Zero: the same code, called by
# the program that is running, local.h) -> build_zero1/netmon.bin, on the card piZero1/netmon.bin
BOARD ?= zero2
ifeq ($(BOARD),zero1)
B     := build_zero1
ARCH  := -mhard-float -mfloat-abi=hard -mfpu=vfp -march=armv6zk -mtune=arm1176jzf-s
DEFS  := -DNETMON_LOCAL -DRASPPI=1        # RASPPI: the board, for UVM2_PITREX_PERI_BASE (uvm2_pitrex.h), as in pitrex.mk
START := $(B)/local.o
else
B     := build
ARCH  := -mhard-float -mfloat-abi=hard -mfpu=neon-fp-armv8 -march=armv8-a -mtune=cortex-a53
DEFS  :=
START := $(B)/start.o
endif
CFLAGS := -O2 -ffreestanding -ffunction-sections -fdata-sections -fno-common -w $(ARCH) -DNETMON $(DEFS) -DUVM2_PITREX \
          -D__circle__ -DPITREX_JOIN -I. -I$(WIFI)/src -I$(WIFI)/plan9 -I$(SDK)/pitrex -I$(SDK)/uvm2-sdk
SRCS  := recv.c sock.c shim.c bt.c sbc.c jingle.c $(WIFI)/src/netsvc.c $(WIFI)/src/net.c $(WIFI)/src/sdio.c \
         $(WIFI)/plan9/ether4330.c $(WIFI)/plan9/p9compat.c $(WIFI)/plan9/p9emmc.c
OBJS  := $(START) $(patsubst %.c,$(B)/%.o,$(notdir $(SRCS)))
vpath %.c . $(WIFI)/src $(WIFI)/plan9

$(B)/netmon.bin: $(B)/netmon.elf
	$(OBJCOPY) -O binary $< $@
	@echo "netmon: $@ ($$(wc -c < $@ | tr -d ' ') bytes)"
$(B)/netmon.elf: $(OBJS) netmon.ld
	$(CC) -fuse-ld=bfd -nostartfiles $(ARCH) -Wl,--gc-sections -Wl,-Map,$(B)/netmon.map -T netmon.ld -o $@ $(OBJS) -lc -lgcc
$(B)/%.o: %.c netmon.h netmon_sock.h | $(B)
	$(CC) $(CFLAGS) -c $< -o $@
$(B)/start.o: start.S | $(B)
	$(CC) $(ARCH) -c $< -o $@
$(B):
	mkdir -p $(B)
# the encoder on the host: a sweep through it, decoded by ffmpeg, and how close it came back
sbc-check: | build
	cc -O2 -o build/sbc_check sbc_check.c sbc.c -lm && cd build && ./sbc_check && \
	ffmpeg -hide_banner -loglevel error -y -f sbc -i sweep.sbc -f s16le -ac 1 back.raw && python3 ../sbc_compare.py
