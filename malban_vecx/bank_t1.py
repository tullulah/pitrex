#!/usr/bin/env python3
"""bank_t1.py E6522_C -- Vectorblade's banks, in a COPY of vectrexBase/e6522.c.

A 256 KB cartridge (Vectorblade) picks its bank with the VIA's interrupt line: bank 0 while it
is asserted. checkBank() takes the line from the emulated VIA's IFR. In DIRECT_EMULATION the
timers run on the console's own VIA and the emulated IFR is given only T2's flag from it, never
T1's. Vectorblade enables both T1 and the shift register (IER $44) and keeps bank 0 with T1's
flag while it draws; a write to the shift register clears that flag's emulated twin, the line
dropped, bank 2 came in under the running code, and it executed data a few seconds after the
title (logged on a Zero 2, 2026-12-20: "BANK 0->2 pc=6288 ifr=00 ier=44", then unknown op codes).
Later, with CB1 enabled too (IER $4C, the title over), the same with CB1's flag: the flags the
emulation does not keep (all but T2, which a read of IFR already copies: $5F) are all taken from the console.
So when the emulated line would drop with one of those interrupts enabled and bank 0's half selected, T1's
flag is read from the console's VIA (a read of IFR clears nothing): only then, since a read on
every call (checkBank runs on every VIA access) slowed the emulation enough to shake the text.

And the other way: to go from bank 2 to bank 1 the game ($0049 in every bank) enables T1's
interrupt and starts T1 at 1, so the line RISES with T1's flag; without it the game ran on in bank 3
and executed a table at $9702 (traced on a Zero 1, 2026-12-20). So the flags are read whenever the
line is not asserted and one of them is enabled, whichever the bank.

It refuses, and writes nothing, if e6522.c is not as expected.
"""
import sys

p = sys.argv[1]
s = open(p).read()
a = '''  int ob = currentBank;
  
  if (VIA.ifr & 0x80)'''
if s.count(a) != 1:
    sys.exit('bank_t1.py: checkBank() is not as expected in %s: look at what changed there' % p)
s = s.replace(a, '''  int ob = currentBank;

  /* T1, the shift register and CA1, CA2, CB1, CB2 are the console's VIA's: their flags from there
   * (bank_t1.py says why), whenever the line is not asserted with one of them enabled (a read
   * of the bus on every instruction would slow the emulation enough to shake the text) */
  if ((VIA.ier & 0x5f) && !(VIA.ifr & 0x80))
  {
    const uint8_t live = V_GET(0xd00d) & VIA.ier & 0x5f;
    if (live) VIA.ifr |= live | 0x80;
  }
  
  if (VIA.ifr & 0x80)''')
open(p, 'w').write(s)
