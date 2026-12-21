#!/usr/bin/env python3
"""gen_audio.py - the music and effects of the Santa tracker, asked of ElevenLabs, and made into the
files the program plays (raw 16-bit mono at 16 kHz: santa.c's AUDIO_HZ).

    ELEVENLABS_API_KEY=... python3 tools/gen_audio.py ask        # the mp3s, into audio/generated/
    python3 tools/gen_audio.py make                              # audio/generated/*.mp3 -> build_audio/*.RAW

THE PROMPTS LIVE HERE. A file already in audio/generated/ is not asked for again (it costs
credits): delete it for a new one. The key comes from the environment only, never a file.
APIs: music POST /v1/music {prompt, music_length_ms, force_instrumental}; effects POST
/v1/sound-generation {text, duration_seconds, prompt_influence}. Both answer an mp3.
make needs ffmpeg. The .RAW files go to the card's gamedata/santa/ (santa.c, AUDIO_DIR).
"""
import json, os, subprocess, sys, urllib.request, urllib.error

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEN = os.path.join(HERE, "audio", "generated")
OUT = os.path.join(HERE, "build_audio")
MUSIC_URL = "https://api.elevenlabs.io/v1/music?output_format=mp3_44100_128"
SFX_URL = "https://api.elevenlabs.io/v1/sound-generation?output_format=mp3_44100_128"
HZ = 16000

# One style for both tracks. It is heard from a Vectrex's own speaker through 4 bits (or a
# Bluetooth speaker): a clean, mono-friendly mix, no long reverb, an original melody.
STYLE = ("Original cheerful Christmas music in the style of a 1980s arcade game: chiptune square "
         "leads, sleigh bells, glockenspiel and celesta sparkles, bouncy synth bass, light noise "
         "drums. An original melody, not an existing carol. Warm, magical and festive, made for "
         "families. Clean punchy mono-friendly mix, no long reverb, instrumental. ")

#   name -> (file, seconds, prompt after the style)
MUSIC = {
    "title":  ("MUSIC_TITLE", 60, "Seamless loop. Title-screen theme for a Santa tracker on a "
               "vector-display console: a bright, catchy fanfare that makes you want to press start, "
               "a bit of wonder as the sleigh takes off into the night."),
    "flight": ("MUSIC_FLIGHT", 90, "Seamless loop. Calm, gently flowing travelling music while "
               "Santa's sleigh flies around the globe at night: soft pulse, twinkling arpeggios, a "
               "warm melody, quiet enough to leave room for sound effects."),
}
#   name -> (file, seconds, prompt)
SFX = {
    "bells":   ("SFX_BELLS", 1.5, "A short, bright jingle of sleigh bells, a quick shake, clean, no music."),
    "takeoff": ("SFX_TAKEOFF", 3.0, "Magical sleigh takeoff: sleigh bells shaking and a rising sparkly "
                "whoosh with a glittering chime at the end, no voice."),
    "start":   ("SFX_START", 2.0, "A cheerful retro arcade game start jingle: a rising chiptune arpeggio "
                "with a sleigh-bell sparkle on the last note."),
}


def post(url, body, key):
    req = urllib.request.Request(url, data=json.dumps(body).encode(), method="POST",
                                 headers={"xi-api-key": key, "Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=600) as r:
            return r.read()
    except urllib.error.HTTPError as e:
        sys.exit("%s: HTTP %d %s" % (url, e.code, e.read()[:400]))


def ask():
    key = os.environ.get("ELEVENLABS_API_KEY")
    if not key:
        sys.exit("ELEVENLABS_API_KEY is not set")
    os.makedirs(GEN, exist_ok=True)
    for name, (f, secs, prompt) in MUSIC.items():
        path = os.path.join(GEN, f + ".mp3")
        if os.path.exists(path):
            continue
        print("music", name, flush=True)
        data = post(MUSIC_URL, {"prompt": STYLE + prompt, "music_length_ms": secs * 1000,
                                "force_instrumental": True}, key)
        open(path, "wb").write(data)
    for name, (f, secs, prompt) in SFX.items():
        path = os.path.join(GEN, f + ".mp3")
        if os.path.exists(path):
            continue
        print("sfx", name, flush=True)
        data = post(SFX_URL, {"text": prompt, "duration_seconds": secs, "prompt_influence": 0.5}, key)
        open(path, "wb").write(data)


def make():
    os.makedirs(OUT, exist_ok=True)
    for f, _, _ in list(MUSIC.values()) + list(SFX.values()):
        src = os.path.join(GEN, f + ".mp3")
        dst = os.path.join(OUT, f + ".RAW")
        # mono, 16 kHz, loudness evened out (the console's speaker has 4 bits: loud and even helps)
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", src, "-ac", "1", "-ar", str(HZ),
                        "-af", "loudnorm=I=-14:TP=-1.5", "-f", "s16le", dst], check=True)
        print(dst, os.path.getsize(dst))


if __name__ == "__main__":
    {"ask": ask, "make": make}[sys.argv[1]]()
