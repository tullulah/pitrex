#!/usr/bin/env python3
"""pace.py VECX_C -- the clock of pace.h (which says why) in a COPY of Malban's vecx.c, for the
emulator that waits in every instruction (EXACT_WAIT_EMULATION). The others are left as they are.
It refuses, and writes nothing, if the source is not as expected."""
import sys

path = sys.argv[1]
src = open(path).read()
EDITS = [
    ('#include "e8910.h"\n',
     '#include "e8910.h"\n#ifdef EXACT_WAIT_EMULATION\n#include "pace.h"\n#else\n#define pace_sync() ((void)0)\n#define pace_wait_read(reg) ((void)0)\n#endif\n'),
    ('                data =  V_GET(address);\n              }\n#ifdef DIRECT_EMULATION\n',
     '                pace_wait_read(address & 15);\n                data =  V_GET(address);\n              }\n#ifdef DIRECT_EMULATION\n'),
    ('                  data =  V_GET(address);\n', '                {\n                  pace_wait_read(address & 15);\n                  data =  V_GET(address);\n                }\n'),
    ('\t\t  v_writePSG(snd_select, VIA.ora);\n', '\t\t  { pace_sync(); v_writePSG(snd_select, VIA.ora); }\n'),
    ('\t\tuint8_t directData = v_readPSG(snd_select);\n', '\t\tpace_sync();\n\t\tuint8_t directData = v_readPSG(snd_select);\n'),
    # INC <$00, which opens every Moveto_d: he answers it with his own copy of the port, and for
    # want of an `else` read the console's as well, two E that the write after it does not have
    ('                if ((address &0xf) == 1)\n                  data = VIA.ora;\n                else\n',
     '                else if ((address &0xf) == 1)\n                  data = VIA.ora;\n                else\n'),
    # his wait after the flag makes up for a read that came two cycles early: here it is on its own
    ('\t\t\t\t\tsetCounter1Mark();\n\t\t\t\t\twaitCounter1Mark((DELAY_AFTER_T1_END_VALUE_DIRECT-2));\n',
     '#ifndef EXACT_WAIT_EMULATION\n\t\t\t\t\tsetCounter1Mark();\n\t\t\t\t\twaitCounter1Mark((DELAY_AFTER_T1_END_VALUE_DIRECT-2));\n#endif\n'),
    ('\t\t  vectrexButtonState = ~v_directReadButtons();\n', '\t\t  pace_sync();\n\t\t  vectrexButtonState = ~v_directReadButtons();\n'),
    ('    NANO_WAIT = (cycleEquivalent-11);\n',
     '    NANO_WAIT = (cycleEquivalent-11);\n#ifdef EXACT_WAIT_EMULATION\n    if (!pace.e) pace_measure();\n#endif\n'),
    ('#ifdef WAIT_EMULATION   \n\n\t    // TODO\n',
     '#ifdef EXACT_WAIT_EMULATION\n'
     '\t    pace_instruction(icycles);\n'
     '\t    if (viaAccessCounter == 0) pace_ahead(VIA.ier & 2);\n'
     '\t    else for (int w = 0; w < viaAccessCounter; w++)\n'
     '\t    {\n'
     '\t      if (w == 0) pace_wait_write(viaAccessCounter - 1);\n'
     '\t      { const uint32_t started = pace_now();\n'
     '\t      V_SET(delayVia[w], delayData[w]);\n'
     '\t      pace_record(delayVia[w], delayData[w], started); }\n'
     '\t      if (w == viaAccessCounter - 1) pace_edge();\n'
     '\t    }\n'
     '\t    viaAccessCounter = 0;\n'
     '#elif defined(WAIT_EMULATION)\n\n\t    // TODO\n'),
]
for old, new in EDITS:
    if src.count(old) != 1:
        sys.exit('pace.py: %r is %d times in %s, not once: look at what changed there' % (old.strip(), src.count(old), path))
    src = src.replace(old, new)
open(path, 'w').write(src)
