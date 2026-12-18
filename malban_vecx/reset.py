#!/usr/bin/env python3
"""reset.py MAIN_C -- the console's reset button as a way back to the menu, in a COPY of
vectrexBase/main.c (build.sh makes the copy; Malban's tree is never written).

WHY. His emulators built with DIRECT_EMULATION (vecx.exact, vecx.lineart, vecx.vectorblade)
leave only by the four buttons of controller 1 (main.c, "Vectrex 4 button press detected").
His library watches the reset button in v_WaitRecal (v_resetDetection), and these emulators
never call it: the emulated 6809 draws straight to the console's VIA. So the button cleared the
VIA, the emulated program went on as if nothing had happened, and the screen stayed black until
the power was switched off (Vectorblade, 2026-11-29).

WHAT. After each slice of emulation, the console's two data-direction registers are read. The
reset clears both. While the emulated program has set either of them (its own copy, VIA.ddra and
VIA.ddrb) and the console reads both 0, the button has been pressed: wait until it is up again
(a data-direction register keeps what is written to it only then, as v_resetDetection does), and
leave the way the four buttons do (returnToPiTrex: it takes the other cores and the interrupts
down first, which v_resetDetection does not).

It refuses, and writes nothing, if main.c is not as expected.
"""
import sys

path = sys.argv[1]
src = open(path).read()

ANCHOR_TOP = 'extern volatile int singleStep;\n'
ANCHOR_LOOP = '      vecx_direct(10000);\n'
HELPER = '''
/* THE CONSOLE'S RESET BUTTON (added by malban_vecx/reset.py,
 * which says why). */
static void resetButtonToMenu(void)
{
  if ((VIA.ddra == 0) && (VIA.ddrb == 0)) return;          /* the program has them so itself */
  if ((GET(VIA_DDR_a) != 0) || (GET(VIA_DDR_b) != 0)) return;
  printf("Reset button: back to the menu\\r\\n");
  while ((GET(VIA_DDR_a) == 0) && (GET(VIA_DDR_b) == 0))
  {
    SET(VIA_DDR_a, 0xff);
    ADD_DELAY_CYCLES(4);
  }
  returnToPiTrex();
}
'''
CALL = '      resetButtonToMenu();\n'

for anchor in (ANCHOR_TOP, ANCHOR_LOOP):
    if src.count(anchor) != 1:
        sys.exit('reset.py: %r is not once in %s: look at what changed there' % (anchor.strip(), path))
if 'resetButtonToMenu' in src:
    sys.exit('reset.py: %s already has it' % path)
src = src.replace(ANCHOR_TOP, ANCHOR_TOP + HELPER, 1)
src = src.replace(ANCHOR_LOOP, ANCHOR_LOOP + CALL, 1)
open(path, 'w').write(src)
