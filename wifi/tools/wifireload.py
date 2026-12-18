#!/usr/bin/env python3
"""wifireload.py <address> — tell the console to read the network monitor's image again from
the card (piZero2/netmon.bin, after a `wifipush.py --save` of a new one) and bring the network
back up with it. No power cycle. Waits until the console answers again."""
import socket, struct, subprocess, sys, time

if len(sys.argv) != 2:
    sys.exit(__doc__)
host = sys.argv[1]
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.settimeout(1)
for _ in range(3):
    s.sendto(b"VXL1" + struct.pack("<B3xII", 7, 0, 0), (host, 6809))
    time.sleep(0.1)
time.sleep(3)
t0 = time.time()
while time.time() - t0 < 60:
    s.sendto(b"VXL1" + struct.pack("<B3xII", 4, 0x06000000, 16), (host, 6809))      # PEEK the table's head
    try:
        d, _ = s.recvfrom(2048)
        if len(d) >= 32:
            magic, beat, state, done = struct.unpack("<4I", d[16:32])
            if state == 2:
                print("back up after %.0f s (magic %08x)" % (time.time() - t0 + 3, magic))
                sys.exit(0)
    except socket.timeout:
        pass
    time.sleep(1)
sys.exit("the console did not come back")
