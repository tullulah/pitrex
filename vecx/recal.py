#!/usr/bin/env python3
"""recal.py IN OUT -- vecx.c with Wait_Recal ($F192) RUN, not skipped.

His source hands the picture over there and returns from the routine at once. On his boards his
library's own v_WaitRecal then does to the console what the BIOS would have done; here the console
is the emulated one and nobody does it: the beam was not brought back to the centre (Web Wars,
2026-11-24) and timer 2 was never started again. Bedlam looks at that timer, and without it did
not draw its walls nor its enemies (2026-12-18). It also asks the BIOS for 49407 cycles a picture
and was shown at 50 a second, two thirds too fast.
So the picture is handed over and the BIOS's routine runs. Its wait for timer 2 ($F19E, BITA
<$0D / BEQ) is not emulated cycle by cycle: the cycles left are counted and the timer put at its
end. VECX_PERIOD (vecx_seams.h) is given the time between two pictures.
It refuses, and writes nothing, if the source is not as expected; prints "ok" when OUT is right."""
import sys

src = open(sys.argv[1]).read()
def once(old, new):
    global src
    if src.count(old) != 1:
        sys.exit('recal.py: %r is %d times there, not once' % (old.strip(), src.count(old)))
    src = src.replace(old, new)

at = src.index('          case 0xF192:// Wait_Recal\n')
end = src.index("            CPU.reg_pc = 0xF36A; // any RTS          \n            CPU.reg_dp = 0xd0;\n            break;\n          }\n", at)
stop = src.index('          }\n', end) + len('          }\n')
old = src[at:stop]
if 'vecx_render();' not in old or '0xC825' not in old or len(old) > 1200:
    sys.exit('recal.py: the Wait_Recal case is not as expected')
once(old, '''          case 0xF192:// Wait_Recal: the picture is over, and the BIOS's routine runs (recal.py)
          {
            static uint32_t pictureStart;
            WRMissed = 0;
            oldT2Trigger = cycleCount;
            fcycles = FCYCLES_INIT;
            VECX_PERIOD(cycleCount - pictureStart);
            pictureStart = cycleCount;
            vecx_render();
            vector_draw_cnt = 0;
            goto run;
          }
          case 0xF19E:// its wait for timer 2
          {
            if (!(VIA.ifr & 0x20))
            {
              if (VIA.t2on && VIA.t2int && !(VIA.acr & 0x20)) {
                cycleCount += VIA.t2c; VIA.t2c = 0;
                /* Seen by this very BITA, as the console does when the timer ends during its read. The
                 * interrupt, if it is enabled, comes after it: Bedlam draws in that interrupt, which starts
                 * the timer again, and its second game waited here for ever (2026-12-18). */
                VIA.ifr |= 0x20;
              }
              else VIA.ifr |= 0x20;       /* nothing is going to end it */
            }
            goto run;
          }
''')
once('''          default:
          {      
            uint16_t icycles = e6809_sstep(VIA.ifr & 0x80, 0);
''', '''          default:
          run:
          {      
            VECX_TURN();
            uint16_t icycles = e6809_sstep(VIA.ifr & 0x80, 0);
''')
open(sys.argv[2], 'w').write(src)
print('ok')
