#!/usr/bin/env python3
"""wifilist.py <address> <elf> [out.txt] -- the last whole frame's command list from the program running
on the PiTrex, decoded: one line per bus write, register, value and the gap after it (cycles), with
the running cycle count. Read through load.c's PEEK, 1024 bytes at a time, from s_cmds and s_len
(uvm2_draw.c's dual-core buffers: UVM2_SLOT(frame) = frame % 2). A frame keeps being redrawn while
this reads, so the slot is read twice and must come back the same."""
import socket, struct, subprocess, sys
host, elf = sys.argv[1:3]
nm = subprocess.run(["/opt/arm-toolchain/bin/arm-none-eabi-nm", "-S", elf], capture_output=True, text=True).stdout
sym = {}
for l in nm.splitlines():
    p = l.split()
    if len(p) == 4: sym[p[3]] = (int(p[0], 16), int(p[1], 16))
    elif len(p) == 3: sym.setdefault(p[2], (int(p[0], 16), 0))
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.settimeout(1)
def peek(a, n):
    out = b""
    while n > 0:
        k = min(n, 1024)
        for _ in range(5):
            s.sendto(b"VXL1" + struct.pack("<B3xII", 4, a, k), (host, 6809))
            try:
                d, _ = s.recvfrom(2048)
                if d[:4] == b"VXL1" and d[4] == 0x84: break
            except socket.timeout: d = None
        else: sys.exit("no answer from " + host)
        out += d[16:16 + k]; a += k; n -= k
    return out
REG = ["ORB", "ORA", "DDRB", "DDRA", "T1CL", "T1CH", "T1LL", "T1LH", "T2CL", "T2CH", "SR", "ACR", "PCR", "IFR", "IER", "ORA_NH"]
cmds_at, cmds_size = sym["s_cmds"]; per = cmds_size // 2
frame = struct.unpack("<I", peek(sym["s_frame_no"][0], 4))[0] - 1
slot = frame % 2
n = struct.unpack("<I", peek(sym["s_len"][0] + 4 * slot, 4))[0]
a = peek(cmds_at + slot * per, 3 * n); b = peek(cmds_at + slot * per, 3 * n)
if a != b: print("(the slot changed while it was read: run again)", file=sys.stderr)
lines, t = [], 0
for i in range(n):
    v = a[3 * i] | a[3 * i + 1] << 8 | a[3 * i + 2] << 16
    reg, data, gap = (v >> 8) & 0xF, v & 0xFF, v >> 12
    lines.append(f"{i:5d} t={t:6d}  {REG[reg]:5s} {data:02X}  gap {gap}")
    t += gap + 1
out = "\n".join(lines)
if len(sys.argv) > 3: open(sys.argv[3], "w").write(out + "\n"); print(f"{n} commands, frame {frame} -> {sys.argv[3]}")
else: print(out)
