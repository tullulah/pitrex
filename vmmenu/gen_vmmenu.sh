#!/bin/sh
# gen_vmmenu.sh IN OUT — VMMenu's vmmenu.c with what the host replaces taken out, so that the
# menu reaches the host's own (src/): credits() (vmm_uvm2.c: pages that fit the Vectrex) and
# intro() (vmm_logo.c: the PiTrex logo instead of MAME's), author() (vmm_uvm2.c: the screen
# saver's credits instead of VMMenu's name and address) and reallyescape() (vmm_uvm2.c: there is
# nothing to quit to on the PiTrex, so no "Press quit again to exit") renamed away, drawshape()
# renamed for vmm_logo.c's to stand in front (the PiTrex logo with its curves), and its block that
# drew the flat system logos beside the list replaced by one call to vmm_side_logos
# (vmm_logo.c: the same logos, from .vec files, extruded and turning in 3D); PrintString() renamed
# away for vmm_text.c's, which takes less working out; and the eight names a list shows at once
# made vmm_list_rows (vmm_text.c), with the two places where it scrolls following, and its down
# arrow where the row after the last would be (at -330 it sat on the card's version). A link wrap does
# not do any of it: the calls are in the same file. Prints "ok"; refuses, printing nothing, if
# IN does not have each of these exactly once as expected.
in=$1; out=$2
LOGOS_FROM='/\*\*\* Print manufacturer logos at side of screen \*\*\*/'
LOGOS_TO='// Now print the games list menu'
[ "$(grep -c '^int credits(void)$' "$in")" = 1 ] || exit 1
[ "$(grep -c '^vObject intro(void)$' "$in")" = 1 ] || exit 1
[ "$(grep -c '^void author(int bright)$' "$in")" = 1 ] || exit 1
[ "$(grep -c '^int reallyescape(void)$' "$in")" = 1 ] || exit 1
[ "$(grep -c '^void drawshape(vObject shape)$' "$in")" = 1 ] || exit 1
[ "$(grep -c "$LOGOS_FROM" "$in")" = 1 ] || exit 1
[ "$(grep -c "$LOGOS_TO" "$in")" = 1 ] || exit 1
[ "$(grep -c '^void PrintString(char \*text, int xpos' "$in")" = 1 ] || exit 1
[ "$(grep -c 'if (totgames>8)' "$in")" = 1 ] || exit 1
[ "$(grep -c 'printed<8' "$in")" = 1 ] || exit 1
[ "$(grep -c 'gamenumtemp<(totgames-8)' "$in")" = 1 ] || exit 1
[ "$(grep -c 'gamenumtemp>5' "$in")" = 1 ] || exit 1
[ "$(grep -c 'totgames-3' "$in")" = 3 ] || exit 1
[ "$(grep -c 'PrintString(">", 0, -330, 270' "$in")" = 1 ] || exit 1
mkdir -p "$(dirname "$out")"
sed -e 's/^#include "editlist.h"$/&\
extern volatile int vmm_list_rows;/' \
    -e 's/^int credits(void)$/int vmm_upstream_credits(void)/' \
    -e 's/^vObject intro(void)$/vObject vmm_upstream_intro(void)/' \
    -e 's/^void author(int bright)$/void vmm_upstream_author(int bright)/' \
    -e 's/^int reallyescape(void)$/int vmm_upstream_reallyescape(void)/' \
    -e 's/^void drawshape(vObject shape)$/void vmm_lines_drawshape(vObject shape)/' \
    -e 's/^void PrintString(char \*text/void vmm_upstream_PrintString(char *text/' \
    -e 's/totgames>8/totgames>vmm_list_rows/; s/printed<8/printed<vmm_list_rows/' \
    -e 's/totgames-8/totgames-vmm_list_rows/; s/gamenumtemp>5/gamenumtemp>vmm_list_rows-2/; s/totgames-3/totgames-2/g' \
    -e 's/PrintString(">", 0, -330, 270/PrintString(">", 0, 150 - 35 * vmm_list_rows, 270/' "$in" |
awk -v from='/*** Print manufacturer logos at side of screen ***/' -v to="$LOGOS_TO" '
    index($0, from) { print "         vmm_side_logos(vectorgames->name, ticks, xmax);   /* gen_vmmenu.sh: src/vmm_logo.c */"; skip = 1; next }
    index($0, to)   { skip = 0 }
    !skip' > "$out.new" || exit 1
grep -q 'vmm_side_logos(vectorgames->name' "$out.new" || exit 1
cmp -s "$out.new" "$out" || cp "$out.new" "$out"
echo ok
