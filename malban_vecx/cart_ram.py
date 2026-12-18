#!/usr/bin/env python3
"""cart_ram.py VECX_C [OUT_C] -- the memory a cartridge brings with it, in a COPY of
vectrexBase/vecx.c (or from it to OUT_C). For our emulator (vecx/Makefile) and Malban's
(build.sh): the file is the same.

AnimAction's cartridge has 8 KB of ROM and 2 KB OF RAM AT $2000, where it keeps the drawings.
vx_write8 drops every write below $C000 (its ALLOW_ROM_WRITE, off, would let a program write
over its own ROM): AnimAction read back zeros, and after its title drew two thousand lines a
frame with nothing in them (2026-12-18).

The writes to those 2 KB are kept when the cartridge has nothing there: all zeros at the first
write. Any other has ROM there and stays as it was.

It refuses, and writes nothing, if vecx.c is not as expected.
"""
import sys

src = open(sys.argv[1]).read()
TOP = 'static void vx_write8(uint16_t address, uint8_t data)\n{\n'
AT = '#ifdef ALLOW_ROM_WRITE'
HELPER = '''/* THE CARTRIDGE'S OWN RAM (cart_ram.py says why). */
#define CART_RAM       0x2000u
#define CART_RAM_BYTES 0x0800u
static int cart_has_ram(void)
{
	static int known = -1;
	if (known < 0) {
		known = 1;
		for (unsigned i = 0; i < CART_RAM_BYTES; i++)
			if (cart[CART_RAM + i]) known = 0;
	}
	return known;
}
'''
CALL = '''	if (address - CART_RAM < CART_RAM_BYTES && address >= CART_RAM && cart_has_ram())
		cart[address+currentBank*32768*_used_bank_size] = data;
'''
for anchor in (TOP, AT):
    if src.count(anchor) != 1:
        sys.exit('cart_ram.py: %r is not once in %s: look at what changed there' % (anchor.strip(), sys.argv[1]))
src = src.replace(TOP, HELPER + TOP, 1).replace(AT, CALL + AT, 1)
open(sys.argv[-1], 'w').write(src)
