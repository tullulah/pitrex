#!/usr/bin/env python3
"""menu_tune.py — the menu's music, written for this project: the score below, turned into a
YM5 file (one set of the PSG's registers for each 1/50 s) that the menu plays.

    python3 music/menu_tune.py OUT.ym [OUT.wav]

The .wav is for hearing it without a console: the chip's three squares and its noise, plain.
Three voices: A the melody, B the chords as arpeggios, C the bass, which lends its voice to
the drums for their first frames.
"""
import struct
import sys

CLOCK = 1500000          # the Vectrex's PSG clock: the menu then plays the periods as they are
RATE = 50                # register frames a second
STEP = 6                 # frames in a sixteenth: 125 beats a minute
BAR = 16                 # sixteenths
NAMES = {n: i for i, n in enumerate(['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'Bb', 'B'])}

# The melody: note and length in sixteenths, a bar a line; "-" is a rest.
TUNE_A = """
D5 4  A4 2  D5 2  F5 4  E5 2  D5 2
F5 6  D5 2  Bb4 4 C5 2  D5 2
C5 4  A4 2  C5 2  F5 4  G5 2  A5 2
G5 6  E5 2  C5 8
A5 4  F5 2  D5 2  A5 2  G5 2  F5 2  E5 2
F5 4  D5 2  F5 2  Bb5 4 A5 2  G5 2
G5 4  Bb5 2 G5 2  D5 4  E5 2  F5 2
E5 6  C#5 2 A4 4  - 4
"""
TUNE_B = """
D5 3  F5 3  Bb5 6 A5 2  F5 2
E5 3  G5 3  C6 6  Bb5 2 G5 2
A5 6  E5 2  C5 4  E5 4
F5 3  E5 3  D5 6  - 4
Bb4 3 D5 3  G5 6  F5 2  D5 2
F5 4  G5 4  A5 4  Bb5 4
A5 12 G5 2  E5 2
C#5 4 E5 4  A5 4  - 4
"""
CHORDS = {'Dm': 'D4 F4 A4', 'Bb': 'D4 F4 Bb4', 'F': 'C4 F4 A4', 'C': 'C4 E4 G4', 'Gm': 'D4 G4 Bb4',
          'A': 'C#4 E4 A4', 'Am': 'C4 E4 A4'}
BASS = {'Dm': 'D2', 'Bb': 'Bb1', 'F': 'F2', 'C': 'C2', 'Gm': 'G2', 'A': 'A1', 'Am': 'A1'}
HARMONY_A = 'Dm Bb F C Dm Bb Gm A'.split()
HARMONY_B = 'Bb C Am Dm Gm Bb A A'.split()
#            (melody, harmony, arpeggio: a note each sixteenth / each two frames, drums)
SECTIONS = [(None, ['Dm', 'Bb', 'Gm', 'A'], 'slow', False),     # the way in, played once
            (TUNE_A, HARMONY_A, 'slow', True), (TUNE_A, HARMONY_A, 'fast', True),
            (TUNE_B, HARMONY_B, 'slow', True)]
LOOP_SECTION = 1

BASS_STEPS = [0, None, 0, None, None, 0, 12, None, 0, None, 0, None, None, 12, 0, 7]
KICK, SNARE, HAT = (0, 8), (4, 12), (2, 6, 10, 14)


def note(name):
    return NAMES[name[:-1]] + 12 * int(name[-1])


def period(semitone):
    hz = 440.0 * 2 ** ((semitone - note('A4')) / 12.0)
    p = int(round(CLOCK / 16.0 / hz))
    assert 0 < p < 4096, (semitone, p)
    return p


def melody_frames(tune, bars):
    """for each frame: (semitone, frames since it began, frames left) or None"""
    out = []
    if tune is None:
        return [None] * (bars * BAR * STEP)
    for line in tune.strip().splitlines():
        words = line.split()
        assert sum(int(n) for n in words[1::2]) == BAR, line
        for name, n in zip(words[::2], words[1::2]):
            n = int(n) * STEP
            out += [None if name == '-' else (note(name), f, n - f) for f in range(n)]
    assert len(out) == bars * BAR * STEP
    return out


def section(tune, harmony, arpeggio, drums):
    frames = []
    melody = melody_frames(tune, len(harmony))
    for i, sung in enumerate(melody):
        step, f = divmod(i, STEP)
        chord = harmony[step // BAR]
        s = step % BAR
        tone, noise, vol, noise_period = [1, 1, 1], [0, 0, 0], [0, 0, 0], 0

        # A: struck, then held; a vibrato once it has been held a while; let go at the end
        if sung:
            semitone, age, left = sung
            wave = [0, 1, 2, 1, 0, -1, -2, -1][age % 8] if age > 14 else 0
            tone[0] = period(semitone) + wave
            vol[0] = max(10, 13 - age // 3) if left > 2 else 6

        # B: the chord, an octave up in the odd halves of the bar
        notes = [note(n) for n in CHORDS[chord].split()]
        if arpeggio == 'slow':
            pattern = notes + [notes[0] + 12, notes[2], notes[1]]
            tone[1] = period(pattern[step % len(pattern)] + (12 if tune is None else 0))
            vol[1] = max(4, 9 - f)
        else:
            tone[1] = period(notes[(i // 2) % 3])
            vol[1] = 8 if s % 4 < 2 else 6

        # C: the bass, under the drums
        last = max(k for k in range(s + 1) if BASS_STEPS[k] is not None)
        age = (s - last) * STEP + f
        tone[2] = period(note(BASS[chord]) + 12 + BASS_STEPS[last])
        vol[2] = max(7, 12 - age // 2)
        if drums:
            if s in KICK and f < 3:
                tone[2], vol[2] = [500, 900, 1500][f], 15 - f
            elif s in SNARE and f < 4:
                noise[2], noise_period, vol[2] = 1, 9 + f, 13 - 2 * f
            elif s in HAT and f < 1:
                noise[2], noise_period, vol[2] = 1, 2, 9

        mixer = sum((0 if vol[v] else 1) << v for v in range(3)) | sum((1 - noise[v]) << (v + 3) for v in range(3))
        regs = [tone[0] & 255, tone[0] >> 8, tone[1] & 255, tone[1] >> 8, tone[2] & 255, tone[2] >> 8,
                noise_period, mixer, vol[0], vol[1], vol[2], 0, 0, 0xFF, 0, 0]
        frames.append(regs)
    return frames


def wav(path, frames):
    import wave
    hz = 44100
    level = [0.0] + [2 ** ((v - 15) / 2.0) for v in range(1, 16)]
    phase, noise_phase, lfsr, data = [0.0] * 3, 0.0, 1, bytearray()
    for r in frames:
        step = [CLOCK / 16.0 / max(1, r[2 * v] | r[2 * v + 1] << 8) / hz for v in range(3)]
        noise_step = CLOCK / 16.0 / max(1, r[6]) / hz
        for _ in range(hz // RATE):
            noise_phase += noise_step
            while noise_phase >= 1:
                noise_phase -= 1
                lfsr = lfsr >> 1 | ((lfsr ^ lfsr >> 3) & 1) << 16
            x = 0.0
            for v in range(3):
                phase[v] = (phase[v] + step[v]) % 1.0
                up = (phase[v] < 0.5 or r[7] >> v & 1) and (lfsr & 1 or r[7] >> (v + 3) & 1)
                x += level[r[8 + v]] * (1 if up else -1)
            data += struct.pack('<h', int(x / 3 * 30000))
    with wave.open(path, 'wb') as w:
        w.setnchannels(1), w.setsampwidth(2), w.setframerate(hz), w.writeframes(bytes(data))


def main():
    parts = [section(*s) for s in SECTIONS]
    frames = [f for p in parts for f in p]
    loop = sum(len(p) for p in parts[:LOOP_SECTION])
    head = b'YM5!LeOnArD!' + struct.pack('>IIHIHIH', len(frames), 1, 0, CLOCK, RATE, loop, 0)
    head += b'PiTrex menu\0' + b'The PiTrex card project\0' + b'MIT licence\0'
    body = bytes(f[r] for r in range(16) for f in frames)          # attribute 1: register by register
    open(sys.argv[1], 'wb').write(head + body + b'End!')
    if len(sys.argv) > 2:
        wav(sys.argv[2], frames)
    print('%s: %.1f s, then again from %.1f s' % (sys.argv[1], len(frames) / RATE, loop / RATE))


main()
