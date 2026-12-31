#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Draws the art the kit does not have: the floor faces of its blocks and
platforms, seen from above (docs/ART_GUIDE.md section 4), and the controls for
touch screens (section 7).

    python tools/make_art.py          writes art/own/floors.png, the dot of the
                                      particles and assets/textures/touch/

All of it is drawn here from scratch, in the colors of the kit.
Needs Pillow.
"""

import os

from PIL import Image

T = 16
NIGHT = "#211f30"


def rgb(color):
    return tuple(bytes.fromhex(color[1:])) + (255,)


class Tile:
    def __init__(self, fill):
        self.image = Image.new("RGBA", (T, T), rgb(fill))

    def dot(self, x, y, color):
        """One pixel; what leaves the tile comes in on the other side."""
        self.image.putpixel((x % T, y % T), rgb(color))

    def box(self, x, y, w, h, color):
        for j in range(h):
            for i in range(w):
                self.dot(x + i, y + j, color)

    def frame(self, x, y, w, h, light, dark):
        """A raised edge: light from the upper left."""
        self.box(x, y, w, 1, light)
        self.box(x, y, 1, h, light)
        self.box(x, y + h - 1, w, 1, dark)
        self.box(x + w - 1, y, 1, h, dark)

    def picture(self, x, y, rows, colors):
        for j, row in enumerate(rows):
            for i, c in enumerate(row):
                if c != ".":
                    self.dot(x + i, y + j, colors[c])


# ── Grass: repeats in both directions, no outline ────────────────────────────

COOL = {"base": "#30b173", "light": "#64d88c", "dark": "#1c8c82", "petal": "#d8e1e4", "heart": "#1c8c82"}
WARM = {"base": "#72a11d", "light": "#a4cc42", "dark": "#28860f", "petal": "#e1ca33", "heart": "#a14744"}

BLADES = ["l.l", "dld", ".d."]
FLOWER = [".pp..", ".pppp", "pphpp", "pppp.", "..pp."]
STAR = [".p..", ".ppp", "ppp.", "..p."]
BUD = ["pp", "pp"]


def grass(palette, blades, plants):
    tile = Tile(palette["base"])
    colors = {"l": palette["light"], "d": palette["dark"], "p": palette["petal"], "h": palette["heart"]}
    for x, y in blades:
        tile.picture(x, y, BLADES, colors)
    for x, y, plant in plants:
        # A shadow below and right lifts it off the ground.
        shadow = {"p": palette["dark"], "h": palette["dark"]}
        tile.picture(x, y + 1, plant, shadow)
        tile.picture(x, y, plant, colors)
    return tile


def grasses(palette):
    return [
        grass(palette, [(2, 3), (10, 1), (6, 9), (13, 11)], []),
        grass(palette, [(1, 1), (12, 3), (3, 11), (11, 12)], [(5, 5, FLOWER), (13, 8, BUD)]),
        grass(palette, [(9, 2), (1, 7), (12, 13)], [(3, 1, STAR), (7, 8, FLOWER), (14, 6, BUD)]),
        grass(palette, [(4, 2), (11, 6), (2, 12)], [(13, 1, BUD), (7, 10, STAR)]),
    ]


# ── Blocks: each tile is one block, like the kit's fronts ────────────────────

def crate():
    """The lid: the frame of the crate's side around three boards."""
    tile = Tile(NIGHT)
    tile.box(1, 1, 14, 14, "#b96e54")
    tile.frame(1, 1, 14, 14, "#cf9e6e", "#963f3e")
    tile.box(3, 3, 10, 10, NIGHT)
    for y in (4, 7, 10):
        tile.box(4, y, 8, 2, "#ce8b16")
        tile.box(4, y + 1, 8, 1, "#ba570b")
    for x, y in ((2, 2), (13, 2), (2, 13), (13, 13)):
        tile.dot(x, y, NIGHT)
    return tile


def crate_dark():
    """The same lid without gold, for a calmer row between the others."""
    tile = Tile(NIGHT)
    tile.box(1, 1, 14, 14, "#963f3e")
    tile.frame(1, 1, 14, 14, "#b96e54", "#843346")
    for y in (4, 8, 12):
        tile.box(2, y, 12, 1, "#843346")
    for x, y in ((3, 2), (12, 2), (3, 6), (12, 6), (3, 10), (12, 10)):
        tile.dot(x, y, NIGHT)
    return tile


