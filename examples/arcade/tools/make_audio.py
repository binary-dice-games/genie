"""Makes the sounds and the music of the game. Everything is computed; nothing is recorded or taken from elsewhere.

    python3 make_audio.py        needs numpy, and ffmpeg for the .ogg files of the music
"""
import json
import os
import subprocess
import wave

import numpy as np

RATE = 44100
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "assets", "audio")


# ── Voices: all give numbers from -1 to 1 ────────────────────────────────────

def times(seconds):
    return np.arange(int(seconds * RATE)) / RATE


def fade(samples, power=1.5, attack=0.002):
    """Begins within `attack` seconds and dies away; the higher the power, the sooner."""
    part = np.linspace(0, 1, len(samples), endpoint=False)
    return samples * (1 - part) ** power * np.minimum(1, times(len(samples) / RATE + 1)[:len(samples)] / attack)


def tone(start, end, seconds, shape="square", volume=0.5, power=1.5, shake=0.0, attack=0.002):
    """A tone that slides from one pitch to another; `shake` is how far it trembles."""
    part = np.linspace(0, 1, int(seconds * RATE), endpoint=False)
    pitch = start * (end / start) ** part * (1 + shake * np.sin(2 * np.pi * 28 * part * seconds))
    phase = np.cumsum(pitch) / RATE % 1
    if shape == "square":
        out = np.where(phase < 0.5, 1.0, -1.0)
    elif shape == "pulse":
        out = np.where(phase < 0.2, 1.0, -1.0)
    elif shape == "saw":
        out = 2 * phase - 1
    elif shape == "triangle":
        out = 4 * abs(phase - 0.5) - 1
    else:
        out = np.sin(2 * np.pi * phase)
    return fade(out * volume, power, attack)


def noise(seconds, low, high, volume=0.5, power=2.0, seed=1, attack=0.002):
    """Noise of the pitches between low and high only."""
    n = int(seconds * RATE)
    parts = np.fft.rfft(np.random.default_rng(seed).uniform(-1, 1, n))
    at = np.fft.rfftfreq(n, 1 / RATE)
    parts *= (at > low) & (at < high)
    out = np.fft.irfft(parts, n)
    return fade(out / max(abs(out).max(), 1e-9) * volume, power, attack)


def late(seconds, samples):
    return np.concatenate([np.zeros(int(seconds * RATE)), samples])


def mix(*parts):
    out = np.zeros(max(len(p) for p in parts))
    for part in parts:
        out[:len(part)] += part
    return out


def notes(pitches, seconds, shape="square", volume=0.3, power=0.8):
    return np.concatenate([tone(p, p, seconds, shape, volume, power) for p in pitches])


def bell(pitch, seconds, volume=0.5):
    """Its overtones do not fit, as with real ones."""
    return mix(*[tone(pitch * k, pitch * k, seconds / (1 + i * 0.5), "sine", volume * v, 2.5)
                 for i, (k, v) in enumerate(((0.5, 0.4), (1, 1), (1.19, 0.6), (1.56, 0.4), (2.0, 0.5), (2.74, 0.3)))])


def voice(start, end, seconds, seed, rough=0.05, volume=0.5, shape="saw"):
    """A throat: a trembling tone and some breath."""
    return mix(tone(start, end, seconds, shape, volume, 1.0, rough, 0.01),
               noise(seconds, start * 2, start * 9, volume * 0.5, 1.2, seed, 0.01))


# ── Sounds ───────────────────────────────────────────────────────────────────

