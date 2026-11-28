"""Sound effects, ambient loops and music of the demo pack
(spec/26_genie_app_and_demos DESIGN.md 5.5). Every sound is a short recipe
over synth.py; the music is written as note patterns (step sequences), so
the score is reviewable text."""

import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.abspath(os.path.join(os.path.dirname(__file__), "..")))

from synth import (RATE, drums, echo, env, lowpass, mix_stereo, normalize, note_hz, osc, slide, t_axis, voice,  # noqa
                   write_copy_meta, write_wav)
from pixelkit import ASSETS  # noqa: E402

AUDIO = lambda *p: os.path.join(ASSETS, "audio", *p)  # noqa: E731


# ── Sound effects (mono) ─────────────────────────────────────────────────────


def sfx_recipes():
    R = {}
    d = 0.18
    R["sword-swing"] = osc("noise", slide(2000, 7000, d), d, seed=1) * env(d, 0.01, 0.05, 0.4, 0.1) * 0.6
    d = 0.12
    R["hit"] = (osc("square", slide(220, 80, d), d, 0.3) * 0.5 + osc("noise", 6000, d, seed=2) * 0.6) * \
        env(d, 0.001, 0.03, 0.3, 0.08)
    d = 0.25
    R["enemy-hurt"] = osc("square", slide(500, 180, d), d, 0.25) * env(d, 0.002, 0.05, 0.5, 0.1)
    d = 0.6
    R["enemy-death"] = (osc("square", slide(400, 60, d, 0.6), d, 0.4) * 0.6 + osc("noise", slide(3000, 300, d), d,
                                                                                    seed=3) * 0.4) * \
        env(d, 0.002, 0.1, 0.5, 0.3)
    d = 0.3
    R["hero-hurt"] = osc("triangle", slide(700, 200, d), d) * env(d, 0.002, 0.05, 0.6, 0.15)
    R["pickup-coin"] = np.concatenate([osc("square", note_hz("B5"), 0.06, 0.25) * env(0.06, 0.001, 0.02, 0.6, 0.02),
                                       osc("square", note_hz("E6"), 0.22, 0.25) * env(0.22, 0.001, 0.05, 0.5, 0.15)])
    R["pickup-gem"] = sum_seq([("C6", 0.05), ("E6", 0.05), ("G6", 0.05), ("C7", 0.25)], "triangle")
    R["pickup-heart"] = sum_seq([("E5", 0.08), ("A5", 0.08), ("C#6", 0.3)], "sine")
    R["pickup-key"] = sum_seq([("G5", 0.07), ("D6", 0.07), ("G6", 0.07), ("B6", 0.3)], "square")
    d = 0.7
    R["chest-open"] = np.concatenate([osc("noise", 300, 0.25, seed=4) * env(0.25, 0.01, 0.1, 0.3, 0.1) * 0.5,
                                      sum_seq([("C5", 0.09), ("E5", 0.09), ("G5", 0.09), ("C6", 0.4)], "square")])
    d = 0.5
    R["door-open"] = (osc("saw", slide(60, 90, d), d) * 0.5 + osc("noise", 200, d, seed=5) * 0.5) * \
        env(d, 0.05, 0.1, 0.7, 0.2)
    R["door-close"] = osc("noise", 150, 0.3, seed=6) * env(0.3, 0.001, 0.05, 0.3, 0.2) + \
        osc("sine", slide(90, 40, 0.3), 0.3) * env(0.3, 0.001, 0.05, 0.3, 0.2)
    d = 0.15
    R["plate"] = osc("square", slide(150, 100, d), d, 0.5) * env(d, 0.001, 0.04, 0.3, 0.08) * 0.7
    R["lever"] = np.concatenate([osc("noise", 3000, 0.05, seed=7) * env(0.05, 0.001, 0.01, 0.5, 0.02),
                                 osc("square", 220, 0.1, 0.5) * env(0.1, 0.001, 0.02, 0.3, 0.05)])
    d = 0.08
    R["step-grass"] = osc("noise", 2500, d, seed=8) * env(d, 0.002, 0.02, 0.3, 0.05) * 0.5
    R["step-stone"] = (osc("noise", 6000, d, seed=9) * 0.5 + osc("sine", 160, d) * 0.4) * \
        env(d, 0.001, 0.015, 0.2, 0.05)
    d = 1.1
    boom = osc("noise", slide(4000, 200, d, 0.5), d, seed=10) * env(d, 0.001, 0.2, 0.5, 0.7)
    R["explosion"] = lowpass(boom + osc("sine", slide(80, 30, d), d) * env(d, 0.001, 0.2, 0.6, 0.6), 2500)
    d = 1.5
    R["bomb-fuse"] = osc("noise", 8000, d, seed=11) * (0.3 + 0.2 * np.sin(2 * np.pi * 13 * t_axis(d))) * \
        env(d, 0.05, 0.1, 0.8, 0.1) * 0.5
    d = 0.2
    R["arrow"] = osc("noise", slide(5000, 2000, d), d, seed=12) * env(d, 0.005, 0.05, 0.4, 0.1) * 0.5
    d = 0.5
    R["fireball"] = lowpass(osc("noise", slide(1500, 400, d), d, seed=13), 1800) * env(d, 0.02, 0.1, 0.7, 0.2) * 1.5
    d = 0.35
    R["splash"] = lowpass(osc("noise", slide(5000, 800, d), d, seed=14), 3000) * env(d, 0.001, 0.08, 0.4, 0.2)
    R["ui-move"] = osc("square", note_hz("A5"), 0.05, 0.25) * env(0.05, 0.001, 0.01, 0.6, 0.02) * 0.6
    R["ui-confirm"] = sum_seq([("E5", 0.06), ("B5", 0.16)], "square", gain=0.6)
    R["ui-cancel"] = sum_seq([("B4", 0.06), ("E4", 0.16)], "square", gain=0.6)
    R["menu-open"] = sum_seq([("C5", 0.05), ("G5", 0.05), ("C6", 0.12)], "triangle")
    return R


