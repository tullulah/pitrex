#!/usr/bin/env python3
"""The jingle a Bluetooth audio device plays as it connects (bt.c), from ElevenLabs.

    ELEVENLABS_API_KEY=... python3 tools/gen_jingle.py fetch [n]   # n candidates into assets/
    python3 tools/gen_jingle.py use assets/connect_2.mp3            # that one into jingle.c

API: POST https://api.elevenlabs.io/v1/sound-generation, header xi-api-key, JSON body
{text, duration_seconds, prompt_influence}; the answer is the mp3. `use` needs ffmpeg:
the sound becomes mono at JINGLE_HZ, its loudness brought to PEAK_DB with short fades, and
is written as a C array (jingle.c) so that building the monitor needs neither.
"""
import json, os, subprocess, sys, urllib.request, urllib.error

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
URL = "https://api.elevenlabs.io/v1/sound-generation?output_format=mp3_44100_128"
PROMPT = ("A short, soft and gentle connection chime: two or three warm rounded notes rising, "
          "like a mellow marimba or soft electric piano with a little reverb tail; calm, "
          "pleasant, quiet, not beepy, no harsh square waves, no voice")
SECONDS = 1.8
JINGLE_HZ = 22050           # bt.c sends 44100: each sample of this is two, a line between them
PEAK_DB = -12.0             # (the old notes were a triangle at -15 dB peak: this is a softer sound)
FADE_IN, FADE_OUT = 0.01, 0.35


def fetch(n):
    key = os.environ.get("ELEVENLABS_API_KEY", "")
    if not key:
        sys.exit("ELEVENLABS_API_KEY is not set")
    for i in range(1, n + 1):
        body = json.dumps({"text": PROMPT, "duration_seconds": SECONDS, "prompt_influence": 0.6}).encode()
        req = urllib.request.Request(URL, data=body, method="POST", headers={
            "xi-api-key": key, "Content-Type": "application/json", "Accept": "audio/mpeg"})
        try:
            with urllib.request.urlopen(req, timeout=120) as r:
                data = r.read()
        except urllib.error.HTTPError as e:
            sys.exit(f"ElevenLabs said {e.code}: {e.read()[:300]!r}")
        out = os.path.join(ROOT, "assets", f"connect_{i}.mp3")
        open(out, "wb").write(data)
        print(f"{out}: {len(data)} bytes")


def use(mp3):
    # peak of the plain decode, to bring it to PEAK_DB
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", mp3, "-ac", "1", "-ar", str(JINGLE_HZ), "-f", "s16le", "-"],
                         check=True, capture_output=True).stdout
    import array
    a = array.array("h"); a.frombytes(raw)
    peak = max(1, max(abs(x) for x in a))
    gain = (32767 * 10 ** (PEAK_DB / 20)) / peak
    dur = len(a) / JINGLE_HZ
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", mp3, "-ac", "1", "-ar", str(JINGLE_HZ), "-af",
                          f"volume={gain:.4f},afade=t=in:d={FADE_IN},afade=t=out:st={max(0, dur - FADE_OUT):.3f}:d={FADE_OUT}",
                          "-f", "s16le", "-"], check=True, capture_output=True).stdout
    a = array.array("h"); a.frombytes(raw)
    while len(a) > 1 and abs(a[-1]) < 16: a.pop()            # (the silence at its end is not kept)
    lines = ["/* jingle.c — written by tools/gen_jingle.py from %s: do not edit. */" % os.path.basename(mp3),
             "#include <stdint.h>",
             "const uint32_t jingle_hz = %d, jingle_n = %d;" % (JINGLE_HZ, len(a)),
             "const int16_t jingle[] = {"]
    for i in range(0, len(a), 16):
        lines.append("    " + ",".join(str(x) for x in a[i:i + 16]) + ",")
    lines.append("};")
    open(os.path.join(ROOT, "jingle.c"), "w").write("\n".join(lines) + "\n")
    print(f"jingle.c: {len(a)} samples, {len(a) / JINGLE_HZ:.2f} s, gain {gain:.2f}")


if __name__ == "__main__":
    if len(sys.argv) >= 2 and sys.argv[1] == "fetch":
        fetch(int(sys.argv[2]) if len(sys.argv) > 2 else 3)
    elif len(sys.argv) == 3 and sys.argv[1] == "use":
        use(sys.argv[2])
    else:
        sys.exit(__doc__)
