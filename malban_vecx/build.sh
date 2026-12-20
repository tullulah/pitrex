#!/bin/bash
# build.sh OUT_DIR — Malban's programs of the baremetal tree that are his Vectrex emulator run
# straight to the console's VIA (vecx.exact, vecx.lineart, vecx.vectorblade, and the video and
# audio players: the same emulator with a cartridge of his that streams), for both Pi Zeros, with the console's reset button as a way
# back to the menu (reset.py says why). His tree is not touched: vectrexBase and each
# emulator's folder are copied under OUT_DIR/work and built there against his libraries.
#   OUT_DIR/zero2/<name>.img   OUT_DIR/zero1/<name>.img
# The three that play cartridges keep Bluetooth and the WiFi on (radios.c); the two players do
# not: what they stream is the PSG's volume itself, which has no registers to play again.
# Every one finds its files where this card keeps them (paths.c).
#   EXTRA="battlezone2 vterm"   other programs of his tree to build the same way, from the folders
#                      of those names in EXTRA_FROM
#   UVMC2_SDK=<path>   the SDK whose card code and ports the monitor's client uses
# NOPATCH=1 builds them as they are, to compare with the images we used to ship.
set -e
OUT=$(mkdir -p "$1" && cd "$1" && pwd)
HERE=$(cd "$(dirname "$0")" && pwd)
MB=${PITREX_BM:-$HERE/../build/baremetal}
export PATH="${PITREX_TOOLCHAIN:-/opt/arm-toolchain/bin}:$PATH"   # GCC 10.3, as his libraries were built
W=$OUT/work
rm -rf "$W"; mkdir -p "$W"
cp -R "$MB/vectrexBase" "$W/vectrexBase"
cp "$MB/Rules.mk" "$W/"            # the emulators include it as ../Rules.mk
[ -n "$NOPATCH" ] || python3 -I "$HERE/reset.py" "$W/vectrexBase/main.c"
[ -n "$NOPATCH" ] || python3 -I "$HERE/cart_ram.py" "$W/vectrexBase/vecx.c"
[ -n "$NOPATCH" ] || python3 -I "$HERE/bank_t1.py" "$W/vectrexBase/e6522.c"
[ -n "$NOPATCH" ] || { cp "$HERE/pace.h" "$W/vectrexBase/"; python3 -I "$HERE/pace.py" "$W/vectrexBase/vecx.c"; }
SDK=$(cd "${UVMC2_SDK:-$HERE/../uvmc2-sdk}" && pwd)
NM=$(cd "$HERE/../netmon" && pwd)
cp -R "$W/vectrexBase" "$W/vectrexBase_bt"
cp "$HERE/radios.h" "$HERE/radios.c" "$W/vectrexBase_bt/"
python3 -I "$HERE/radios.py" "$W/vectrexBase_bt"
cp "$HERE/replay.h" "$W/vectrexBase_bt/"; python3 -I "$HERE/replay.py" "$W/vectrexBase_bt/vecx.c"
WRAPS="-Wl,--wrap=returnToPiTrex -Wl,--wrap=disk_read -Wl,--wrap=disk_write -Wl,--wrap=disk_ioctl -Wl,--wrap=disk_initialize -Wl,--wrap=disk_status"
PATHS="-Wl,--wrap=__fopen -Wl,--wrap=__chdir"
arch_of() { case $1 in
  zero1) echo "-mfloat-abi=hard -mfpu=vfp -march=armv6zk -mtune=arm1176jzf-s -DRASPPI=1" ;;
  zero2) echo "-mfloat-abi=hard -mfpu=neon-fp-armv8 -march=armv8-a -mtune=cortex-a53 -DRASPPI=3" ;; esac; }
