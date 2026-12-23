"""Environment atlas: trees, props, buildings, interactive objects
(spec/26_genie_app_and_demos DESIGN.md 5.4).

Glowing parts (flames, crystal light) are separate sprites so a scene can
give them their own emissive object: genie's emissive is per object.
"""

import math

import numpy as np

from pixelkit import Canvas, atlas_dir, clear_dir, frame_name, rng, value_noise, write_atlas_meta

ATLAS = "environment"


def _shadow(c: Canvas, cx, cy, rx, ry=None):
    c.dome(cx, cy, rx, ry or max(2, rx * 0.25), "foliage", shade=0.0, height=0.3, light=0)


def _foliage_texture(c: Canvas, seed: str, rows: int, levels=4, amount=0.32):
    m = (c.ramp == c._ramp_ids["foliage"]) & (np.arange(c.h)[:, None] < rows) & (c.shade > 0.05)
    c.texture(m, "foliage", c.shade, amount, value_noise(c.w, c.h, 7, seed), levels=levels)


def oak(variant=0) -> Canvas:
    c = Canvas(96, 128, base_row=122)
    _shadow(c, 48, 123, 26, 6)
    c.capsule(48, 121, 48, 74, 7, "wood", 0.45, strength=1.5)
    c.capsule(48, 121, 39, 125, 4, "wood", 0.35)
    c.capsule(48, 121, 58, 125, 4, "wood", 0.35)
    r = rng("oak", variant)
    blobs = [(48, 58, 34), (28, 66, 20), (68, 64, 21), (38, 38, 22), (60, 34, 20), (48, 24, 17)]
    for x, y, rad in blobs:
        jx, jy = r.integers(-3, 4, 2)
        c.dome(x + jx, y + jy, rad, rad * 0.9, "foliage", 0.55, strength=0.8)
    _foliage_texture(c, f"oak{variant}", 98)
    return c


def pine() -> Canvas:
    c = Canvas(64, 128, base_row=122)
    _shadow(c, 32, 123, 18, 5)
    c.capsule(32, 121, 32, 96, 5, "wood", 0.4, strength=1.5)
    for i, (y, w) in enumerate([(98, 30), (78, 25), (58, 20), (38, 14), (20, 8)]):
        c.polygon([(32 - w, y), (32 + w, y), (32, y - 34)], "foliage", 0.42 + i * 0.05, height=6, strength=0.9)
    _foliage_texture(c, "pine", 100, amount=0.25)
    return c


def bush(variant=0) -> Canvas:
    c = Canvas(48, 40, base_row=37)
    _shadow(c, 24, 37, 18, 3)
    for x, y, rad in [(16, 26, 11), (32, 26, 11), (24, 18, 12)]:
        c.dome(x, y, rad, rad * 0.85, "foliage", 0.55, strength=0.8)
    _foliage_texture(c, f"bush{variant}", 40)
    if variant == 1:  # berries
        r = rng("berries")
        for _ in range(7):
            c.dome(int(r.integers(10, 38)), int(r.integers(12, 32)), 1.6, 1.6, "red", 0.7, height=2)
    return c


def rock(size: str) -> Canvas:
    w, h = (32, 24) if size == "small" else (64, 48)
    c = Canvas(w, h, base_row=h - 3)
    _shadow(c, w / 2, h - 3, w * 0.42)
    k = w / 64
    pts = [(6 * k, 40 * k), (10 * k, 18 * k), (24 * k, 6 * k), (44 * k, 8 * k), (58 * k, 22 * k), (60 * k, 42 * k)]
    c.polygon(pts, "stone", 0.5, height=14 * k, strength=1.8, light=0.7)
    c.line(24 * k, 14 * k, 30 * k, 30 * k, "stone", 0.3, 1)
    return c


def flowers(frame: int) -> Canvas:
    c = Canvas(32, 32, base_row=30)
    sway = [0, 1][frame]
    r = rng("flowerbed")
    for i in range(6):
        x = 4 + i * 5 + int(r.integers(-1, 2))
        top = 12 + int(r.integers(0, 8))
        c.line(x, 30, x + sway, top, "grass", 0.4, 1, height=2)
        ramp = ["red", "gold", "purple"][i % 3]
        c.dome(x + sway, top, 2.5, 2.5, ramp, 0.7, height=3)
        c.pixel(x + sway, top, "gold", 0.95)
    return c


