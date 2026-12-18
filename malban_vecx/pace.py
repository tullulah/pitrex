#!/usr/bin/env python3
"""pace.py VECX_C -- the clock of pace.h (which says why) in a COPY of Malban's vecx.c, for the
emulator that waits in every instruction (EXACT_WAIT_EMULATION). The others are left as they are.
It refuses, and writes nothing, if the source is not as expected."""
import sys

path = sys.argv[1]
src = open(path).read()
EDITS = [
    ('void vecx_direct(int32_t cycles)\n',
     '#ifdef EXACT_WAIT_EMULATION\n#include "pace.h"\n#endif\nvoid vecx_direct(int32_t cycles)\n'),
    ('    NANO_WAIT = (cycleEquivalent-11);\n',
     '    NANO_WAIT = (cycleEquivalent-11);\n#ifdef EXACT_WAIT_EMULATION\n    if (!pace.e) pace_measure();\n#endif\n'),
    ('#ifdef WAIT_EMULATION   \n\n\t    // TODO\n',
     '#ifdef EXACT_WAIT_EMULATION\n'
     '\t    pace_instruction(icycles);\n'
     '\t    if (viaAccessCounter == 0) pace_wait(0);\n'
     '\t    else for (int w = 0; w < viaAccessCounter; w++)\n'
     '\t    {\n'
     '\t      if (w == 0) pace_wait_write(viaAccessCounter - 1);\n'
     '\t      V_SET(delayVia[w], delayData[w]);\n'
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
