"""lines_to_png.py — bench's line list as pictures, one per frame.

    python3 -I lines_to_png.py lines.txt out_prefix

The core's field is +-16384 (DAC_MAX / 2); a Vectrex's tube shows it taller than wide, which
is ignored here: the picture is the list, square. P lines (the BIOS's patterned drawing) are
drawn like L; T lines (strings, which the core hands over as text) as a small cross.
"""
import struct, sys, zlib

SIZE, HALF = 512, 16384

def png(path, pix):
    raw = b''.join(b'\x00' + bytes(pix[y * SIZE:(y + 1) * SIZE]) for y in range(SIZE))
    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', SIZE, SIZE, 8, 0, 0, 0, 0))
                           + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))

def to_px(x, y):
    return (x + HALF) * (SIZE - 1) // (2 * HALF), (HALF - y) * (SIZE - 1) // (2 * HALF)

def line(pix, x0, y0, x1, y1, v):
    n = max(abs(x1 - x0), abs(y1 - y0), 1)
    for i in range(n + 1):
        x, y = x0 + (x1 - x0) * i // n, y0 + (y1 - y0) * i // n
        if 0 <= x < SIZE and 0 <= y < SIZE:
            pix[y * SIZE + x] = max(pix[y * SIZE + x], v)

frames = {}
for row in open(sys.argv[1], encoding='latin-1'):
    f = row.split(None, 6)
    if not f:
        continue
    pix = frames.setdefault(int(f[1]), bytearray(SIZE * SIZE))
    if f[0] in 'LP':
        x0, y0 = to_px(int(f[2]), int(f[3])); x1, y1 = to_px(int(f[4]), int(f[5]))
        line(pix, x0, y0, x1, y1, 255 if int(f[6]) > 0 else 60)
    elif f[0] == 'T':
        x, y = to_px(int(f[2]) * 128, int(f[3]) * 128)
        line(pix, x - 4, y, x + 4, y, 160); line(pix, x, y - 4, x, y + 4, 160)
for n, pix in sorted(frames.items()):
    png('%s_%04d.png' % (sys.argv[2], n), pix)
    print('%s_%04d.png' % (sys.argv[2], n))