SOUNDS = {
    # The fight
    "throw_sword": (lambda: noise(0.13, 1500, 7000, 0.4, 1.2, 1, 0.03), "The knight throws."),
    "throw_axe": (lambda: mix(noise(0.2, 300, 2500, 0.5, 1.0, 2, 0.05),
                                  late(0.1, noise(0.09, 300, 2500, 0.3, 1.0, 3, 0.03))), "The barbarian throws."),
    "throw_arrow": (lambda: mix(tone(190, 150, 0.08, "triangle", 0.5), noise(0.09, 3000, 9000, 0.3, 1.5, 4)),
             "The archer shoots."),
    "throw_fireball": (lambda: mix(noise(0.25, 150, 1800, 0.5, 1.2, 5, 0.04), tone(140, 320, 0.2, "sine", 0.3)),
                       "The mage or a shaman throws fire."),
    "hit": (lambda: mix(noise(0.07, 200, 1800, 0.6, 2.0, 12), tone(170, 70, 0.09, "sine", 0.6)),
            "A weapon meets a monster."),
    "wall": (lambda: mix(noise(0.05, 2000, 9000, 0.3, 2.5, 6), tone(900, 700, 0.03, "triangle", 0.2)),
             "A weapon meets a wall."),
    "stone": (lambda: mix(noise(0.12, 300, 3500, 0.6, 2.5, 12), tone(120, 60, 0.1, "triangle", 0.5)),
              "A weapon meets a building."),
    "crash": (lambda: mix(noise(0.9, 40, 900, 0.8, 1.8, 7), noise(0.5, 800, 5000, 0.3, 2.0, 8),
                          tone(80, 30, 0.6, "sine", 0.7),
                          late(0.18, noise(0.3, 200, 2000, 0.4, 2.0, 9)),
                          late(0.36, noise(0.25, 200, 2500, 0.3, 2.0, 10))),
              "A building falls."),
    # Voices
    "rat": (lambda: tone(1500, 2300, 0.09, "pulse", 0.22, 1.0, 0.04), "A rat, hit or near."),
    "goblin": (lambda: voice(420, 240, 0.16, 12, 0.06, 0.35), "A goblin, hit or near."),
    "orc": (lambda: voice(150, 80, 0.24, 12, 0.1, 0.5), "An orc, hit or near."),
    "shaman": (lambda: voice(300, 420, 0.22, 12, 0.15, 0.35, "triangle"), "A shaman, hit or near."),
    "hurt": (lambda: mix(voice(230, 130, 0.16, 12, 0.03, 0.45), noise(0.06, 200, 1500, 0.4, 2.0, 17)),
             "A hero is hurt."),
    "fallen": (lambda: bell(147, 1.8, 0.45), "A hero falls: a low bell."),
    "heart": (lambda: mix(tone(62, 45, 0.12, "sine", 0.9), late(0.2, tone(55, 40, 0.14, "sine", 0.7))),
              "The heart of a hero with little health."),
    # What is found
    "coins": (lambda: np.concatenate([tone(1175, 1175, 0.05, "square", 0.22, 0.3),
                                      tone(1568, 1568, 0.16, "square", 0.22)]),
              "Coins are picked up."),
    "treasure": (lambda: notes([1047, 1319, 1568, 2093], 0.065, "square", 0.22), "A treasure is picked up."),
    "food": (lambda: np.concatenate([noise(0.06, 400, 3000, 0.4, 1.5, 14), np.zeros(1500),
                                     noise(0.07, 300, 2500, 0.4, 1.5, 15)]),
             "A hero eats."),
    "potion": (lambda: np.concatenate([tone(300 + 90 * i, 480 + 90 * i, 0.06, "sine", 0.5, 0.8) for i in range(4)]),
             "A potion is taken."),
    "power": (lambda: notes([523, 659, 784, 1047], 0.07, "triangle", 0.5), "A power, a star or a lantern is taken."),
    "key": (lambda: mix(bell(1760, 0.3, 0.3), late(0.09, bell(2217, 0.4, 0.3))), "A key is picked up."),
    "spare-torch": (lambda: mix(noise(0.35, 300, 4000, 0.4, 1.2, 16, 0.1), tone(330, 660, 0.3, "triangle", 0.3)),
             "A torch is picked up."),
    "boom": (lambda: mix(tone(110, 28, 0.9, "sine", 0.9), noise(0.7, 60, 1400, 0.6, 1.8, 17),
                         tone(700, 1800, 0.35, "triangle", 0.15)),
             "A blue potion is used."),
    # The dungeon
    "door": (lambda: mix(voice(95, 150, 0.5, 18, 0.2, 0.3), late(0.42, mix(noise(0.12, 80, 900, 0.6, 2.0, 19),
                                                                          tone(90, 50, 0.12, "sine", 0.6)))),
             "A door swings open."),
    "gate": (lambda: mix(*[late(i * 0.075, mix(noise(0.05, 1500, 7000, 0.35, 2.0, 20 + i), bell(620 + 40 * (i % 3),
                         0.1, 0.2)))
                           for i in range(7)], late(0.55, tone(90, 45, 0.15, "sine", 0.6))),
             "A gate sinks, on its chain."),
    "lever": (lambda: mix(noise(0.03, 500, 4000, 0.5, 2.0, 27), late(0.09, mix(noise(0.05, 300, 2500, 0.6, 2.0, 28),
                                                                              tone(220, 140, 0.06, "triangle", 0.4)))),
             "A lever is pulled."),
    "chest": (lambda: mix(voice(180, 300, 0.22, 29, 0.15, 0.25), late(0.2, bell(1319, 0.35, 0.25))), "A chest opens."),
    "crate": (lambda: mix(noise(0.18, 250, 3000, 0.6, 2.2, 30), late(0.05, noise(0.12, 400, 2500, 0.4, 2.0, 31)),
                          tone(200, 90, 0.08, "triangle", 0.4)), "A crate breaks."),
    "pot": (lambda: mix(noise(0.1, 2500, 9000, 0.4, 2.0, 32),
                        *[late(0.03 * i, bell(1900 + 370 * i, 0.12, 0.15)) for i in range(4)]),
            "A pot breaks."),
    "spikes": (lambda: mix(noise(0.08, 3000, 11000, 0.35, 2.0, 33), tone(1300, 2100, 0.07, "triangle", 0.25)),
             "Spikes come out."),
    "stairs": (lambda: np.concatenate([mix(noise(0.07, 100, 900, 0.5 - 0.09 * i, 2.0, 34 + i),
                                           np.zeros(int(0.14 * RATE)))
                                       for i in range(4)]), "A hero takes the stairs down."),
    # The torch
    "tick": (lambda: mix(noise(0.02, 1500, 6000, 0.4, 2.0, 38), tone(1000, 900, 0.03, "triangle", 0.3)),
             "The last seconds of the torch."),
    "gong": (lambda: mix(bell(98, 2.6, 0.5), noise(0.6, 100, 1500, 0.15, 2.0, 39)), "The torch is dead."),
    # The menus
    "hover": (lambda: tone(700, 700, 0.03, "triangle", 0.3), "A button is chosen."),
    "click": (lambda: tone(520, 780, 0.07, "triangle", 0.5), "A button is pressed."),
    "ready": (lambda: notes([392, 587], 0.09, "triangle", 0.5), "A player joins, or is ready."),
    "done": (lambda: np.concatenate([notes([392, 392, 523, 659], 0.13, "square", 0.25),
                                     tone(784, 784, 0.6, "square", 0.25)]),
             "A level is done."),
}
DRY = ("heart", "hover", "click")            # no echo: inside a hero, or outside of the dungeon