paths() {       # paths BOARD HOME OUT.o
  arm-none-eabi-gcc -O2 -std=gnu11 -ffreestanding $(arch_of $1) -DPATHS_HOME="\"$2\"" -I"$MB/pitrex" -c "$HERE/paths.c" -o "$3"
}
libs() {        # libs BOARD "objects and wraps of ours, before the rest": LIBS as Rules.mk has it
  local lib=$MB/pitrex/lib; [ $1 = zero1 ] || lib=${lib}7
  echo "$2 $PATHS -lvectrexInterface -luspi -lm -lc $lib/linkerHeapDefBoot.ld -lbaremetal -lgcc"
}
client() {      # client BOARD: the monitor's client and radios.c, built once a board
  local o=$W/client.$1 arch f
  mkdir -p "$o"
  case $1 in
    zero1) arch="-mfloat-abi=hard -mfpu=vfp -march=armv6zk -mtune=arm1176jzf-s -DRASPPI=1 -DNETMON_LOCAL" ;;
    zero2) arch="-mfloat-abi=hard -mfpu=neon-fp-armv8 -march=armv8-a -mtune=cortex-a53 -DRASPPI=3" ;;
  esac
  for f in "$W/vectrexBase_bt/radios.c" "$NM/netmon_client.c" "$NM/netmon_sock.c" "$NM/psg_bt.c" "$NM"/../wifi/src/{sdmux,sdhost,sdio}.c "$SDK/pitrex/uvm2_sd_pitrex.c"; do
    arm-none-eabi-gcc -O2 -std=gnu11 -ffreestanding -ffunction-sections -fdata-sections -fno-common $arch -DUVM2_PITREX -DUSE_PL011_UART=1 \
      -I"$W/vectrexBase_bt" -I"$NM" -I"$NM/../wifi/src" -I"$SDK/pitrex" -I"$SDK/uvm2-sdk" -I"$SDK/pitrex/compat" -I"$MB/pitrex" -I"$MB/pitrex/baremetal" \
      -I"$W/vecx.vectorblade.$1" -c "$f" -o "$o/$(basename "$f" .c).o"
  done
}
for emu in exact lineart vectorblade videoplayer audioplayer; do
  for board in zero2 zero1; do
    d=$W/vecx.$emu.$board
    mkdir -p "$d/build" "$d/build7"
    cp "$MB/vecx.$emu/Makefile" "$MB/vecx.$emu/vectrexConfig.h" "$d/"
    name=$(sed -n 's/^TARGET_BASE *= *//p' "$d/Makefile")
    base=$W/vectrexBase; ours=
    paths $board vecx "$d/paths.o"
    case $emu in exact|lineart|vectorblade)
      [ -d "$W/client.$board" ] || client $board
      base=$W/vectrexBase_bt
      uart=; [ $board = zero2 ] || uart=-Wl,--wrap=RPI_AuxUartWrite
      ours="$(echo "$W/client.$board"/*.o) $WRAPS $uart -Wl,--gc-sections" ;;
    esac
    make -s -C "$d" BUILD_FOR=$board BASE_DIR="$MB" VECX_DIR="$base/" MAKE_IMAGE= SERIAL_TRANSFER= "LIBS=$(libs $board "$d/paths.o $ours")" "$name.img" >"$d/build.log" 2>&1 \
      || { tail -20 "$d/build.log"; exit 1; }
    mkdir -p "$OUT/$board"; cp "$d/$name.img" "$OUT/$board/$name.img"
    echo "$board/$name.img $(wc -c < "$OUT/$board/$name.img" | tr -d ' ')"
  done
done
for p in ${EXTRA:-}; do
  for board in zero2 zero1; do
    d=$W/$p.$board
    cp -R "$EXTRA_FROM/$p" "$d"
    name=$(sed -n -e 's/^TARGET_BASE *= *//p' -e 's/^TARGET[[:space:]]*= *\([a-z0-9]*\)\.img/\1/p' "$d/Makefile" | head -1)
    rm -rf "$d/build" "$d/build7" "$d/$name.img"; mkdir -p "$d/build" "$d/build7"
    paths $board $name "$d/paths.o"
    make -s -C "$d" BUILD_FOR=$board BASE_DIR="$MB" MAKE_IMAGE= SERIAL_TRANSFER= "LIBS=$(libs $board "$d/paths.o")" "$name.img" >"$d/build.log" 2>&1 \
      || { tail -20 "$d/build.log"; exit 1; }
    cp "$d/$name.img" "$OUT/$board/$name.img"
    echo "$board/$name.img $(wc -c < "$OUT/$board/$name.img" | tr -d ' ')"
  done
done