def sum_seq(notes, kind, gain=0.8):
    parts = []
    for n, d in notes:
        parts.append(osc(kind, note_hz(n), d, 0.25) * env(d, 0.002, 0.03, 0.6, d * 0.5) * gain)
    return np.concatenate(parts)


# ── Ambient loops (mono, seamless) ───────────────────────────────────────────


def seamless(x: np.ndarray, fade: float = 0.25) -> np.ndarray:
    """Crossfade the last ``fade`` seconds into the start; returns the loop."""
    n = int(fade * RATE)
    body = x[:-n].copy()
    ramp = np.linspace(0, 1, n)
    body[:n] = body[:n] * ramp + x[-n:] * (1 - ramp)
    return body


def loops():
    L = {}
    d = 8.25
    t = t_axis(d)
    crackle = np.zeros(len(t))
    r = np.random.default_rng(20)
    for _ in range(140):
        at = int(r.uniform(0, len(t) - 2000))
        k = int(r.integers(200, 1500))
        crackle[at:at + k] += osc("noise", 9000, k / RATE, seed=int(at)) * env(k / RATE, 0.0005, 0.01, 0.1, 0.02) * \
            r.uniform(0.3, 1.0)
    roar = lowpass(osc("noise", 3000, d, seed=21), 400) * 0.5
    L["campfire"] = seamless(crackle + roar)
    L["river"] = seamless(lowpass(osc("noise", 6000, d, seed=22), 1200) *
                          (0.6 + 0.25 * np.sin(2 * np.pi * 0.37 * t) + 0.15 * np.sin(2 * np.pi * 1.3 * t)))
    L["waterfall"] = seamless(lowpass(osc("noise", 9000, d, seed=23), 2600) * 0.9 +
                              lowpass(osc("noise", 2000, d, seed=24), 300) * 0.6)
    L["wind"] = seamless(lowpass(osc("noise", 4000, d, seed=25), 500) * (0.4 + 0.6 * (0.5 + 0.5 * np.sin(
        2 * np.pi * 0.12 * t + np.sin(2 * np.pi * 0.05 * t) * 2))))
    drip = np.zeros(len(t))
    for i, at in enumerate(np.random.default_rng(26).uniform(0, d - 0.5, 9)):
        s = osc("sine", slide(1800 + 400 * (i % 3), 900, 0.12), 0.12) * env(0.12, 0.001, 0.02, 0.3, 0.08)
        k = int(at * RATE)
        drip[k:k + len(s)] += s
    L["dungeon-drip"] = seamless(echo(drip, 0.21, 0.45)[:len(t)] + lowpass(osc("noise", 400, d, seed=27), 150) * 0.2)
    hum = sum(osc("sine", f, d) * a for f, a in ((220, 0.5), (221.5, 0.5), (330, 0.25), (440.7, 0.15)))
    L["crystal-hum"] = seamless(hum * (0.7 + 0.3 * np.sin(2 * np.pi * 0.25 * t)))
    return L