def echo(samples, seconds=0.45, wet=0.22):
    """The room all sounds are in: walls of stone, some steps away."""
    n = int(seconds * RATE)
    tail = np.random.default_rng(99).uniform(-1, 1, n) * np.exp(-np.linspace(0, 7, n))
    at = np.fft.rfftfreq(n, 1 / RATE)
    tail = np.fft.irfft(np.fft.rfft(tail) / (1 + (at / 2200) ** 2), n)          # stone swallows the high ones
    tail[:int(0.012 * RATE)] = 0
    tail *= wet / np.sqrt((tail ** 2).sum())
    size = len(samples) + n
    return mix(samples, np.fft.irfft(np.fft.rfft(samples, size) * np.fft.rfft(tail, size), size))


def crackle(seconds=6.0):
    """A fire, which repeats without a seam: soft noise, and a snap now and then."""
    rng, n = np.random.default_rng(5), int(seconds * RATE)
    parts = np.fft.rfft(rng.uniform(-1, 1, n))
    at = np.fft.rfftfreq(n, 1 / RATE)
    out = np.fft.irfft(parts * (at > 80) / (1 + (at / 500) ** 2), n)            # one turn of the circle: no seam
    out *= 0.25 / abs(out).max()
    for start in rng.integers(0, n, 46):
        snap = noise(rng.uniform(0.008, 0.03), 900, 7000, rng.uniform(0.15, 0.7), 3.0, int(start), 0.0005)
        out[(start + np.arange(len(snap))) % n] += snap
    return out


