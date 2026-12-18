#!/bin/sh
# gen_main.sh IN OUT — main.c with its settings file read from VECX_INI (vecx_seams.h) instead
# of by bare name: the emulator starts in roms/, and its settings are not a rom (the Makefile).
# Prints "ok" when OUT is right; refuses, printing nothing, if IN does not read the file
# exactly once as expected.
in=$1; out=$2
[ "$(grep -c -F 'ini_parse("vectrex.ini"' "$in")" = 1 ] || exit 1
# THE STICKS (readevents): his gives the emulator stick 1 only, in three steps (-80 / +80 of
# the library's reading -> 0x00 / 0x80 / 0xFF), and stick 2 never: a game reading stick 2
# saw it at rest, and Joy_Analog on stick 1 had no values between. VECX_STICKS (vecx_seams.h)
# gives it both, analog. The two lines must be there exactly once each.
[ "$(grep -c -F 'vecx_input(VECTREX_PAD1_X, currentJoy1X<-80?0x00:currentJoy1X>80?0xff:0x80);' "$in")" = 1 ] || exit 1
[ "$(grep -c -F 'vecx_input(VECTREX_PAD1_Y, currentJoy1Y<-80?0x00:currentJoy1Y>80?0xff:0x80);' "$in")" = 1 ] || exit 1
# THE BEAM STANDING LIT ON A CORNER (render): a program that keeps the beam on for some cycles
# after a stroke has stopped leaves a line of no length on the point where the stroke ended.
# On the tube that is a few cycles of dwell; the SDK draws a line of no length as a dot of its
# own, far longer, and Telengard's title had a bright dot on every corner (574 of them in a
# frame, every one on the end of a neighbouring line). VECX_LINE (vecx_seams.h) leaves out a
# line of no length that touches the line before or after it; a dot on its own is drawn.
[ "$(grep -c -F '      v_directDraw32(x0,y0,x1,y1, c );' "$in")" = 1 ] || exit 1
# THE FOUR BUTTONS (emuloop): the way back to the menu first called vecx_save, whatever
# HANDLE_STATES says (the exact emulator asks it). That routine waits for the buttons to be let
# go in a loop that reads them and draws nothing, and with one core nobody refreshes them there:
# the first Zero stayed black for good (2026-12-18). Now it asks, as the other one does.
[ "$(grep -c '^            vecx_save(stateName);$' "$in")" = 1 ] || exit 1
sed -e 's|ini_parse("vectrex.ini"|ini_parse(VECX_INI|' \
    -e 's|      v_directDraw32(x0,y0,x1,y1, c );|      VECX_LINE(v, x0,y0,x1,y1, c);|' \
    -e 's|vecx_input(VECTREX_PAD1_X, currentJoy1X<-80?0x00:currentJoy1X>80?0xff:0x80);|VECX_STICKS();|' \
    -e 's|^            vecx_save(stateName);$|            if (doStates == 1) vecx_save(stateName);|' \
    -e '/vecx_input(VECTREX_PAD1_Y, currentJoy1Y<-80?0x00:currentJoy1Y>80?0xff:0x80);/d' "$in" > "$out.new" || exit 1
[ "$(grep -c -F 'VECX_STICKS();' "$out.new")" = 1 ] || exit 1
[ "$(grep -c -F 'VECX_LINE(v,' "$out.new")" = 1 ] || exit 1
cmp -s "$out.new" "$out" || cp "$out.new" "$out"
echo ok
