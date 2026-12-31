"""Makes the sounds and the music of the game: chip sounds of one voice, loops of three.

    python3 make_audio.py        needs ffmpeg for the .ogg files of the music
"""
import json
import math
import os
import random
import struct
import subprocess
import wave

RATE = 44100
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "assets", "audio")


# ── Voices ───────────────────────────────────────────────────────────────────

def square(phase, width=0.5):
    return 1.0 if phase % 1.0 < width else -1.0


def triangle(phase):
    return 4.0 * abs(phase % 1.0 - 0.5) - 1.0


def slide(start, end, seconds, voice=square, volume=0.5, fade=1.5):
    """A tone that moves from one pitch to another and fades out."""
    out, phase, n = [], 0.0, int(seconds * RATE)
    for i in range(n):
        part = i / n
        phase += start * (end / start) ** part / RATE
        out.append(voice(phase) * volume * (1.0 - part) ** fade * min(1.0, i / 60))
    return out


def noise(seconds, dark, volume=0.5, fade=2.0, seed=1):
    """A burst of noise; @p dark is how many samples each value lasts."""
    rng, out, n, value = random.Random(seed), [], int(seconds * RATE), 0.0
    for i in range(n):
        if i % dark == 0:
            value = rng.uniform(-1, 1)
        out.append(value * volume * (1.0 - i / n) ** fade)
    return out


def rest(seconds):
    return [0.0] * int(seconds * RATE)


def mix(*parts):
    out = [0.0] * max(len(p) for p in parts)
    for part in parts:
        for i, value in enumerate(part):
            out[i] += value
    return out


def notes(pitches, seconds, voice=square, volume=0.4):
    return [v for p in pitches for v in slide(p, p, seconds, voice, volume, 0.8)]


SFX = {
    "jump": (lambda: slide(260, 620, 0.16, volume=0.3), "The hero jumps."),
    "land": (lambda: noise(0.07, 30, 0.35), "The hero lands."),
    "coin": (lambda: slide(988, 988, 0.05, volume=0.3, fade=0.3) + slide(1319, 1319, 0.16, volume=0.3), "A coin or gem."),
    "star": (lambda: notes([1047, 1319, 1568, 2093], 0.08, volume=0.3), "A star is found."),
    "stomp": (lambda: mix(slide(420, 90, 0.16, volume=0.4), noise(0.1, 12, 0.3)), "An enemy is stomped."),
    "hurt": (lambda: slide(300, 80, 0.4, volume=0.4), "The hero is hurt."),
    "checkpoint": (lambda: notes([659, 784, 1047], 0.1, triangle, 0.6), "A checkpoint is reached."),
    "goal": (lambda: notes([523, 659, 784], 0.12) + notes([1047], 0.2) + notes([784], 0.12) + notes([1047], 0.5), "The level is done."),
    "over": (lambda: notes([392, 349, 311], 0.22, triangle, 0.6) + notes([262], 0.6, triangle, 0.6), "Game over."),
    "spring": (lambda: slide(180, 900, 0.28, triangle, 0.7), "A spring throws the hero up."),
    "box_hit": (lambda: noise(0.06, 14, 0.5), "A box is hit and holds."),
    "box_break": (lambda: mix(noise(0.22, 9, 0.5), slide(220, 70, 0.15, volume=0.2)), "A box or a plank breaks."),
    "cannon": (lambda: mix(noise(0.35, 40, 0.6), slide(140, 40, 0.3, triangle, 0.6)), "The cannon fires."),
    "slam": (lambda: mix(noise(0.25, 60, 0.6), slide(90, 35, 0.25, triangle, 0.7)), "The crusher meets the ground."),
    "charge": (lambda: slide(160, 420, 0.25, volume=0.25), "The dynamite rushes, the frog licks."),
    "click": (lambda: slide(700, 500, 0.05, volume=0.3), "A button is pressed."),
    "hover": (lambda: slide(900, 900, 0.025, volume=0.15), "A button is chosen."),
}