def stone_block():
    tile = Tile(NIGHT)
    tile.box(1, 1, 14, 14, "#858d99")
    tile.frame(1, 1, 14, 14, "#d8e1e4", "#62677a")
    tile.box(4, 4, 8, 8, "#62677a")
    tile.frame(4, 4, 8, 8, "#48475b", "#afbbc3")
    tile.box(6, 6, 4, 4, "#858d99")
    tile.frame(6, 6, 4, 4, "#afbbc3", "#48475b")
    return tile


def pillar_cap(piece):
    """A slab of the pillar's light stone, @p piece of a row of slabs."""
    tile = Tile("#afbbc3")
    tile.box(0, 0, T, 1, NIGHT)
    tile.box(0, 15, T, 1, NIGHT)
    tile.box(0, 1, T, 1, "#d8e1e4")
    tile.box(0, 14, T, 1, "#858d99")
    tile.box(0, 4, T, 1, "#858d99")
    tile.box(0, 11, T, 1, "#858d99")
    if piece == 0:  # the joint of two slabs
        tile.box(0, 1, 1, 14, NIGHT)
        tile.box(1, 1, 1, 13, "#d8e1e4")
        tile.box(15, 2, 1, 13, "#858d99")
        for x, y in ((3, 6), (11, 6)):  # the pillar's studs
            tile.box(x, y, 3, 3, "#d8e1e4")
            tile.dot(x + 1, y + 1, "#48475b")
            tile.box(x, y + 3, 3, 1, "#62677a")
    else:
        tile.picture(4, 6, ["ddd.dddd", "........", "dd.ddd.d", "........"], {"d": "#858d99"})
    return tile


def tread_plate():
    """Factory floor: metal with raised marks against slipping."""
    tile = Tile("#858d99")
    for y in range(0, T, 4):
        for x in range(0, T, 8):
            shift = 4 if y % 8 else 0
            rows = ["..l", ".ld", "ld."] if y % 8 else ["l..", "dl.", ".dl"]
            tile.picture(x + shift + 1, y, rows, {"l": "#d8e1e4", "d": "#62677a"})
    return tile


def hazard_plate():
    """The factory's edge: the yellow and black stripe of its front."""
    tile = Tile("#afbbc3")
    tile.box(0, 0, T, 1, "#d8e1e4")
    tile.box(0, 5, T, 1, "#62677a")
    for y in range(6, 14):
        for x in range(T):
            yellow = (x + y) % 8 < 4
            edge = y in (6, 13)
            tile.dot(x, y, ("#ce8b16" if edge else "#e1ca33") if yellow else (NIGHT if edge else "#48475b"))
    tile.box(0, 14, T, 1, "#d8e1e4")
    tile.box(0, 15, T, 1, "#858d99")
    return tile


def metal_plate():
    tile = Tile(NIGHT)
    tile.box(1, 1, 14, 14, "#afbbc3")
    for y in range(2, 14):  # two reflections
        for x in range(2, 14):
            if (x + y) % 14 in (3, 4, 5, 6) or (x + y) % 14 == 8:
                tile.dot(x, y, "#d8e1e4")
    tile.frame(1, 1, 14, 14, "#d8e1e4", "#858d99")
    for x, y in ((3, 3), (11, 3), (3, 11), (11, 11)):
        tile.box(x, y, 2, 2, "#62677a")
        tile.dot(x, y, "#ffffff")
    return tile


def gem_block():
    """A cut stone from above: a flat table and four slopes."""
    tile = Tile(NIGHT)
    for y in range(1, 15):
        for x in range(1, 15):
            left, top, right, bottom = x - 1, y - 1, 14 - x, 14 - y
            near = min(left, top, right, bottom)
            if near >= 4:
                color = "#64d88c"
            elif near == 3:
                color = "#b1f6b8"
            elif near == top:
                color = "#b1f6b8" if near == 0 else "#64d88c"
            elif near == left:
                color = "#30b173"
            elif near == right:
                color = "#30b173"
            else:
                color = "#1c8c82"
            tile.dot(x, y, color)
    tile.picture(5, 5, ["ww..", "w...", "...d", "..dd"], {"w": "#ffffff", "d": "#30b173"})
    return tile


# ── Thin platforms: their boards run from left to right ──────────────────────

