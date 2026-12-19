#!/usr/bin/env python3
"""replay.py VECX_C -- replay.h (which says why) in a COPY of Malban's vecx.c that pace.py and
radios.py have been through, for the emulator that waits in every instruction
(EXACT_WAIT_EMULATION). The others are left as they are.
It refuses, and writes nothing, if the source is not as expected."""
import sys

path = sys.argv[1]
src = open(path).read()
READ = '{0}pace_wait_read(address & 15);\n{0}data =  V_GET(address);\n'
EDITS = [
    ('static uint8_t read8_port_a()\n', '''static uint8_t read8_port_a();
static uint8_t read8_port_b();
#ifdef EXACT_WAIT_EMULATION
#include "replay.h"
#define REPLAYED (rp_mode == RP_REPLAYED)
#else
#define REPLAYED 0
#define rp_read(address) 0
#define rp_sound(reg, value) ((void)0)
#define rp_held 0
#endif
static uint8_t read8_port_a()
'''),
    ('/* update the snd chips internal registers when VIA.ora/VIA.orb changes */\n',
     '/* update the snd chips internal registers when VIA.ora/VIA.orb changes */\n'
     'static int  sound_replayed(uint8_t reg, uint8_t value);   /* replay.h: 1, it has it */\n'),
    ('\t\tif (snd_select != 14)\n', '\t\tif (snd_select == 14) sound_replayed(snd_select, VIA.ora);\n\t\telse\n'),
    ('{ pace_sync(); if (!radios_take(snd_select, VIA.ora)) v_writePSG(snd_select, VIA.ora); }',
     'if (!sound_replayed(snd_select, VIA.ora)) { pace_sync(); if (!radios_take(snd_select, VIA.ora)) v_writePSG(snd_select, VIA.ora); }'),
    ('\t\tpace_sync();\n\t\tuint8_t directData = v_readPSG(snd_select);\n',
     '\t\tif (REPLAYED) return snd_select == 14 ? rp_held : 0;\n\t\tpace_sync();\n\t\tuint8_t directData = v_readPSG(snd_select);\n'),
    ('static uint8_t vx_read8(uint16_t address);\n', '''static int sound_replayed(uint8_t reg, uint8_t value)
{
#ifdef EXACT_WAIT_EMULATION
	enum { MIXER = 7, PORT_A_OUT = 0x40 };
	static uint8_t mixer;
	if (reg == MIXER) mixer = value;
	if (reg == 14) {                          /* what is written there drives the Imager's wheel */
		if (value && (mixer & PORT_A_OUT)) rp_lock(4);
		return 1;
	}
#endif
	if (!REPLAYED) return 0;
	if (!radios_take(reg, value)) rp_sound(reg, value);
	return 1;
}
static uint8_t vx_read8(uint16_t address);
'''),
    (READ.format(' ' * 18), '                  if (REPLAYED) data = rp_read(address);\n                  else {\n' + READ.format(' ' * 18) + '                  }\n'),
    ('              {\n' + READ.format(' ' * 16), '              {\n                if (REPLAYED) data = rp_read(address);\n                else {\n' + READ.format(' ' * 16) + '                }\n'),
    ('if ((address & 0xf) == 0xd && (data & 0x40) && t2_asked())', 'if (!REPLAYED && (address & 0xf) == 0xd && (data & 0x40) && t2_asked())'),
    ('\t\t  pace_sync();\n\t\t  vectrexButtonState = ~v_directReadButtons();\n',
     '\t\t  if (REPLAYED) vectrexButtonState = rp_held;\n\t\t  else {\n\t\t  pace_sync();\n\t\t  vectrexButtonState = ~v_directReadButtons();\n\t\t  }\n'),
    ('\tif (CPU.reg_pc == 0xf192) //0xF192) // WaitRecal \n\t{\n',
     '\tif (CPU.reg_pc == 0xf192) //0xF192) // WaitRecal \n\t{\n#ifdef EXACT_WAIT_EMULATION\n\t\trp_recal();\n#endif\n'),
    ('\t    pace_instruction(icycles);\n',
     '\t    rp_t += icycles;\n'
     '\t    if (rp_mode != RP_STRAIGHT)\n'
     '\t      for (int w = 0; w < viaAccessCounter; w++) rp_write(delayVia[w], delayData[w], rp_t - (viaAccessCounter - 1 - w));\n'
     '\t    for (int w = 0; w < viaAccessCounter; w++) if ((delayVia[w] & 15) == R_T2CH) rp_timer();\n'
     '\t    if (REPLAYED) rp_step(icycles);\n'
     '\t    else {\n'
     '\t    pace_instruction(icycles);\n'),
    ('\t      if (w == viaAccessCounter - 1) pace_edge();\n\t    }\n', '\t      if (w == viaAccessCounter - 1) pace_edge();\n\t    }\n\t    }\n'),
]
for old, new in EDITS:
    if src.count(old) != 1:
        sys.exit('replay.py: %r is %d times in %s, not once: look at what changed there' % (old.strip(), src.count(old), path))
    src = src.replace(old, new)
open(path, 'w').write(src)