def fence() -> Canvas:
    c = Canvas(64, 40, base_row=37)
    for x in (6, 32, 58):
        c.box(x - 3, 8, x + 3, 38, "wood", 0.55, bevel=1, height=3, front=4)
    for y in (16, 27):
        c.box(2, y, 62, y + 4, "wood", 0.62, bevel=1, height=2)
    return c


def sign() -> Canvas:
    c = Canvas(40, 48, base_row=46)
    _shadow(c, 20, 46, 9)
    c.box(17, 22, 23, 47, "wood", 0.45, bevel=1, height=3)
    c.box(4, 6, 36, 26, "wood", 0.62, bevel=2, height=4, front=3)
    for y in (12, 17):
        c.line(9, y, 31, y, "wood", 0.25, 1)
    return c


def house() -> Canvas:
    c = Canvas(192, 192, base_row=186)
    _shadow(c, 96, 186, 86, 8)
    c.box(22, 92, 170, 188, "sand", 0.62, bevel=2, height=4, front=0)        # plaster wall
    for x in (22, 168):
        c.box(x, 92, x + 4, 188, "wood", 0.4, bevel=1, height=5)             # beams
    c.box(22, 120, 170, 124, "wood", 0.4, bevel=1, height=5)
    for wx in (44, 128):                                                       # windows
        c.box(wx, 132, wx + 22, 154, "wood", 0.35, bevel=1, height=3)
        c.rect(wx + 3, 135, wx + 19, 151, "water", 0.35, height=1)
        c.line(wx + 11, 135, wx + 11, 151, "wood", 0.35, 1)
    c.box(82, 136, 110, 188, "wood", 0.45, bevel=2, height=3)                 # door frame
    # Roof: a big gable seen from 3/4, shingles as rows.
    roof = [(6, 104), (186, 104), (164, 26), (28, 26)]
    m = c.polygon(roof, "brick", 0.55, height=24, strength=1.2)
    yy = np.arange(c.h)[:, None] * np.ones((1, c.w))
    c.shade[m & (yy.astype(int) % 8 == 0)] -= 0.25
    c.box(80, 30, 112, 70, "stone", 0.45, bevel=2, height=10)                 # chimney
    c.base_row = 186
    return c


def well() -> Canvas:
    c = Canvas(64, 72, base_row=68)
    _shadow(c, 32, 68, 26)
    c.dome(32, 52, 24, 14, "stone", 0.5, height=8, strength=1.6)
    c.dome(32, 48, 17, 9, "water", 0.25, height=2)
    for x in (12, 52):
        c.box(x - 2, 6, x + 2, 52, "wood", 0.45, bevel=1, height=3)
    c.polygon([(4, 12), (60, 12), (52, 2), (12, 2)], "brick", 0.5, height=4)
    return c


def statue() -> Canvas:
    c = Canvas(48, 96, base_row=92)
    _shadow(c, 24, 92, 18)
    c.box(6, 70, 42, 94, "stone", 0.45, bevel=2, height=6, front=8)
    c.capsule(24, 70, 24, 40, 9, "stone", 0.6, strength=1.6)
    c.dome(24, 28, 9, 10, "stone", 0.65, strength=1.6)
    c.capsule(15, 45, 8, 22, 3, "stone", 0.55, strength=1.6)
    c.dome(8, 18, 5, 5, "crystal", 0.7)
    return c


def pillar() -> Canvas:
    c = Canvas(32, 96, base_row=92)
    _shadow(c, 16, 92, 14)
    c.box(3, 84, 29, 94, "stone", 0.45, bevel=2, height=4)
    c.capsule(16, 86, 16, 14, 10, "stone", 0.58, strength=1.6)
    c.box(3, 4, 29, 14, "stone", 0.5, bevel=2, height=4)
    return c