def boards():
    tile = Tile("#b96e54")
    for y, joint in ((0, 0), (5, 9), (10, 4)):
        height = 6 if y == 10 else 5
        tile.box(0, y, T, 1, "#cf9e6e")
        tile.box(0, y + height - 2, T, 1, "#963f3e")
        tile.box(0, y + height - 1, T, 1, NIGHT)
        tile.box(joint, y, 1, height, NIGHT)
        tile.dot(joint + 2, y + 1, "#843346")
        tile.dot(joint - 2, y + 1, "#843346")
        tile.box(joint + 6, y + 2, 3, 1, "#963f3e")
    return tile


def grating():
    tile = Tile("#afbbc3")
    tile.box(0, 0, T, 1, "#d8e1e4")
    tile.box(0, 15, T, 1, "#62677a")
    for y in (3, 9):
        for x in (1, 9):
            tile.box(x, y, 6, 4, NIGHT)
            tile.box(x, y + 4, 6, 1, "#d8e1e4")
            tile.box(x, y, 6, 1, "#48475b")
    return tile


def gem_bars():
    tile = Tile(NIGHT)
    for y in (0, 8):
        for x in (0, 8):
            tile.box(x, y, 7, 7, "#64d88c")
            tile.frame(x, y, 7, 7, "#b1f6b8", "#1c8c82")
            tile.box(x + 1, y + 5, 5, 1, "#30b173")
            tile.box(x + 4, y + 1, 2, 1, "#ffffff")
    return tile


# ── Controls for touch screens: round, the game shows through ────────────────

def disc(size, rings, inside):
    """Rings from the edge inwards, as (width, color, opacity); then the inside."""
    image = Image.new("RGBA", (size, size))
    middle = (size - 1) / 2
    for y in range(size):
        for x in range(size):
            depth = size / 2 - ((x - middle) ** 2 + (y - middle) ** 2) ** 0.5
            if depth < 0:
                continue
            color, opacity = inside
            for width, ring, alpha in rings:
                if depth < width:
                    color, opacity = ring, alpha
                    break
                depth -= width
            image.putpixel((x, y), rgb(color)[:3] + (opacity,))
    return image


def arrow_up():
    """The picture on the jump button, 17 x 17 and white like the kit's icons."""
    image = Image.new("RGBA", (17, 17))
    for y in range(3, 14):
        half = y - 3 if y < 9 else 2
        for x in range(8 - half, 9 + half):
            image.putpixel((x, y), rgb("#ffffff"))
    return image


TOUCH = {
    "base": disc(84, [(2, NIGHT, 150), (2, "#ffffff", 170), (2, NIGHT, 110)], (NIGHT, 70)),
    "knob": disc(38, [(2, NIGHT, 200), (2, "#ffffff", 230)], ("#afbbc3", 190)),
    "button": disc(64, [(2, NIGHT, 150), (2, "#ffffff", 170)], (NIGHT, 90)),
    "button-pressed": disc(64, [(2, NIGHT, 200), (2, "#ffffff", 230)], ("#2facda", 190)),
    "icon-jump": arrow_up(),
}


SHEET = [
    grasses(COOL),
    grasses(WARM),
    [crate(), crate_dark(), stone_block(), metal_plate()],
    [pillar_cap(0), pillar_cap(1), tread_plate(), hazard_plate()],
    [gem_block(), boards(), grating(), gem_bars()],
]


def main():
    out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "art", "own")
    os.makedirs(out, exist_ok=True)
    sheet = Image.new("RGBA", (T * max(len(r) for r in SHEET), T * len(SHEET)))
    for y, row in enumerate(SHEET):
        for x, tile in enumerate(row):
            sheet.paste(tile.image, (x * T, y * T))
    sheet.save(os.path.join(out, "floors.png"))
    # The dot of the particles: white, each particle has its own color.
    dots = os.path.join(out, "..", "..", "assets", "textures", "effects")
    os.makedirs(dots, exist_ok=True)
    Image.new("RGBA", (4, 4), "#ffffff").save(os.path.join(dots, "dot_color.png"))
    touch = os.path.join(out, "..", "..", "assets", "textures", "touch")
    os.makedirs(touch, exist_ok=True)
    for name, image in TOUCH.items():
        image.save(os.path.join(touch, name + "_color.png"))


if __name__ == "__main__":
    main()
