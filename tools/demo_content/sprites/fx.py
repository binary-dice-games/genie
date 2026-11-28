"""FX atlas: particle sprites, explosion, splash, sparkle, hit flash and
projectiles (spec/25_genie_app_and_demos DESIGN.md 5.4).

Particles render unlit after the lighting pass, so most of these are flat
(emissive-style) sprites with flat normals.
"""

import math

from pixelkit import Canvas, atlas_dir, clear_dir, frame_name, rng, write_atlas_meta

ATLAS = "fx"


def _flat(c):
    c.emit[c.ramp >= 0] = True
    return c


def blob(size, ramp, shade, soft=True):
    c = Canvas(size, size)
    r = size / 2 - 1
    c.dome(size / 2, size / 2, r, r, ramp, shade, emit=True)
    if soft:
        c.dome(size / 2 - r * 0.25, size / 2 - r * 0.25, r * 0.45, r * 0.45, ramp, min(1.0, shade + 0.3), emit=True)
    return c


def smoke(size, seed):
    c = Canvas(size, size)
    r = rng("smoke", seed)
    for _ in range(5):
        x, y = size / 2 + r.normal(0, size / 8, 2)
        rad = size * (0.18 + 0.12 * r.random())
        c.dome(x, y, rad, rad, "stone", 0.45 + 0.25 * r.random(), emit=True)
    return c


def spark():
    c = Canvas(8, 8)
    c.line(1, 4, 7, 4, "flame", 0.95, 1.5, emit=True)
    c.line(4, 1, 4, 7, "flame", 0.8, 1, emit=True)
    c.pixel(4, 4, "ui", 1.0, emit=True)
    return c


def leaf(variant):
    c = Canvas(8, 8)
    ramp = ["grass", "gold", "wood"][variant]
    c.polygon([(1, 6), (3, 2), (7, 1), (5, 5)], ramp, 0.6, bulge=False, emit=True)
    c.line(1, 6, 6, 2, ramp, 0.35, 1, emit=True)
    return c


def raindrop():
    c = Canvas(4, 12)
    c.line(2, 1, 2, 11, "water", 0.85, 1.2, emit=True)
    return c


def sparkle(frame):
    c = Canvas(16, 16)
    k = [0.3, 0.7, 1.0, 0.5][frame]
    L = 2 + 5 * k
    c.line(8 - L, 8, 8 + L, 8, "crystal", 0.95, 1, emit=True)
    c.line(8, 8 - L, 8, 8 + L, "crystal", 0.95, 1, emit=True)
    c.dome(8, 8, 1.5 + k, 1.5 + k, "ui", 1.0, emit=True)
    return c


def explosion(frame):
    c = Canvas(64, 64)
    t = (frame + 1) / 6
    r = 8 + 22 * t
    if t < 0.9:
        c.dome(32, 32, r, r, "lava", 0.55, emit=True)
        c.dome(32, 32, r * (1 - t), r * (1 - t), "flame", 0.95, emit=True)
    rr = rng("explosion")
    for k in range(10):
        a = k / 10 * 2 * math.pi + rr.random()
        d = r * (0.7 + 0.4 * t)
        c.dome(32 + math.cos(a) * d, 32 + math.sin(a) * d, 5 * (1 - t) + 3 * t, 5 * (1 - t) + 3 * t,
               "stone" if t > 0.5 else "flame", 0.4 + 0.4 * (1 - t), emit=True)
    return c


def splash(frame):
    c = Canvas(32, 24)
    t = (frame + 1) / 4
    c.dome(16, 20, 4 + 10 * t, 2 + 2 * t, "water", 0.8 - 0.3 * t, emit=True)
    c.dome(16, 20, 2 + 8 * t, 1 + 1.5 * t, "water", 0.3, emit=True)
    for k in (-1, 1):
        c.dome(16 + k * (4 + 6 * t), 18 - 10 * math.sin(math.pi * t), 1.5, 1.5, "water", 0.9, emit=True)
    return c


def hit():
    c = Canvas(24, 24)
    for k in range(8):
        a = k / 8 * 2 * math.pi
        c.line(12 + math.cos(a) * 3, 12 + math.sin(a) * 3, 12 + math.cos(a) * 11, 12 + math.sin(a) * 11,
               "ui", 0.95, 1.4, emit=True)
    return c


def arrow():
    c = Canvas(24, 8)
    c.line(2, 4, 20, 4, "wood", 0.55, 1.4)
    c.polygon([(19, 1), (23, 4), (19, 7)], "steel", 0.7, height=1)
    c.polygon([(1, 2), (5, 4), (1, 6)], "red", 0.6, height=1)
    return c


def seed():
    c = Canvas(12, 12)
    c.dome(6, 6, 4.5, 4.5, "slime", 0.55, strength=1.2)
    c.dome(5, 5, 1.5, 1.5, "slime", 1.0, height=5)
    return c


def fireball(frame):
    c = Canvas(24, 24)
    a = frame / 4 * 2 * math.pi
    c.polygon([(4, 12 + 3 * math.sin(a)), (12, 6), (20, 12), (12, 18)], "lava", 0.55, bulge=False, emit=True)
    c.dome(14, 12, 6, 6, "flame", 0.8, emit=True)
    c.dome(15, 11, 3, 3, "ui", 1.0, emit=True)
    return c


def build():
    out = atlas_dir(ATLAS)
    clear_dir(out)

    def save(c, name, mode="flat"):
        c.save(out, name, outline=False, depth_mode=mode, depth_budget=0)

    save(blob(8, "flame", 0.8), "flame")
    save(blob(4, "flame", 0.95, soft=False), "ember")
    save(spark(), "spark")
    for i, size in enumerate((8, 12, 16, 24)):
        save(smoke(size, i), f"smoke-{i + 1}")
    for v in range(3):
        save(leaf(v), f"leaf-{v + 1}")
    save(raindrop(), "raindrop")
    save(blob(6, "stone", 0.7, soft=False), "dust")
    save(blob(12, "crystal", 0.85), "orb")
    save(hit(), "hit")
    for f in range(4):
        save(sparkle(f), frame_name("sparkle", "twinkle", f + 1))
        save(splash(f), frame_name("splash", "burst", f + 1))
        save(fireball(f), frame_name("fireball", "fly", f + 1))
    save(sparkle(2), "sparkle")
    save(splash(1), "splash")
    for f in range(6):
        save(explosion(f), frame_name("explosion", "burst", f + 1))
    save(explosion(1), "explosion")
    save(fireball(0), "fireball")
    a = arrow()
    a.save(out, "arrow", outline=True, depth_mode="flat", depth_budget=0)
    seed().save(out, "seed", outline=True, depth_mode="flat", depth_budget=0)
    write_atlas_meta(ATLAS, page_size=1024)