# ── Music (stereo, seamless) ─────────────────────────────────────────────────


def bars(seq, steps_per_bar=16):
    """Expand ['C3', ...] one note per bar into a held step pattern."""
    out = []
    for n in seq:
        out += [n] + ["."] * (steps_per_bar - 1)
    return out


def arpeggio(chords, pattern=(0, 1, 2, 1), steps_per_bar=16):
    out = []
    for ch in chords:
        notes = ch.split()
        for i in range(steps_per_bar):
            out.append(notes[pattern[i % len(pattern)] % len(notes)])
    return out


def song(bpm, chords, bass, melody, drum_bar, lead="square", pad="triangle", swing=False, melody_gain=0.32):
    step = 60.0 / bpm / 4
    nb = len(chords)
    arp = voice(pad, arpeggio(chords), step, 0.14, attack=0.003, decay=0.06, sustain=0.4, release=0.05)
    bs = voice("triangle", bass, step, 0.36, attack=0.004, decay=0.1, sustain=0.6, release=0.05)
    mel = voice(lead, melody, step, melody_gain, duty=0.25, attack=0.01, decay=0.1, sustain=0.55, release=0.08,
                vibrato=0.006)
    dr = drums(drum_bar * nb, step, 0.42) if drum_bar else np.zeros(len(arp))
    mel_e = echo(mel, step * 3, 0.3, wrap=True)
    n = min(len(arp), len(bs), len(mel_e), len(dr))
    stereo = mix_stereo([(arp[:n], -0.35), (bs[:n], 0.0), (mel_e[:n], 0.25), (dr[:n], 0.05)])
    return normalize(stereo, 0.8)


def melody_from(motifs, order):
    out = []
    for k in order:
        out += motifs[k]
    return out


def m(text):
    """'C5 . E5 - ...' -> list."""
    return text.split()