# ── Music ────────────────────────────────────────────────────────────────────
# A song is a list of bars: the root of the chord in half tones above the key, minor or major, and a melody of eight
# notes in steps of the minor scale; a dot holds the note before it, a dash is silence.
SCALE = [0, 2, 3, 5, 7, 8, 10]
SONGS = {
    "title": (84, 50, 0.10, True, "Title screen: slow, in minor.", [
        (0, 1, "4...2..."), (8, 0, "5...4.2."), (3, 0, "4...6..."), (10, 0, "5......."),
        (0, 1, "7...6.4."), (8, 0, "5...2..."), (5, 1, "3...5.4."), (7, 0, "4......."),
        (8, 0, "9...7..."), (3, 0, "6...4.2."), (5, 1, "3...2.1."), (0, 1, "0.......")]),
    "cellars": (90, 45, 0.16, True, "Levels 1 to 3: low and watchful.", [
        (0, 1, "0..2..4."), (0, 1, "3.2.0..."), (0, 1, "0..2..4."), (8, 0, "5...4..."),
        (5, 1, "3..5..7."), (0, 1, "6.4.2..."), (10, 0, "1..3..5."), (0, 1, "4...--0."),
        (8, 0, "7..5..4."), (3, 0, "4.2.4..."), (5, 1, "5..3..2."), (7, 0, "1...----"),
        (0, 1, "4.----4."), (0, 1, "3.2.0..."), (8, 0, "2..4..5."), (7, 0, "4...----")]),
    "halls": (80, 43, 0.12, True, "Levels 4 to 6: slower, a march in the distance.", [
        (0, 1, "0.0.4.3."), (0, 1, "2...0..."), (5, 1, "3.3.7.5."), (5, 1, "4...3..."),
        (8, 0, "5.5.9.7."), (3, 0, "6...4..."), (7, 0, "4.4.1.3."), (0, 1, "0...----"),
        (8, 0, "7...5.4."), (10, 0, "6...8..."), (0, 1, "7.4.2.0."), (7, 0, "1...4..."),
        (5, 1, "5.3.5.7."), (8, 0, "9...7..."), (7, 0, "8.6.4.3."), (0, 1, "4...----")]),
    "depths": (70, 40, 0.08, True, "Levels 7 to 9: very low, with long silences.", [
        (0, 1, "0...----"), (1, 0, "5...4..."), (0, 1, "4...--2."), (1, 0, "1...----"),
        (8, 0, "2...5..."), (5, 1, "3...----"), (1, 0, "8...7..."), (0, 1, "7...4..."),
        (0, 1, "--7.6.4."), (1, 0, "5...----"), (8, 0, "9...7.5."), (7, 0, "6...4...")]),
    "king": (120, 41, 0.26, True, "The King is awake: fast, and the drum is near.", [
        (0, 1, "0.4.3.4."), (0, 1, "7.4.3.2."), (1, 0, "1.5.4.5."), (0, 1, "4.2.0..."),
        (0, 1, "0.4.3.4."), (0, 1, "7.9.8.7."), (8, 0, "9.7.5.4."), (7, 0, "6.4.6.8."),
        (5, 1, "7.5.3.5."), (0, 1, "7.4.2.4."), (1, 0, "8.5.3.1."), (0, 1, "4...0.2."),
        (8, 0, "5.5.9.9."), (10, 0, "8.8.6.6."), (1, 0, "8.7.5.3."), (7, 0, "4.6.8...")]),
    "over": (72, 45, 0.0, False, "The run is over; heard once.", [
        (0, 1, "7.6.4.2."), (8, 0, "5.4.2.0."), (7, 0, "1...-1.."), (0, 1, "0.......")]),
    "won": (120, 50, 0.16, False, "The last stairs are taken; heard once.", [
        (3, 0, "2.4.6.7."), (8, 0, "9...7.9."), (10, 0, "8.8.9..."), (3, 0, "9.......")]),
}


def pitch(key):
    return 440.0 * 2 ** ((key - 69) / 12)


