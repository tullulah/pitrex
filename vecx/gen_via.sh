#!/bin/sh
# gen_via.sh IN OUT — e6522.c without its accesses to the console's real VIA (the Makefile
# says why). Prints "ok" when OUT is right; refuses, printing nothing, if IN does not have
# those accesses exactly as expected: a tree that changed is looked at, not patched blind.
in=$1; out=$2
count() { grep -c -F "$1" "$in"; }
[ "$(count 'data = V_GET(address);// only for T2')" = 2 ] || exit 1
[ "$(count 'V_SET(address, data)')" = 6 ] || exit 1
[ "$(count '((V_GET(address)) & 0x20); //set original VIA flag')" = 1 ] || exit 1
[ "$(count 'VIA.ifr = VIA.ifr & (0xff-0x20); //remove T2 flag')" = 2 ] || exit 1   # one of the two is already a comment
# PB6 BANK SWITCHING IN THE EMULATED VIA TOO. His source switches the bank of a 64 KB
# cartridge (and the 256 KB ones) only in via_write_direct, the VIA of the emulators that pass
# their writes through; this one uses via_write_emulated, which wrote ORB and DDRB and never
# changed bank: a 64 KB cartridge ran into its other half and drew one line after its title
# (Telengard, and a homebrew; reported 2026-11-29). The same two calls go in, at the same
# writes, inside that function only.
[ "$(sed -n '/^inline void via_write_emulated/,/^}/p' "$in" | grep -c -F 'VIA.orb = data;')" = 1 ] || exit 1
[ "$(sed -n '/^inline void via_write_emulated/,/^}/p' "$in" | grep -c -F 'VIA.ddrb = data;')" = 1 ] || exit 1
[ "$(sed -n '/^inline void via_write_emulated/,/^}/p' "$in" | grep -c -F 'setPB6FromVectrex')" = 0 ] || exit 1
# TIMER 2 SETS ITS FLAG IN THE EMULATED VIA. His emulated timer 2 counts but leaves the line
# that raises IFR bit 5 commented out: the flag is read from the console's real VIA instead
# (the IFR read above, taken out here). Without either, a program that waits for T2 itself and
# not through Wait_Recal spun forever: Telengard, right after its first screen (2026-11-29).
[ "$(count '//      VIA.ifr |= 0x20;')" = 1 ] || exit 1
sed -e 's#//      VIA.ifr |= 0x20;#VIA.ifr |= 0x20;#' \
    -e '/^inline void via_write_emulated/,/^}/ s|VIA.orb = data;|setPB6FromVectrex(data, VIA.ddrb); VIA.orb = data;|' \
    -e '/^inline void via_write_emulated/,/^}/ s|VIA.ddrb = data;|setPB6FromVectrex(VIA.orb, data); VIA.ddrb = data;|' \
    -e 's|V_SET(address, data)|VECX_VIA_SET(address, data)|' \
    -e 's|data = V_GET(address);// only for T2||' \
    -e '/((V_GET(address)) & 0x20); \/\/set original VIA flag/d' \
    -e '/VIA.ifr = VIA.ifr & (0xff-0x20); \/\/remove T2 flag/d' "$in" > "$out.new" || exit 1
grep -q -e 'V_GET' -e 'V_SET(' "$out.new" && exit 1
cmp -s "$out.new" "$out" || cp "$out.new" "$out"
echo ok
