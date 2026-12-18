#!/usr/bin/env python3
"""gen_edac.py IN OUT -- edac.c, with the beam on the tube LAGGING the integrators.

WHY. vecx moves the beam in the same cycle the ramp opens and records a line from wherever the
beam is while it is lit. On a console the beam on the tube follows the integrators some cycles
late (the integrators stop dead when RAMP closes, measured; what lags is the deflection amplifier
and the yoke), and the programs are written for that: Aklabeth and Telengard start the ramp (T1,
32 cycles), light the beam 9 cycles later and blank it 15 cycles after the ramp has stopped. In
vecx the first ~28% of every stroke went by dark and the beam then stood lit on the end point:
Aklabeth broken into dashes and Telengard with a bright dot on every corner, both continuous on
the console under the exact emulator (2026-11-29).

WHAT. The ramp, the two rates and the zero (CA2) reach the integrators VECX_BEAM_LAG cycles
late; the blank and the brightness do not. For what is drawn that is the same as the beam
following the integrators that late. Nothing a program reads depends on it: the joystick
comparator works from the DAC, not from the beam.

THE NUMBER (vecx_seams.h, VECX_BEAM_LAG) is bounded by three ways of drawing:
  Aklabeth/Telengard  light at ramp start + 9                -> the lag >= 9
  the BIOS (Draw_Pat_VL) clears the pattern at the ramp's end + 11 at the earliest
                      (the T1 poll, LDA, CLR)                  -> the lag <= 11
  Ralf's writer (UVMC2) lights at +3, blanks at end + 16     -> 3 .. 16
To see it again: the traced bench (host/), TRC_WIN over one stroke of Aklabeth.

It refuses, writing nothing, if edac.c is not as expected. Prints "ok" when OUT is right.
"""
import sys

src_path, out_path = sys.argv[1:3]
src = open(src_path).read()

# where the step has worked out the ramp and the rates for this cycle
AFTER = "\t\tsig_dx = DAC.dx;\n\t\tsig_dy = DAC.dy;\n\t}\n"
MOVE = "\tif ((sig_ramp == 0) || (VIA.ca2 == 0))\n"
LAG = """\t/* the integrators' inputs, VECX_BEAM_LAG cycles late (gen_edac.py) */
\tint sig_zero = (VIA.ca2 == 0);
\tVECX_BEAM_LAG_STEP(&sig_ramp, &sig_dx, &sig_dy, &sig_zero);
\tif (sig_zero)
\t{
\t\tsig_dx = DAC_MAX_X / 2 - DAC.curr_x;
\t\tsig_dy = DAC_MAX_Y / 2 - DAC.curr_y;
\t}
"""
for text in (AFTER, MOVE):
    if src.count(text) != 1:
        sys.exit(0)
if 'VECX_BEAM_LAG_STEP' in src:
    sys.exit(0)
src = src.replace(AFTER, AFTER + LAG, 1)
src = src.replace(MOVE, "\tif ((sig_ramp == 0) || sig_zero)\n", 1)

try:
    old = open(out_path).read()
except OSError:
    old = None
if old != src:
    open(out_path, 'w').write(src)
print('ok')
