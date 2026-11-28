"""Items atlas: pickups and equipment icons (spec/25_genie_app_and_demos
DESIGN.md 5.4)."""

import math

from pixelkit import Canvas, atlas_dir, clear_dir, frame_name, write_atlas_meta

ATLAS = "items"


def heart(fill=1.0):
    c = Canvas(16, 16, base_row=15)
    shape = [(8, 14), (1, 7), (1, 4), (4, 1), (8, 4), (12, 1), (15, 4), (15, 7)]
    c.polygon(shape, "red" if fill > 0 else "stone", 0.6, height=4, strength=1.2, light=0.7)
    if 0 < fill < 1:
        c.shade[:, 8:][c.ramp[:, 8:] >= 0] = 0.15
    c.pixel(4, 4, "ui", 1.0, height=5)
    return c


def gem(color, frame=0):
    c = Canvas(16, 16, base_row=15)
    c.polygon([(8, 1), (14, 6), (8, 15), (2, 6)], color, 0.6, height=5, strength=2.0, light=0.8)
    c.line(2, 6, 14, 6, color, 0.85, 1)
    glint = [(5, 4), (8, 3), (11, 4), (8, 6)][frame % 4]
    c.pixel(*glint, "ui", 1.0, height=6)
    return c


def coin(frame):
    c = Canvas(16, 16, base_row=15)
    w = abs(math.cos(frame / 4 * math.pi)) * 6 + 1
    c.dome(8, 8, w, 6.5, "gold", 0.65, strength=1.6, light=0.7)
    if w > 3:
        c.rect(7, 5, 9, 11, "gold", 0.4, height=4)
    return c


def key():
    c = Canvas(16, 16, base_row=15)
    c.dome(5, 5, 4, 4, "gold", 0.65, strength=1.5)
    c.dome(5, 5, 1.6, 1.6, "gold", 0.1, height=1)
    c.capsule(7, 7, 14, 14, 1.4, "gold", 0.6)
    c.rect(11, 12, 13, 15, "gold", 0.55, height=1)
    return c


def potion():
    c = Canvas(16, 16, base_row=15)
    c.dome(8, 10, 5.5, 5, "red", 0.6, strength=1.2)
    c.rect(6, 2, 10, 6, "crystal", 0.6, height=2)
    c.rect(6, 1, 10, 3, "wood", 0.5, height=3)
    c.pixel(6, 8, "ui", 1.0, height=6)
    return c


def bomb():
    c = Canvas(16, 16, base_row=15)
    c.dome(8, 10, 6, 5.5, "stone", 0.25, strength=1.6)
    c.capsule(10, 5, 13, 2, 1, "wood", 0.5)
    c.pixel(13, 1, "flame", 1.0)
    c.pixel(6, 7, "ui", 0.8, height=6)
    return c


def sword():
    c = Canvas(16, 16, base_row=15)
    c.capsule(3, 13, 12, 4, 1.3, "steel", 0.8, strength=1.8)
    c.capsule(2, 10, 6, 14, 1.1, "gold", 0.6)
    c.capsule(1, 15, 3, 13, 1.2, "wood", 0.45)
    return c


def shield():
    c = Canvas(16, 16, base_row=15)
    c.polygon([(2, 2), (14, 2), (14, 9), (8, 15), (2, 9)], "blue", 0.55, height=4, strength=1.4)
    c.polygon([(7, 4), (9, 4), (9, 11), (7, 11)], "gold", 0.7, height=5)
    return c


def build():
    out = atlas_dir(ATLAS)
    clear_dir(out)

    def save(c, name):
        c.save(out, name, depth_mode="flat", depth_budget=0)

    save(heart(1.0), "heart")
    save(heart(0.5), "heart-half")
    save(heart(0.0), "heart-empty")
    for color in ("slime", "crystal", "red"):
        name = {"slime": "gem-green", "crystal": "gem-blue", "red": "gem-red"}[color]
        save(gem(color), name)
        for f in range(4):
            save(gem(color, f), frame_name(name, "glint", f + 1))
    for f in range(4):
        save(coin(f), frame_name("coin", "spin", f + 1))
    save(coin(0), "coin")
    save(key(), "key")
    save(potion(), "potion")
    save(bomb(), "bomb")
    save(sword(), "sword")
    save(shield(), "shield")
    write_atlas_meta(ATLAS, page_size=512)
