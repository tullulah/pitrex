#!/usr/bin/env python3
"""radios.py VECTREXBASE -- the calls of radios.h (Bluetooth and WiFi kept on; radios.c says how)
put in a COPY of Malban's vectrexBase (build.sh makes it). It refuses, and writes nothing, if
the sources are not as expected."""
import os
import sys

base = sys.argv[1]
INCLUDE = '#include "radios.h"\n'
EDITS = {
    'vecx.c': [
        ('#include "e8910.h"\n', '#include "e8910.h"\n' + INCLUDE),
        ('\t\t  v_writePSG(snd_select, VIA.ora);\n', '\t\t  if (!radios_take(snd_select, VIA.ora)) v_writePSG(snd_select, VIA.ora);\n'),
        # the answer to a read of port B or of the interrupt flags, before anything looks at it
        ('                data =  V_GET(address);\n              }\n#ifdef DIRECT_EMULATION\n',
         '                data =  V_GET(address);\n'
         '                if ((address & 0xf) == 0) data = radios_port_b(data, VIA.orb, VIA.ora);\n'
         '                /* T2 asked about (0x20), no ramp running (T1 out, 0x40): the frame is drawn */\n'
         '                if ((address & 0xf) == 0xd && (data & 0x40) && (CPU.reg_a == 0x20 || CPU.reg_b == 0x20)) radios_idle(!(data & 0x20));\n'
         '              }\n#ifdef DIRECT_EMULATION\n'),
        ('                    vectrexButtonState = data;\n',
         '                    data = radios_buttons(data);\n                    vectrexButtonState = data;\n'),
    ],
    'e6522.c': [
        # (plain `inline` has no body of its own in C99: a compiler that chooses to call it finds none)
        ('inline void via_write_direct(uint16_t address, uint8_t data)\n', 'static inline __attribute__((always_inline)) void via_write_direct(uint16_t address, uint8_t data)\n'),
        ('      delayData[viaAccessCounter] = data;\n', '      delayData[viaAccessCounter] = radios_strobe(address, data, snd_select);\n'),
    ],
    'main.c': [
        # his console reads the serial port Bluetooth is behind
        ('      if (isTerminalAccessAllowed) \n', '      if (0) \n'),
    ],
}
out = {}
for name, edits in EDITS.items():
    src = open(os.path.join(base, name)).read()
    for old, new in edits:
        if src.count(old) != 1:
            sys.exit('radios.py: %r is %d times in %s, not once: look at what changed there' % (old.strip(), src.count(old), name))
        src = src.replace(old, new)
    if name == 'e6522.c':
        at = src.index('#include')
        src = src[:at] + INCLUDE + src[at:]
    out[name] = src
for name, src in out.items():
    open(os.path.join(base, name), 'w').write(src)