def music():
    M = {}
    # Title: C major, gentle, 96 bpm, 16 bars.
    chords = ["C4 E4 G4", "A3 C4 E4", "F3 A3 C4", "G3 B3 D4"] * 4
    bass = bars(["C2", "A1", "F1", "G1"] * 4)
    a = m("E5 . . G5 . . C6 . B5 . G5 . E5 . . .")
    b = m("D5 . . F5 . . A5 . G5 . F5 . D5 . . .")
    c = m("C5 . E5 . G5 . A5 . G5 . E5 . D5 . C5 .")
    d = m("D5 . . . B4 . . . D5 . G5 . . . - .")
    M["title"] = song(96, chords, bass, melody_from({"a": a, "b": b, "c": c, "d": d}, "abcd" * 4),
                      "k.......s.......")
    # Village: G major, bouncy, 112 bpm.
    chords = ["G3 B3 D4", "C4 E4 G4", "D4 F#4 A4", "G3 B3 D4", "E3 G3 B3", "C4 E4 G4", "D4 F#4 A4", "D4 F#4 A4"] * 2
    bass = []
    for root in ["G2", "C2", "D2", "G2", "E2", "C2", "D2", "D2"] * 2:
        bass += [root, ".", "-", "-", root, ".", "-", "-"] * 2
    motifs = {"a": m("B4 . D5 . G5 . . . F#5 . E5 . D5 . . ."),
              "b": m("E5 . G5 . C6 . . . B5 . A5 . G5 . . ."),
              "c": m("A5 . F#5 . D5 . F#5 . A5 . . . G5 . F#5 ."),
              "d": m("G5 . . . D5 . . . B4 . . . - . . .")}
    M["village"] = song(112, chords, bass, melody_from(motifs, "abcdabcd"), "k...h...s...h...")
    # Overworld: D major, heroic, 126 bpm.
    chords = ["D4 F#4 A4", "B3 D4 F#4", "G3 B3 D4", "A3 C#4 E4"] * 4
    bass = []
    for root in ["D2", "B1", "G1", "A1"] * 4:
        bass += [root, "-", root, "-"] * 4
    motifs = {"a": m("D5 . . A5 . . F#5 . D6 . . . C#6 . A5 ."),
              "b": m("B5 . A5 . F#5 . D5 . F#5 . . . E5 . . ."),
              "c": m("G5 . . B5 . . D6 . C#6 . B5 . A5 . G5 ."),
              "d": m("A5 . . . E5 . F#5 . G5 . F#5 . E5 . . .")}
    M["overworld"] = song(126, chords, bass, melody_from(motifs, "abcdabcd" * 2)[:16 * 16], "k.h.s.h.k.k.s.h.")
    # Dungeon: A minor, sparse, 84 bpm, no drums but a heartbeat kick.
    chords = ["A3 C4 E4", "F3 A3 C4", "D3 F3 A3", "E3 G#3 B3"] * 2
    bass = bars(["A1", "F1", "D2", "E1"] * 2)
    motifs = {"a": m("E5 . . . . . D5 . C5 . . . B4 . . ."), "b": m("A4 . . . C5 . . . . . B4 . A4 . . ."),
              "c": m("F5 . . . E5 . . . D5 . . . . . . ."), "d": m("E5 . . . . . . . G#4 . . . . . . .")}
    M["dungeon"] = song(84, chords, bass, melody_from(motifs, "abcdabcd"), "k.......k.......", lead="triangle",
                        pad="sine", melody_gain=0.4)
    # Boss: E minor, driving, 150 bpm.
    chords = ["E3 G3 B3", "C3 E3 G3", "D3 F#3 A3", "B2 D#3 F#3"] * 4
    bass = []
    for root in ["E2", "C2", "D2", "B1"] * 4:
        bass += [root, root, "-", root] * 4
    motifs = {"a": m("E5 . E5 . G5 . E5 . B5 . A5 . G5 . F#5 ."), "b": m("E5 . G5 . C6 . B5 . G5 . E5 . C5 . . ."),
              "c": m("D5 . F#5 . A5 . D6 . C6 . A5 . F#5 . D5 ."), "d": m("B4 . D#5 . F#5 . B5 . A5 . F#5 . D#5 . B4 .")}
    M["boss"] = song(150, chords, bass, melody_from(motifs, "abcd" * 4), "k.hkskh.k.hksk.s", lead="saw",
                     melody_gain=0.24)
    # Victory sting: not a loop.
    step = 60.0 / 140 / 4
    mel = voice("square", m("C5 E5 G5 C6 . . G5 . C6 . . . . . . ."), step, 0.3, duty=0.25)
    pad = voice("triangle", m("C4 . . . . . . . . . . . . . . ."), step, 0.25, sustain=0.8)
    M["victory"] = normalize(mix_stereo([(echo(mel, step * 2, 0.3), 0.2), (pad, -0.2)]), 0.8)
    return M


def build():
    for name, s in sfx_recipes().items():
        path = AUDIO("sfx", f"{name}.wav")
        write_wav(path, normalize(s, 0.85))
        write_copy_meta(path)
    for name, s in loops().items():
        path = AUDIO("loops", f"{name}.wav")
        write_wav(path, normalize(s, 0.7))
        write_copy_meta(path)
    for name, s in music().items():
        path = AUDIO("music", f"{name}.wav")
        write_wav(path, s, channels=2)
        write_copy_meta(path)
    print("[audio] sfx, loops, music written")