def chest(frame: int) -> Canvas:
    """Frames 1..3: closed, ajar, open."""
    c = Canvas(40, 40, base_row=37)
    _shadow(c, 20, 37, 16)
    c.box(4, 18, 36, 38, "wood", 0.55, bevel=2, height=6, front=8)
    c.rect(4, 26, 36, 28, "gold", 0.6, height=6)
    if frame == 1:
        c.box(4, 8, 36, 20, "wood", 0.65, bevel=2, height=7)
        c.box(17, 16, 23, 24, "gold", 0.7, bevel=1, height=7)
    else:
        lift = 6 if frame == 2 else 12
        c.box(4, 8 - lift // 2, 36, 16 - lift // 2, "wood", 0.4, bevel=1, height=4)
        c.rect(7, 18, 33, 22, "gold", 0.95 if frame == 3 else 0.6, height=5)
    return c


def pot() -> Canvas:
    c = Canvas(32, 32, base_row=30)
    _shadow(c, 16, 30, 11)
    c.dome(16, 20, 11, 10, "brick", 0.55, strength=1.4)
    c.dome(16, 10, 6, 2.5, "brick", 0.3, height=3)
    return c


def barrel() -> Canvas:
    c = Canvas(32, 40, base_row=38)
    _shadow(c, 16, 38, 12)
    c.capsule(16, 30, 16, 12, 11, "wood", 0.55, strength=1.3)
    for y in (14, 28):
        c.rect(5, y, 27, y + 2, "steel", 0.45, height=11)
    c.dome(16, 9, 10, 4, "wood", 0.65, height=2)
    return c


def crate() -> Canvas:
    c = Canvas(32, 32, base_row=31)
    c.box(3, 6, 29, 31, "wood", 0.62, bevel=3, height=5, front=8, front_shade=0.42, strength=1.4)
    for y in (12, 18):
        c.line(4, y, 28, y, "wood", 0.3, 1)
    c.line(4, 7, 28, 22, "wood", 0.38, 2)
    return c


def plate(frame: int) -> Canvas:
    """Pressure plate, frame 1 up, 2 pressed."""
    c = Canvas(32, 32, base_row=31)
    c.box(2, 4, 30, 30, "stone", 0.35, bevel=2, height=2)
    h = 3 if frame == 1 else 0.5
    c.box(6, 8, 26, 26, "stone", 0.6 if frame == 1 else 0.45, bevel=2, height=h, z=1)
    return c


def lever(frame: int) -> Canvas:
    """Frame 1 left (off), 2 right (on)."""
    c = Canvas(32, 32, base_row=30)
    c.box(8, 20, 24, 31, "stone", 0.5, bevel=2, height=4, front=3)
    tip = (6, 4) if frame == 1 else (26, 4)
    c.capsule(16, 21, tip[0], tip[1], 1.6, "wood", 0.55, z=4)
    c.dome(tip[0], tip[1], 3, 3, "red" if frame == 1 else "slime", 0.65, z=4)
    return c


def door(frame: int) -> Canvas:
    """Dungeon door, frames 1 (closed) .. 3 (open)."""
    c = Canvas(64, 64, base_row=63)
    c.box(0, 0, 64, 64, "stone", 0.45, bevel=3, height=6, front=0)
    c.rect(10, 12, 54, 64, "stone", 0.12, height=0)
    open_px = [0, 12, 22][frame - 1]
    for side in (0, 1):
        x0 = 10 + (22 - open_px) * 0 if side == 0 else 32 + open_px
        x1 = 32 - open_px if side == 0 else 54
        if x1 - x0 >= 2:
            c.box(x0, 12, x1, 64, "wood", 0.5, bevel=1, height=3)
            c.rect(x0 + 1, 30, x1 - 1, 33, "steel", 0.5, height=3)
    return c


def crystal() -> Canvas:
    c = Canvas(32, 48, base_row=45)
    _shadow(c, 16, 45, 12)
    for (x, top, w) in [(16, 4, 7), (8, 18, 5), (24, 14, 5)]:
        c.polygon([(x - w, 44), (x - w, top + 8), (x, top), (x + w, top + 8), (x + w, 44)], "crystal", 0.65,
                  height=5, strength=1.8, light=0.8)
    return c


def brazier() -> Canvas:
    c = Canvas(32, 40, base_row=38)
    _shadow(c, 16, 38, 11)
    c.capsule(16, 37, 16, 22, 3, "steel", 0.4)
    c.dome(16, 20, 13, 6, "steel", 0.55, strength=1.6)
    c.dome(16, 18, 10, 3.5, "dirt", 0.15, height=2)
    return c


def torch_post() -> Canvas:
    c = Canvas(16, 48, base_row=46)
    _shadow(c, 8, 46, 5)
    c.capsule(8, 46, 8, 14, 2.2, "wood", 0.45)
    c.dome(8, 13, 4, 3, "steel", 0.5)
    return c


def flame(frame: int, size: int = 16, tall: float = 1.0) -> Canvas:
    """Torch/campfire flame, 4 frames, drawn flat (it is emissive)."""
    c = Canvas(size, size * 2, base_row=size * 2 - 1)
    t = frame / 4 * 2 * math.pi
    cx = size / 2
    for i, (ramp, sh, k) in enumerate([("lava", 0.5, 1.0), ("flame", 0.6, 0.72), ("flame", 0.95, 0.42)]):
        h = size * 1.7 * tall * k
        w = size * 0.42 * k
        sway = math.sin(t + i) * size * 0.08
        pts = [(cx - w, size * 2 - 2), (cx + w, size * 2 - 2), (cx + w * 0.6 + sway, size * 2 - 2 - h * 0.55),
               (cx + sway * 2, size * 2 - 2 - h), (cx - w * 0.6 + sway, size * 2 - 2 - h * 0.55)]
        c.polygon(pts, ramp, sh, height=1, bulge=False, emit=True)
    return c


def campfire_logs() -> Canvas:
    c = Canvas(48, 32, base_row=28)
    c.dome(24, 26, 20, 5, "stone", 0.35, height=2)
    c.capsule(8, 26, 38, 20, 4, "wood", 0.45)
    c.capsule(40, 27, 10, 20, 4, "wood", 0.4)
    for x in (6, 16, 32, 42):
        c.dome(x, 28, 4, 3, "stone", 0.5, height=3)
    return c


# ── Build ────────────────────────────────────────────────────────────────────


# Base images that stand on the ground: their atlas pivot is at their feet.
STANDING = ("barrel", "brazier", "bush", "bush-berries", "campfire", "chest", "crate", "crystal", "fence", "house",
            "lever", "oak", "oak-b", "pillar", "pine", "pot", "rock-large", "rock-small", "sign", "statue", "torch",
            "well")


def build() -> None:
    out = atlas_dir(ATLAS)
    clear_dir(out)

    def save(c, name):
        c.save(out, name)

    save(oak(0), "oak")
    save(oak(1), "oak-b")
    save(pine(), "pine")
    save(bush(0), "bush")
    save(bush(1), "bush-berries")
    save(rock("small"), "rock-small")
    save(rock("large"), "rock-large")
    for f in (0, 1):
        save(flowers(f), frame_name("flowers", "sway", f + 1))
    save(fence(), "fence")
    save(sign(), "sign")
    save(house(), "house")
    save(well(), "well")
    save(statue(), "statue")
    save(pillar(), "pillar")
    for f in (1, 2, 3):
        save(chest(f), frame_name("chest", "open", f))
        save(door(f), frame_name("door", "open", f))
    save(chest(1), "chest")
    save(door(1), "door")
    save(pot(), "pot")
    save(barrel(), "barrel")
    save(crate(), "crate")
    for f in (1, 2):
        save(plate(f), frame_name("plate", "press", f))
        save(lever(f), frame_name("lever", "pull", f))
    save(plate(1), "plate")
    save(lever(1), "lever")
    save(crystal(), "crystal")
    save(brazier(), "brazier")
    save(torch_post(), "torch")
    save(campfire_logs(), "campfire")
    for f in range(4):
        save(flame(f), frame_name("flame", "burn", f + 1))
        save(flame(f, size=24, tall=1.2), frame_name("bonfire", "burn", f + 1))
    # Standing props sort by their feet (spec/27_sprite_sorting); flat or
    # floating images (flowers, plate, door, flame, bonfire) keep the centre.
    write_atlas_meta(ATLAS, feet=STANDING, colliders=[{"image": "barrel", "box_px": [0, 31, 32, 9]}],
                     # Light occluders (docs/occlusion.md).
                     occluders=[{"image": "barrel", "box_px": [3, 0, 26, 40]},
                                {"image": "crate", "box_px": [3, 20, 26, 10]}])
