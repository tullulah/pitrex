#!/usr/bin/env python3
"""recording.py — a recording as the menu's music: menu.pcm, for the card's top (or card-extra/).

    python3 music/recording.py IN OUT.pcm [--from S] [--to S] [--fade S]

IN is anything ffmpeg reads. The menu plays it in a loop, from --from to --to (whole bars make
it go round without a stumble), the last --fade seconds going down to nothing. The file is one
channel of 4-bit IMA ADPCM at 22050 Hz, as the SDK's jukebox has it:
    "RJMU" | u32 samples | u32 hz | u32 0 | i16 0 | u8 0 | u8 1 | to 32 bytes | the data
"""
import argparse
import array
import struct
import subprocess

RATE, PEAK = 22050, 0.89
STEP = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107,
        118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
        1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
        6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767]
INDEX = [-1, -1, -1, -1, 2, 4, 6, 8]


def adpcm(samples):
    pred, index, codes = 0, 0, []
    for x in samples:
        st, d, code = STEP[index], x - pred, 0
        if d < 0:
            code, d = 8, -d
        for bit, part in ((4, st), (2, st >> 1), (1, st >> 2)):
            if d >= part:
                code |= bit
                d -= part
        diff = (st >> 3) + (st if code & 4 else 0) + (st >> 1 if code & 2 else 0) + (st >> 2 if code & 1 else 0)
        pred = max(-32768, min(32767, pred - diff if code & 8 else pred + diff))
        index = max(0, min(88, index + INDEX[code & 7]))
        codes.append(code)
    codes += [0] * (len(codes) & 1)
    return bytes(codes[i] | codes[i + 1] << 4 for i in range(0, len(codes), 2))


a = argparse.ArgumentParser()
a.add_argument('input'), a.add_argument('output')
a.add_argument('--from', dest='start', type=float, default=0), a.add_argument('--to', dest='end', type=float)
a.add_argument('--fade', type=float, default=0.03)
a = a.parse_args()
s = array.array('h', subprocess.run(['ffmpeg', '-v', 'error', '-i', a.input, '-ac', '1', '-ar', str(RATE), '-f', 's16le', '-'],
                                    check=True, capture_output=True).stdout)
s = s[int(a.start * RATE):int(a.end * RATE) if a.end else None]
top, fade = max(map(abs, s)), max(1, int(a.fade * RATE))
s = [int(x * PEAK * 32767 / top * min(1, (len(s) - i) / fade)) for i, x in enumerate(s)]
head = b'RJMU' + struct.pack('<IIIhBB', len(s), RATE, 0, 0, 0, 1)
open(a.output, 'wb').write(head.ljust(32, b'\0') + adpcm(s))
print('%s: %.2f s' % (a.output, len(s) / RATE))