# ── Music ────────────────────────────────────────────────────────────────────
# A song is a list of bars: (root of the chord, minor?, melody of eight notes in steps of the scale).
SCALE = [0, 2, 4, 5, 7, 9, 11]
SONGS = {
    "menu": (96, 57, "Calm loop of the menu.", [
        (0, 0, "4.2.0.2."), (9, 1, "5.4.2..."), (5, 0, "3.5.7.5."), (7, 0, "4...1.2."),
        (0, 0, "4.2.0.2."), (9, 1, "7.5.4.2."), (5, 0, "3.2.1.3."), (7, 0, "1......."),
        (5, 0, "5.7.9.7."), (0, 0, "4.7.4..."), (5, 0, "5.3.1.3."), (7, 0, "4.3.2.1.")]),
    "meadow": (138, 60, "Lively loop of the meadow levels.", [
        (0, 0, "4.45.4.2"), (0, 0, "0.2.4..."), (5, 0, "5.57.5.3"), (0, 0, "4.2.0..."),
        (0, 0, "4.45.4.2"), (9, 1, "7.5.4.2."), (5, 0, "3.5.4.2."), (7, 0, "1.2.1..."),
        (5, 0, "7.75.7.9"), (0, 0, "7.4.2.4."), (5, 0, "5.3.5.7."), (7, 0, "8.7.6.4."),
        (0, 0, "4.45.4.2"), (9, 1, "0.2.4.7."), (5, 0, "5.3.1.3."), (7, 0, "4.1.0...")]),
    "factory": (126, 57, "Driving loop of the factory levels, in minor.", [
        (9, 1, "5..5..7."), (9, 1, "5.4.2..."), (5, 0, "3..3..5."), (7, 0, "4.2.1..."),
        (9, 1, "5..5..7."), (9, 1, "9.7.5..."), (5, 0, "7.5.3.5."), (4, 1, "2...4..."),
        (2, 1, "8..8.7.5"), (9, 1, "7.5.4.5."), (5, 0, "3.5.7.5."), (4, 1, "6.4.2.4.")]),
}


def pitch(key):
    return 440.0 * 2 ** ((key - 69) / 12)


def song(tempo, base, bars):
    step = 60 / tempo / 2
    size = int(step * RATE)
    out = [0.0] * (size * 8 * len(bars))

    def put(at, tone):
        for i, value in enumerate(tone):
            out[(at + i) % len(out)] += value           # the end rings into the beginning
    for b, (root, minor, melody) in enumerate(bars):
        start = b * 8 * size
        third = 3 if minor else 4
        for s in range(8):
            at = start + s * size
            put(at, slide(pitch(base - 24 + root + (12 if s % 4 == 2 else 0)), pitch(base - 24 + root + (12 if s % 4 == 2 else 0)),
                          step * 0.9, triangle, 0.30, 0.5) if s % 2 == 0 else [])
            put(at, slide(pitch(base + root % 12 + (0, third, 7, third)[s % 4]), pitch(base + root % 12 + (0, third, 7, third)[s % 4]),
                          step * 0.6, lambda p: square(p, 0.25), 0.05, 1.0))
            put(at, noise(0.03 if s % 4 else 0.06, 3 if s % 4 else 20, 0.05 if s % 4 else 0.14, seed=s))
            if melody[s] != ".":
                n = int(melody[s])
                long = 1 + next((i for i, m in enumerate(melody[s + 1:]) if m != "."), len(melody) - s - 1)
                key = base + 12 + SCALE[n % 7] + 12 * (n // 7)
                put(at, slide(pitch(key), pitch(key), step * long * 0.95, square, 0.12, 0.7))
    return out


# ── Files ────────────────────────────────────────────────────────────────────

def write_wav(path, samples):
    top = max(0.5, max(abs(v) for v in samples) / 0.5)      # peaks at -6 dB at most
    with wave.open(path, "wb") as f:
        f.setnchannels(1)
        f.setsampwidth(2)
        f.setframerate(RATE)
        f.writeframes(b"".join(struct.pack("<h", int(32767 * v / max(1.0, top))) for v in samples))


def describe(folder, name, file, text):
    with open(os.path.join(folder, name + ".meta"), "w") as f:
        f.write('{"toolchain": "copy", "sources": [{"role": "file", "path": "%s"}]}\n' % file)
    with open(os.path.join(folder, name + ".info"), "w") as f:
        json.dump({"description": text, "tags": ["sound"], "notes": "Made by tools/make_audio.py."}, f, indent=2)


def main():
    for folder in ("sfx", "music"):
        os.makedirs(os.path.join(OUT, folder), exist_ok=True)
    for name, (make, text) in SFX.items():
        write_wav(os.path.join(OUT, "sfx", name + ".wav"), make())
        describe(os.path.join(OUT, "sfx"), name, name + ".wav", text)
    for name, (tempo, base, text, bars) in SONGS.items():
        raw, ogg = os.path.join(OUT, name + ".wav"), os.path.join(OUT, "music", name + ".ogg")
        write_wav(raw, song(tempo, base, bars))
        subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", raw, "-map_metadata", "-1", "-c:a", "libvorbis",
                        "-q:a", "3", ogg], check=True)
        os.remove(raw)
        describe(os.path.join(OUT, "music"), name, name + ".ogg", text)


if __name__ == "__main__":
    main()
