"""The magic portal clip (spec/26_genie_app_and_demos DESIGN.md 5.6): a
4 s loop in video_component's "Grid2x2" packed layout -- top-left colour,
top-right alpha mask, bottom-left normal map, bottom-right unused (black;
it held depth before spec/28_unified_deferred_rendering) -- with a
hum audio track, encoded as Ogg Theora + Vorbis (the only video format genie
plays, spec/16_video) by the ffmpeg CLI (developer-time only)."""

import math
import os
import shutil
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, ".."))
sys.path.insert(0, os.path.join(HERE, "..", "audio"))

from pixelkit import ASSETS, Canvas  # noqa: E402
from synth import RATE, normalize, osc, write_copy_meta, write_wav  # noqa: E402

CELL = 256
FPS = 24
SECONDS = 4


def frame(i: int) -> Canvas:
    t = i / (FPS * SECONDS)
    c = Canvas(CELL, CELL)
    cx = cy = CELL / 2
    c.dome(cx, cy, 120, 120, "stone", 0.5, height=24, strength=1.6)          # ring
    yy, xx = np.mgrid[0:CELL, 0:CELL]
    dx, dy = xx + 0.5 - cx, yy + 0.5 - cy
    r = np.hypot(dx, dy)
    a = np.arctan2(dy, dx)
    inner = r < 96
    swirl = np.sin(a * 3 + r * 0.09 - t * 2 * math.pi * 2) * 0.5 + 0.5
    ramp_mix = swirl > 0.5
    c.paint(inner & ramp_mix, "crystal", 0.45 + 0.5 * swirl, 4 + 6 * swirl, 0.6, emit=True)
    c.paint(inner & ~ramp_mix, "purple", 0.3 + 0.6 * swirl, 2 + 6 * swirl, 0.6, emit=True)
    for k in range(8):                                                       # runes on the ring
        ang = k / 8 * 2 * math.pi + t * 2 * math.pi / 8
        c.dome(cx + math.cos(ang) * 108, cy + math.sin(ang) * 108, 5, 5, "gold", 0.6 + 0.3 * math.sin(
            t * 2 * math.pi + k), height=28, emit=True)
    return c


def build():
    if not shutil.which("ffmpeg"):
        print("[video] ffmpeg not found; skipped")
        return
    out_dir = os.path.join(ASSETS, "video")
    os.makedirs(out_dir, exist_ok=True)
    hum_path = os.path.join(out_dir, "portal-hum.wav")
    t = np.arange(RATE * SECONDS) / RATE
    hum = sum(osc("sine", f, SECONDS) * g for f, g in ((110, 0.5), (110.8, 0.5), (220, 0.3), (330.4, 0.15)))
    hum = hum * (0.75 + 0.25 * np.sin(2 * np.pi * t / SECONDS * 2))
    write_wav(hum_path, normalize(hum, 0.7))
    path = os.path.join(out_dir, "portal.ogv")
    cmd = ["ffmpeg", "-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{CELL * 2}x{CELL * 2}",
           "-r", str(FPS), "-i", "-", "-i", hum_path, "-c:v", "libtheora", "-q:v", "9",
           "-pix_fmt", "yuv420p", "-threads", "1", "-g", str(FPS), "-c:a", "libvorbis", "-q:a", "4",
           "-fflags", "+bitexact", "-flags:v", "+bitexact", "-flags:a", "+bitexact", "-map_metadata", "-1",
           "-shortest", path]
    proc = subprocess.Popen(cmd, stdin=subprocess.PIPE)
    for i in range(FPS * SECONDS):
        c = frame(i)
        rgba = c.colors(outline=False)
        img = np.zeros((CELL * 2, CELL * 2, 3), dtype=np.uint8)
        img[:CELL, :CELL] = rgba[..., :3]
        img[:CELL, CELL:] = rgba[..., 3:4]                      # mask (grayscale)
        img[CELL:, :CELL] = c.normals(outline=False)[..., :3]
        # Bottom-right cell unused (zeros): genie no longer reads depth.
        proc.stdin.write(img.tobytes())
    proc.stdin.close()
    if proc.wait() != 0:
        raise SystemExit("[video] ffmpeg failed")
    os.remove(hum_path)
    write_copy_meta(path)
    print(f"[video] {path} ({os.path.getsize(path) // 1024} KiB)")
