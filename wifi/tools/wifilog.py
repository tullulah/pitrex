#!/usr/bin/env python3
"""wifilog.py [seconds] — print what a PiTrex program says with netlog (UDP broadcast, port
6810). With a number it stops after that many seconds; without, at Ctrl-C."""
import socket, sys, time
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
try: s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEPORT, 1)
except (AttributeError, OSError): pass
s.bind(("", 6810))
end = time.time() + float(sys.argv[1]) if len(sys.argv) > 1 else None
t0 = time.time()
last, last_t = None, 0.0
try:
    while end is None or time.time() < end:
        s.settimeout(0.5 if end else None)
        try: d, a = s.recvfrom(2048)
        except socket.timeout: continue
        if d == last and time.time() - last_t < 1.0: continue     # the same broadcast, by a second interface
        last, last_t = d, time.time()
        for line in d.decode("latin-1").splitlines():
            print("%7.2f %s" % (time.time() - t0, line), flush=True)
except KeyboardInterrupt:
    pass
