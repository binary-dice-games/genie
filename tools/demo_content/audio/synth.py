"""A tiny deterministic synthesizer for the demo pack's sound effects,
ambient loops and music (spec/26_genie_app_and_demos DESIGN.md 5.5)."""

import math
import os
import wave
from typing import Callable, Dict, Iterable, List, Optional, Sequence, Tuple

import numpy as np

RATE = 22050


# ── Signals ──────────────────────────────────────────────────────────────────


def t_axis(seconds: float) -> np.ndarray:
    return np.arange(int(round(seconds * RATE))) / RATE


def phase(freq) -> np.ndarray:
    """Integrated phase (cycles) of a per-sample frequency array."""
    return np.cumsum(np.asarray(freq, dtype=float)) / RATE


def osc(kind: str, freq, seconds: float, duty: float = 0.5, seed: int = 0) -> np.ndarray:
    n = int(round(seconds * RATE))
    f = np.broadcast_to(np.asarray(freq, dtype=float), (n,))
    p = phase(f) % 1.0
    if kind == "square":
        return np.where(p < duty, 1.0, -1.0)
    if kind == "triangle":
        return 4 * np.abs(p - 0.5) - 1
    if kind == "saw":
        return 2 * p - 1
    if kind == "sine":
        return np.sin(2 * np.pi * p)
    if kind == "noise":
        r = np.random.default_rng(seed)
        # Sample-and-hold noise at the given rate: low freq = rumble.
        steps = np.floor(phase(f) * 2).astype(int)
        vals = r.uniform(-1, 1, steps.max() + 2)
        return vals[steps]
    raise ValueError(kind)


def env(seconds: float, attack=0.005, decay=0.05, sustain=0.6, release=0.1) -> np.ndarray:
    n = int(round(seconds * RATE))
    t = np.arange(n) / RATE
    e = np.full(n, sustain)
    a = t < attack
    e[a] = t[a] / max(attack, 1e-6)
    d = (t >= attack) & (t < attack + decay)
    e[d] = 1 - (1 - sustain) * (t[d] - attack) / max(decay, 1e-6)
    r = t > seconds - release
    e[r] *= np.clip((seconds - t[r]) / max(release, 1e-6), 0, 1)
    return e


def slide(f0: float, f1: float, seconds: float, curve: float = 1.0) -> np.ndarray:
    x = np.linspace(0, 1, int(round(seconds * RATE))) ** curve
    return f0 * (f1 / f0) ** x


def lowpass(x: np.ndarray, cutoff: float) -> np.ndarray:
    """One-pole low-pass."""
    a = math.exp(-2 * math.pi * cutoff / RATE)
    out = np.empty_like(x)
    acc = 0.0
    for i, v in enumerate(x):
        acc = (1 - a) * v + a * acc
        out[i] = acc
    return out


def echo(x: np.ndarray, delay: float = 0.18, feedback: float = 0.35, wrap: bool = False) -> np.ndarray:
    """Feedback echo; with ``wrap`` the tail wraps around (seamless loops)."""
    d = int(delay * RATE)
    out = x.copy()
    tail = np.zeros(len(x) + d * 8)
    tail[:len(x)] = x
    for k in range(1, 8):
        tail[k * d:k * d + len(x)] += x * (feedback ** k)
    if wrap:
        out = tail[:len(x)].copy()
        rest = tail[len(x):]
        for start in range(0, len(rest), len(x)):
            seg = rest[start:start + len(x)]
            out[:len(seg)] += seg
        return out
    return tail[:len(x) + d * 3]


def note_hz(name: str) -> float:
    """'A4' -> 440 Hz; '-' (rest) -> 0."""
    if name in ("-", "", None):
        return 0.0
    names = {"C": -9, "C#": -8, "D": -7, "D#": -6, "E": -5, "F": -4, "F#": -3, "G": -2, "G#": -1, "A": 0,
             "A#": 1, "B": 2}
    letter = name[:-1]
    octave = int(name[-1])
    return 440.0 * 2 ** ((names[letter] + 12 * (octave - 4)) / 12)


# ── Output ───────────────────────────────────────────────────────────────────


def normalize(x: np.ndarray, peak: float = 0.89) -> np.ndarray:
    m = float(np.max(np.abs(x))) or 1.0
    return x * (peak / m)


def write_wav(path: str, samples: np.ndarray, channels: int = 1) -> None:
    """16-bit PCM; ``samples`` is (n,) mono or (n, 2) stereo in [-1, 1]."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    data = np.clip(samples, -1, 1)
    pcm = (data * 32767).astype("<i2")
    with wave.open(path, "wb") as w:
        w.setnchannels(channels)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(pcm.tobytes())


def write_copy_meta(path: str) -> None:
    meta = os.path.splitext(path)[0] + ".meta"
    with open(meta, "w") as f:
        f.write('{"toolchain": "copy", "sources": [{"role": "file", "path": "%s"}]}\n' % os.path.basename(path))


# ── Sequencer ────────────────────────────────────────────────────────────────


def voice(kind: str, pattern: Sequence[str], step: float, gain: float, duty: float = 0.5, attack=0.004,
          decay=0.08, sustain=0.5, release=0.04, vibrato: float = 0.0) -> np.ndarray:
    """Render a step pattern ('C4', '-' rest, '.' hold) to samples."""
    total = len(pattern) * step
    out = np.zeros(int(round(total * RATE)))
    i = 0
    while i < len(pattern):
        n = pattern[i]
        length = 1
        while i + length < len(pattern) and pattern[i + length] == ".":
            length += 1
        if n not in ("-", "."):
            dur = length * step
            f = note_hz(n)
            tt = t_axis(dur)
            fr = f * (1 + vibrato * np.sin(2 * np.pi * 5.5 * tt) * np.clip(tt / 0.15, 0, 1))
            s = osc(kind, fr, dur, duty) * env(dur, attack, decay, sustain, min(release, dur / 2)) * gain
            start = int(round(i * step * RATE))
            out[start:start + len(s)] += s[:len(out) - start]
        i += length
    return out


def drums(pattern: str, step: float, gain: float = 0.5) -> np.ndarray:
    """'k' kick, 's' snare, 'h' hat, '.' rest."""
    out = np.zeros(int(round(len(pattern) * step * RATE)))
    for i, ch in enumerate(pattern):
        if ch == ".":
            continue
        if ch == "k":
            dur = 0.18
            s = osc("sine", slide(120, 40, dur, 0.5), dur) * env(dur, 0.002, 0.05, 0.4, 0.12)
        elif ch == "s":
            dur = 0.14
            s = osc("noise", 9000, dur, seed=i) * env(dur, 0.001, 0.04, 0.3, 0.1) * 0.8
            s += osc("triangle", 190, dur) * env(dur, 0.001, 0.03, 0.0, 0.05) * 0.5
        else:
            dur = 0.05
            s = osc("noise", 11000, dur, seed=1000 + i) * env(dur, 0.001, 0.02, 0.0, 0.03) * 0.4
        start = int(round(i * step * RATE))
        seg = s[:len(out) - start] * gain
        out[start:start + len(seg)] += seg
    return out


def mix_stereo(parts: Iterable[Tuple[np.ndarray, float]]) -> np.ndarray:
    """(signal, pan -1..1) pairs -> (n, 2), equal-power panning."""
    parts = list(parts)
    n = max(len(p) for p, _ in parts)
    out = np.zeros((n, 2))
    for sig, pan in parts:
        a = (pan + 1) * math.pi / 4
        out[:len(sig), 0] += sig * math.cos(a)
        out[:len(sig), 1] += sig * math.sin(a)
    return out
