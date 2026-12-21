#!/usr/bin/env python3
"""wifipush.py [--wrap] [--save PATH] <address> <image> — send a program image to a PiTrex running WiFi Load, and
start it; with --save, write it to PATH on the card instead (a program with netsvc only).

wifipush.py --reboot <address>: the whole board restarts (the monitor's watchdog), whatever
is running, a hung game included; it comes back in the menu.
wifipush.py --launch PATH <address>: the menu starts the image at PATH on the card (games/...),
as if it had been picked. Only the menu does it: a game answers that it could not. The protocol is in src/load.c. Go-back-N over UDP: a window of datagrams, the
console answers each with the offset it wants next.

--wrap puts tools/wifiwrap.bin (wrap.S: why is there) in front of the image. Needed for any
image but the loader itself while the card carries WiFi Load's first version."""
import socket, struct, sys, time, zlib

PORT, CHUNK, WINDOW, TIMEOUT, TRIES = 6809, 1024, 16, 0.25, 40
# a transfer under way waits this long for the console before giving up: the monitor restarts
# its WiFi side when the chip stops sending (netsvc.c, STALL_MS), and comes back to it
STALL_TRIES = 240
BEGIN, DATA, RUN, ACK, DONE = 1, 2, 3, 0x81, 0x83
STATUS = ["waiting", "receiving", "starting", "too big", "bad crc", "core 1 would not park"]

def packet(kind, a=0, b=0, payload=b""):
    return b"VXL1" + struct.pack("<B3xII", kind, a, b) + payload

def answer(sock, kinds):
    """the next answer of one of `kinds` as (kind, a, b), or None on timeout"""
    try:
        while True:
            d, _ = sock.recvfrom(64)
            if len(d) >= 16 and d[:4] == b"VXL1" and d[4] in kinds:
                return (d[4],) + struct.unpack("<II", d[8:16])
    except socket.timeout:
        return None

REBOOT, REBOOTING, LAUNCH, LAUNCHED = 8, 0x88, 9, 0x89

def command_only(args):
    """--reboot / --launch: no image goes; True if one of them was asked"""
    if "--reboot" not in args and "--launch" not in args:
        return False
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(1)
    if "--reboot" in args:
        args.remove("--reboot")
        to = (args[0], PORT)
        for _ in range(10):
            sock.sendto(packet(REBOOT), to)
            r = answer(sock, (REBOOTING,))
            if r:
                if r[1] == 1:
                    sys.exit("%s: this monitor has the reset turned off (it hung the board)" % args[0])
                print("%s: restarting" % args[0])
                return True
        sys.exit("no answer from %s to REBOOT" % args[0])
    i = args.index("--launch"); path = args[i + 1]; del args[i:i + 2]
    to = (args[0], PORT)
    asked = False
    for _ in range(60):
        try: sock.sendto(packet(LAUNCH, 0, 0, path.encode()), to)
        except OSError: time.sleep(1); continue
        r = answer(sock, (LAUNCHED,))
        if r is None:
            if asked:       # the menu took it and the game is starting: its network comes up again later
                print("%s: launching %s" % (args[0], path))
                return True
            continue
        asked = True
        if r[1] == 2 and r[2] == 0:
            sys.exit("%s: could not launch %s (not in the menu, or no such file)" % (args[0], path))
        if r[1] == 2 and r[2] == 2:
            # taken: a file that cannot be read brings the menu back within a second or two
            time.sleep(2)
            sock.sendto(packet(LAUNCH, 0, 0, path.encode()), to)
            r = answer(sock, (LAUNCHED,))
            if r and r[1] == 2 and r[2] == 0:
                sys.exit("%s: could not launch %s (no such file?)" % (args[0], path))
            print("%s: launching %s" % (args[0], path))
            return True
        time.sleep(0.5)
    sys.exit("no answer from %s to LAUNCH" % args[0])

def main():
    args = [a for a in sys.argv[1:] if a != "--wrap"]
    if command_only(args):
        return
    save = None
    if "--save" in args:
        i = args.index("--save"); save = args[i + 1]; del args[i:i + 2]
        # A path without "/" lands in games/ (uvm2_sd_pitrex.c, own_place), and the menu installs
        # packages only from the card's root: a .uvp sent that way is "verified" and never installed.
        if save.lower().endswith(".uvp") and not save.startswith("/"):
            print("warning: %s goes to games/%s, where the menu does not install packages; "
                  "use /%s for the card's root" % (save, save, save), file=sys.stderr)
    if len(args) != 2:
        sys.exit(__doc__)
    host, path = args
    image = open(path, "rb").read()
    if "--wrap" in sys.argv:
        import os
        stub = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "wifiwrap.bin"), "rb").read()
        image += b"\0" * (-len(image) % 4)
        assert stub[-4:] == b"\0\0\0\0"               # the length word, last in the stub
        image = stub[:-4] + struct.pack("<I", len(image)) + image
    crc = zlib.crc32(image) & 0xFFFFFFFF
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(TIMEOUT)
    to = (host, PORT)
    t0 = time.time()

    for _ in range(TRIES):
        sock.sendto(packet(BEGIN, len(image), crc), to)
        r = answer(sock, (ACK,))
        if r:
            break
    else:
        sys.exit("no answer from %s (is WiFi Load showing SEND AN IMAGE?)" % host)
    if r[2] not in (0, 1):
        sys.exit("refused: " + STATUS[r[2]])

    base, sent, stalls, resent = r[1], r[1], 0, 0
    while base < len(image):
        while sent < len(image) and sent < base + WINDOW * CHUNK:
            sock.sendto(packet(DATA, sent, 0, image[sent:sent + CHUNK]), to)
            sent += CHUNK
        r = answer(sock, (ACK,))
        if r is None:
            stalls += 1
            if stalls == TRIES:
                sys.stdout.write("\n(no answer: waiting for the console's WiFi to come back)\n"); sys.stdout.flush()
            if stalls > STALL_TRIES:
                sys.exit("\nlost the console at %d of %d" % (base, len(image)))
            sent = base; resent += 1
            continue
        if r[1] > base:
            base, stalls = r[1], 0
            sys.stdout.write("\r%d / %d" % (min(base, len(image)), len(image))); sys.stdout.flush()
        elif r[1] < base:
            base = sent = r[1]

    if save:
        # (the card writes and reads back the whole file before it answers: 28 MB took over a
        # minute, 2026-12-09; asked again every 3 s, for up to 6 minutes)
        sock.settimeout(3)
        for _ in range(120):
            try: sock.sendto(packet(6, 0, 0, save.encode()), to)
            except OSError: time.sleep(3); continue
            r = answer(sock, (0x86,))
            if r:
                break
        else:
            sys.exit("\nsent, but no answer to SAVE")
        good = r[1] == 1 and r[2] == crc
        print("\n%s -> card %s: %s (crc read back %08x, sent %08x)" % (path, save, "written and verified" if good else "FAILED", r[2], crc))
        sys.exit(0 if good else 1)
    for _ in range(TRIES):
        sock.sendto(packet(RUN), to)
        r = answer(sock, (DONE,))
        if r:
            break
    else:
        sys.exit("\nsent, but no answer to RUN")
    dt = time.time() - t0
    print("\n%s: %s (%d bytes, %.1f s, %d KB/s, %d resends, crc %08x)" %
          (path, STATUS[r[1]], len(image), dt, len(image) / 1024 / max(dt, 1e-3), resent, r[2]))
    sys.exit(0 if r[1] == 2 else 1)

main()