def melody_of(text):
    """[(step, note, how many steps)] of a bar."""
    out = []
    for step, sign in enumerate(text[:8]):
        if sign == "." and out:
            out[-1][2] += 1
        elif sign.isdigit():
            out.append([step, int(sign), 1])
        elif sign == "-":
            out.append([step, None, 1])
    return [note for note in out if note[1] is not None]


def song(tempo, base, drum, loops, bars):
    step = int(60 / tempo / 2 * RATE)
    size = step * 8 * len(bars)
    out = np.zeros(size + (0 if loops else 2 * RATE))

    def put(at, samples):
        if loops:
            out[(at + np.arange(len(samples))) % size] += samples       # the end rings into the beginning
        else:
            out[at:at + len(samples)] += samples[:len(out) - at]

    for b, (root, minor, melody) in enumerate(bars):
        start = b * 8 * step
        low = pitch(base - 12 + root % 12)
        for s, louder in ((0, 1.0), (3, 0.7), (6, 0.8)):
            put(start + s * step, tone(low, low, 2.2 * step / RATE, "triangle", 0.34 * louder, 0.9, 0, 0.01))
        for i, half in enumerate((0, 3 if minor else 4, 7)):            # the chord, like a far organ
            key = pitch(base + 12 + root % 12 + half)
            put(start, tone(key, key, 8.2 * step / RATE, "pulse", 0.035, 0.35, 0.002, 0.25))
        for s, note, long in melody_of(melody):
            key = pitch(base + 24 + SCALE[note % 7] + 12 * (note // 7))
            put(start + s * step, tone(key, key, long * step / RATE * 1.15, "square", 0.085, 0.7, 0.003, 0.015))
        if drum:
            put(start, mix(tone(85, 42, 0.25, "sine", drum * 2.4), noise(0.05, 100, 900, drum, 2.0, b)))
            put(start + 5 * step, tone(75, 42, 0.2, "sine", drum * 1.5))
            for s in (2, 6):
                put(start + s * step, noise(0.06, 2500, 9000, drum * 0.35, 2.5, s))
    wet = echo(np.concatenate([out, np.zeros(RATE)]), 0.9, 0.3)
    if loops:                                       # also the echo of the end
        wet[:len(wet) - size] += wet[size:].copy()
        wet = wet[:size]
    return wet


# ── Files ────────────────────────────────────────────────────────────────────

def write_wav(path, samples, top):
    samples = samples * min(1.0, top / abs(samples).max())
    with wave.open(path, "wb") as f:
        f.setnchannels(1)
        f.setsampwidth(2)
        f.setframerate(RATE)
        f.writeframes((samples * 32767).astype("<i2").tobytes())


def describe(path, name, text):
    folder, file = os.path.split(path)
    with open(os.path.join(folder, name + ".meta"), "w") as f:
        f.write('{"toolchain": "copy", "sources": [{"role": "file", "path": "%s"}]}\n' % file)
    with open(os.path.join(folder, name + ".info"), "w") as f:
        json.dump({"format": 1, "description": text, "tags": ["sound"], "authored_by": "ai",
                   "notes": "Ours, made by tools/make_audio.py."}, f, indent=2)
        f.write("\n")


def write_ogg(path, samples, top):
    raw = path[:-4] + ".raw.wav"
    write_wav(raw, samples, top)
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", raw, "-map_metadata", "-1", "-fflags", "+bitexact",
                    "-c:a", "libvorbis", "-q:a", "3", path], check=True)
    os.remove(raw)


def main():
    sfx, music = os.path.join(OUT, "sfx"), os.path.join(OUT, "music")
    os.makedirs(sfx, exist_ok=True)
    os.makedirs(music, exist_ok=True)
    for name, (make, text) in SOUNDS.items():
        path = os.path.join(sfx, name + ".wav")
        write_wav(path, make() if name in DRY else echo(make()), 0.7)
        describe(path, name, text)
    write_ogg(os.path.join(sfx, "fire.ogg"), crackle(), 0.5)
    describe(os.path.join(sfx, "fire.ogg"), "fire", "A torch burns; repeats.")
    for name, (tempo, base, drum, loops, text, bars) in SONGS.items():
        path = os.path.join(music, name + ".ogg")
        write_ogg(path, song(tempo, base, drum, loops, bars), 0.6)
        describe(path, name, text)


if __name__ == "__main__":
    main()
