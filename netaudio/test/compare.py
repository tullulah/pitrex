#!/usr/bin/env python3
"""compare.py <recording> <out.raw> — what the radio gave the jack, against ffmpeg's decoding
of the same recording (its HTTP headers and ICY titles taken out here, independently of
stream.c), brought to the same 32 kHz. They are aligned by correlation and the difference is
said as a signal-to-noise ratio; the two decoders and the two resamplers differ, so it is not
expected to be exact (the resampler alone is checked with tones: host tones).

WHAT IT CATCHES is a byte lost or put in the wrong place anywhere in the stream: the offset
between the two is found once, and then must be the SAME in every window of a second to the
end (a lost MP3 frame moves it by 836 samples, a drift of the rate by a few), with every
window like ffmpeg's. Alignment is to whole samples, which alone limits the ratio at the half
sample the filter is off by, most where the music is brightest (a window of cymbals came out at
14 dB, and at 38 aligned to a fraction): the bar is the MEDIAN window's, 15."""
import array, os, re, subprocess, sys, tempfile

RATE = 32000

def body(cap):
    data = open(cap, 'rb').read()
    end = data.index(b'\r\n\r\n') + 4
    m = re.search(rb'icy-metaint:\s*(\d+)', data[:end], re.I)
    metaint, rest, out = int(m.group(1)) if m else 0, data[end:], bytearray()
    if not metaint:
        return bytes(rest)
    i = 0
    while i < len(rest):
        out += rest[i:i + metaint]; i += metaint
        if i >= len(rest): break
        i += 1 + rest[i] * 16
    return bytes(out)

def snr_at(la, lb, start, k, n):
    sig = err = 0.0
    for i in range(start, start + n):
        x, y = la[i], lb[i + k]
        sig += x * x; err += (x - y) ** 2
    return 10 * math.log10(sig / err) if err else 99.0

def main():
    cap, raw = sys.argv[1], sys.argv[2]
    with tempfile.TemporaryDirectory() as d:
        mp3 = os.path.join(d, 'body.mp3'); ref = os.path.join(d, 'ref.raw')
        open(mp3, 'wb').write(body(cap))
        subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-i', mp3, '-ar', str(RATE), '-ac', '2',
                        '-f', 's16le', ref], check=True)
        a = array.array('h', open(ref, 'rb').read()); b = array.array('h', open(raw, 'rb').read())
    la, lb = a[0::2], b[0::2]
    win = 4000
    first = RATE
    lag = max(range(-2000, 2001), key=lambda k: sum(la[i] * lb[i + k] for i in range(first, first + win, 2)))
    end = min(len(la), len(lb) - abs(lag)) - RATE // 2
    snrs, moved = [], []
    for start in range(first, end - win, RATE):
        k = max(range(lag - 3, lag + 4), key=lambda k: sum(la[i] * lb[i + k] for i in range(start, start + win, 2)))
        if k != lag: moved.append((start // RATE, k - lag))
        snrs.append(snr_at(la, lb, start, k, win))
    windows, median = len(snrs), sorted(snrs)[len(snrs) // 2] if snrs else 0
    ok = windows >= 5 and not moved and median > 15
    print('compare: %d windows of %d s against ffmpeg, offset %d samples%s, median %.1f dB (the worst %.1f)  %s'
          % (windows, (end - first) // RATE, lag, ', MOVED at ' + str(moved) if moved else ' in all', median, min(snrs) if snrs else 0, '' if ok else 'BAD'))
    sys.exit(0 if ok else 1)

import math
main()
