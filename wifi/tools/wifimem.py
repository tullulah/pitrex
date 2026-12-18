#!/usr/bin/env python3
"""wifimem.py <address> <elf> <symbol>[+offset|[index]] [value] — read, or with a value write, a 32-bit
variable of the program running on the PiTrex (src/load.c's PEEK and POKE). The address of
the symbol comes from the ELF that was sent: an ELF of another build names another place."""
import socket, struct, subprocess, sys
if len(sys.argv) not in (4, 5): sys.exit(__doc__)
host, elf, sym = sys.argv[1:4]
# sym+8 is 8 bytes in; sym[2] the third 32-bit element of an array
off = 0
if "[" in sym and sym.endswith("]"):
    sym, i = sym[:-1].split("[", 1); off = 4 * int(i, 0)
elif "+" in sym:
    sym, o = sym.split("+", 1); off = int(o, 0)
nm = subprocess.run(["/opt/arm-toolchain/bin/arm-none-eabi-nm", elf], capture_output=True, text=True).stdout
at = [int(l.split()[0], 16) for l in nm.splitlines() if l.split()[-1] == sym and len(l.split()) == 3]
if len(at) != 1: sys.exit("%s: %d symbols named %s" % (elf, len(at), sym))
at = [at[0] + off]
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.settimeout(1)
def ask(kind, a, b=0, payload=b""):
    for _ in range(5):
        s.sendto(b"VXL1" + struct.pack("<B3xII", kind, a, b) + payload, (host, 6809))
        try:
            d, _ = s.recvfrom(2048)
            if d[:4] == b"VXL1" and d[4] == kind + 0x80: return d[16:]
        except socket.timeout: pass
    sys.exit("no answer from " + host)
old = struct.unpack("<i", ask(4, at[0], 4))[0]
if len(sys.argv) == 5:
    ask(5, at[0], 0, struct.pack("<i", int(sys.argv[4], 0)))
    print("%s at %08x: %d -> %d" % (sym, at[0], old, struct.unpack("<i", ask(4, at[0], 4))[0]))
else:
    print("%s at %08x = %d" % (sym, at[0], old))
