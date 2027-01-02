#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Draws the art the kit does not have (docs/ART_GUIDE.md), as whole sheets in the
kit's 32 colors. Nothing is cut here: genie's importers and atlases do that.

    python tools/make_art.py

writes  art/own/barbarian.png                        the knight's sheet, recolored
        assets/textures/dungeon/own_color.png        faces of walls, columns, platforms, ramps, stairs
        assets/textures/dungeon/own_normal.png       and their relief
        assets/textures/buildings/buildings_color.png
        assets/textures/things/own_color.png         pickups, weapons, gravestone, crown, ring
        assets/textures/things/gate_color.png        a gate of bars, from closed to open, and a single bar
        assets/textures/touch/                       the controls for touch screens
Needs Pillow.
"""
import math
import os
import random

from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
T = 16

COLORS = {
    'k': '#181425', 'a': '#262b44', 'b': '#3a4466', 'c': '#5a6988', 'd': '#8b9bb4', 'e': '#c0cbdc', 'W': '#ffffff',
    'm': '#3e2731', 'n': '#733e39', 'o': '#b86f50', 't': '#c28569', 's': '#e8b796', 'S': '#ead4aa',
    'R': '#e43b44', 'r': '#a22633', 'P': '#f6757a', 'O': '#f77622', 'y': '#feae34', 'Y': '#fee761',
    'G': '#63c74d', 'g': '#3e8948', 'h': '#265c42', 'B': '#0099db', 'D': '#124e89', 'C': '#2ce8f5',
    'V': '#b55088', 'v': '#68386c',
}


def rgb(name):
    return tuple(bytes.fromhex(COLORS[name][1:])) + (255,)


def sheet_path(*parts):
    path = os.path.join(ROOT, *parts)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    return path


def outline(picture):
    """A dark line around everything, as all of the kit has it. Needs a free pixel at the edges."""
    out = picture.copy()
    alpha = picture.getchannel('A').load()
    for y in range(picture.height):
        for x in range(picture.width):
            near = ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1))
            if not alpha[x, y] and any(0 <= i < picture.width and 0 <= j < picture.height and alpha[i, j]
                                       for i, j in near):
                out.putpixel((x, y), rgb('k'))
    return out


def drawn(rows, width=T, height=T, line=True, low=False):
    """A picture from letters, one for each pixel, in the middle of its cell (or at its foot)."""
    picture = Image.new('RGBA', (width, height))
    left = (width - max(len(row) for row in rows)) // 2
    top = height - 1 - len(rows) if low else (height - len(rows)) // 2
    for y, row in enumerate(rows):
        for x, letter in enumerate(row):
            if letter != '.':
                picture.putpixel((left + x, top + y), rgb(letter))
    return outline(picture) if line else picture


# ── The barbarian: the knight with skin for steel and a blond crest for the red one ──

STEEL = {rgb('e'): rgb('s'), rgb('d'): rgb('t'), rgb('c'): rgb('n'), rgb('R'): rgb('y'), rgb('r'): rgb('o')}


def barbarian():
    knight = Image.open(os.path.join(ROOT, 'art', 'craftpix', 'Character2.png')).convert('RGBA')
    out, old = knight.copy(), knight.load()
    steel = {rgb('e'), rgb('d'), rgb('c')}
    for y in range(knight.height):
        for x in range(knight.width):
            color = old[x, y]
            if color in STEEL:
                out.putpixel((x, y), STEEL[color])
            elif color == rgb('W'):     # white is the blade, and light on the armor
                near = [old[i, j] for i, j in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1))
                        if 0 <= i < knight.width and 0 <= j < knight.height]
                if sum(n in steel for n in near) >= 2:
                    out.putpixel((x, y), rgb('s'))
    out.save(sheet_path('art', 'own', 'barbarian.png'))


# ── Faces of blocks, with a height for every pixel that gives their relief ──

class Tile:
    """Colors and heights. What leaves the tile comes in on the other side, so that it repeats."""

    def __init__(self, color, height=1.0):
        self.color = [[color] * T for _ in range(T)]
        self.height = [[height] * T for _ in range(T)]

    def dot(self, x, y, color, height=None):
        self.color[y % T][x % T] = color
        if height is not None:
            self.height[y % T][x % T] = height

    def box(self, x, y, w, h, color, height=None):
        for j in range(h):
            for i in range(w):
                self.dot(x + i, y + j, color, height)

    def crack(self, points, color):
        for x, y in points:
            self.dot(x, y, color, 0.55)

    def paste(self, colors, normals, column, row):
        for y in range(T):
            for x in range(T):
                at = (column * T + x, row * T + y)
                colors.putpixel(at, rgb(self.color[y][x]))
                h = self.height
                dx = (h[y][(x + 1) % T] - h[y][x - 1]) * 1.1
                dy = (h[(y + 1) % T][x] - h[y - 1][x]) * 1.1
                length = math.sqrt(dx * dx + dy * dy + 1)   # image axes: x right, y down
                normals.putpixel(at, tuple(round(128 + 127 * v / length) if v else 128 for v in (-dx, -dy)) +
                                 (round(128 + 127 / length), 255))


def slab(fill, seam):
    """One large stone seen from above, as the kit's floor has them."""
    tile = Tile(fill)
    tile.box(T - 1, 0, 1, T, seam, 0.3)
    tile.box(0, T - 1, T, 1, seam, 0.3)
    return tile


def bricks(fill, light, seam, foot, gap, seed):
    """Three rows of stones seen from the front, darker at the foot."""
    tile, dice = Tile(fill), random.Random(seed)
    for row, (y, h) in enumerate(((0, 5), (5, 5), (10, 6))):
        color, seam = (foot, gap) if row == 2 else (fill, seam)
        tile.box(0, y, T, h, color)
        tile.box(0, y, T, 1, fill if row == 2 else light, 1.0)
        tile.box(0, y + h - 1, T, 1, seam, 0.25)
        for x in ((3, 11), (7, 15), (2, 10))[row]:
            tile.box(x, y, 1, h, seam, 0.25)
            tile.dot(x + 1, y, light if row < 2 else fill)
        for _ in range(2):
            tile.dot(dice.randrange(T), y + dice.randrange(1, h - 1), seam, 0.7)
    return tile


def dungeon():
    top = Tile('e')
    top.box(0, 15, T, 1, 'd', 0.5)
    top.box(15, 0, 1, T, 'd', 0.5)
    worn = Tile('e')
    worn.box(0, 15, T, 1, 'd', 0.5)
    worn.box(7, 0, 1, T, 'd', 0.5)
    worn.crack(((10, 3), (11, 4), (11, 5), (12, 6), (13, 6), (2, 10), (3, 10), (4, 11)), 'd')

    plain = bricks('d', 'e', 'c', 'c', 'b', 1)
    moss = bricks('d', 'e', 'c', 'c', 'b', 2)
    for x, y, color in ((3, 5, 'g'), (4, 5, 'g'), (5, 5, 'G'), (4, 6, 'g'), (4, 7, 'h'), (10, 10, 'g'), (11, 10, 'G'),
                        (12, 10, 'g'), (11, 11, 'g'), (11, 12, 'h'), (12, 11, 'h'), (13, 14, 'g'), (14, 15, 'g'),
                        (12, 15, 'g'), (13, 15, 'g'), (0, 15, 'g'), (1, 15, 'h'), (1, 14, 'g')):
        moss.dot(x, y, color)
    ring = bricks('d', 'e', 'c', 'c', 'b', 3)
    for x, y in ((7, 5), (8, 5), (6, 6), (9, 6), (6, 7), (9, 7), (6, 8), (9, 8), (7, 9), (8, 9)):
        ring.dot(x, y, 'k', 1.3)
    ring.box(7, 3, 2, 2, 'b', 1.4)
    ring.dot(7, 5, 'e')

    column_top = Tile('e')
    for y in range(T):
        for x in range(T):
            r = math.hypot(x - 7.5, y - 7.5)
            if r > 5 and r <= 6:
                column_top.dot(x, y, 'd', 0.5)
            elif r > 7.3:
                column_top.dot(x, y, 'd', 0.4)
    column = Tile('d')
    for x in range(T):
        column.box(x, 0, 1, T, 'c' if x in (0, 1, 14, 15) else 'e' if x in (6, 7, 8) else 'd')
    for y in (0, 15):
        column.box(0, y, T, 1, 'c', 0.3)
    column.box(0, 1, T, 1, 'e')
    column.box(0, 13, T, 2, 'c')

    edge = bricks('c', 'd', 'b', 'b', 'a', 4)
    worn_edge = bricks('c', 'd', 'b', 'b', 'a', 5)
    worn_edge.crack(((9, 2), (9, 3), (10, 4), (10, 6), (11, 7), (11, 8)), 'a')
    floor = slab('d', 'c')
    worn_floor = slab('d', 'c')
    worn_floor.crack(((2, 9), (3, 10), (3, 11), (4, 12), (10, 3), (11, 3), (12, 4), (12, 5)), 'c')

    def planks(across):
        tile = Tile('o')
        for i in range(0, T, 4):
            for j in range(T):
                x, y = (i + 3, j) if across else (j, i + 3)
                tile.dot(x, y, 'n', 0.3)
                x, y = (i, j) if across else (j, i)
                tile.dot(x, y, 't', 1.0)
        for side in (1, 14):
            for j in range(T):
                x, y = (j, side) if across else (side, j)
                tile.dot(x, y, 'n', 1.2)
        return tile

    def treads(shades):
        """The top of a `stairs` block: four steps down to the east, each with a light front edge."""
        tile = Tile('k')
        for step, (fill, light) in enumerate(shades):
            tile.box(step * 4, 0, 1, T, 'k' if fill == 'a' else 'a', 0.3)
            tile.box(step * 4 + 1, 0, 2, T, fill)
            tile.box(step * 4 + 3, 0, 1, T, light, 1.2)
        return tile

    # one tile for each floor they lead down, darker and darker
    down = [treads(shades) for shades in (('de', 'de', 'cd', 'cd'), ('cd', 'bc', 'bc', 'bc'), ('ab', 'ab', 'ab', 'ka'))]
    tiles = [[top, worn, plain, moss, ring, column_top, column],
             [floor, worn_floor, edge, worn_edge, planks(True), planks(False)],
             down]
    size = (T * len(tiles[0]), T * len(tiles))
    colors, normals = Image.new('RGBA', size), Image.new('RGBA', size)
    for row, line in enumerate(tiles):
        for column_, tile in enumerate(line):
            tile.paste(colors, normals, column_, row)
    colors.save(sheet_path('assets', 'textures', 'dungeon', 'own_color.png'))
    normals.save(sheet_path('assets', 'textures', 'dungeon', 'own_normal.png'))


# ── Buildings: 40 x 48, their ground is the lowest 32 x 32 ──

BW, BH = 40, 48


class Canvas:
    def __init__(self):
        self.image = Image.new('RGBA', (BW, BH))
        self.draw = ImageDraw.Draw(self.image)

    def box(self, x, y, w, h, color):
        self.draw.rectangle((x, y, x + w - 1, y + h - 1), fill=rgb(color))

    def round(self, x, y, w, h, color):
        self.draw.ellipse((x, y, x + w - 1, y + h - 1), fill=rgb(color))

    def shape(self, points, color):
        self.draw.polygon(points, fill=rgb(color))

    def line(self, points, color):
        self.draw.line(points, fill=rgb(color))

    def dot(self, x, y, color):
        self.image.putpixel((x, y), rgb(color))


def dome(c, x, y, w, h, shades):
    """A round heap, lit from the upper left, flat below."""
    dark, mid, light = shades
    cut = y + h
    for color, grow, dx, dy in ((dark, 0, 0, 0), (mid, 3, -2, -1), (light, 9, -4, -2)):
        c.round(x + grow + dx, y + grow // 2 + dy + (1 if grow else 0), w - 2 * grow, 2 * h - 2 * grow, color)
    c.draw.rectangle((0, cut, BW, BH), fill=(0, 0, 0, 0))


def burrow():
    c, dice = Canvas(), random.Random(3)
    dome(c, 3, 17, 34, 30, ('m', 'n', 'o'))
    for _ in range(46):     # clods and pebbles
        x, y = dice.randrange(6, 34), dice.randrange(20, 46)
        if c.image.getpixel((x, y))[3]:
            c.box(x, y, 2, 1, dice.choice('mmnod'))
    c.round(12, 29, 16, 22, 'm')
    c.round(14, 31, 12, 20, 'k')
    c.draw.rectangle((0, 47, BW, BH), fill=(0, 0, 0, 0))
    for x, y in ((6, 42), (29, 43)):    # bones at the door
        c.box(x, y, 6, 1, 'S')
        for end in (x, x + 5):
            c.dot(end, y - 1, 'S')
            c.dot(end, y + 1, 's')
    c.round(27, 23, 6, 5, 'S')          # a skull on the heap
    c.box(28, 27, 4, 2, 's')
    c.dot(28, 25, 'k')
    c.dot(31, 25, 'k')
    c.box(17, 36, 2, 1, 'R')            # eyes
    c.box(21, 36, 2, 1, 'R')
    return c


def hut():
    c = Canvas()
    for a, b in (((14, 2), (24, 14)), ((26, 2), (16, 14)), ((20, 1), (20, 12))):
        c.line((a, b), 'o')
        c.line(((a[0] + 1, a[1]), (b[0] + 1, b[1])), 'n')
    dome(c, 3, 8, 34, 39, ('n', 'o', 't'))
    c.shape(((8, 25), (15, 22), (17, 32), (9, 34)), 't')     # patches, sewn on
    c.shape(((26, 15), (32, 20), (29, 27), (24, 23)), 'n')
    for x, y in ((9, 27), (10, 30), (13, 24), (15, 28), (26, 18), (28, 23), (30, 21)):
        c.dot(x, y, 'm')
    for x in (6, 33):
        c.line(((x, 30), (x, 46)), 'm')
    c.line(((8, 20), (14, 12)), 's')
    c.shape(((13, 46), (16, 28), (20, 25), (24, 28), (27, 46)), 'm')
    c.shape(((15, 46), (17, 30), (20, 28), (23, 30), (25, 46)), 'k')
    c.shape(((24, 29), (28, 46), (25, 46), (23, 31)), 'g')   # a green cloth for a door
    c.round(17, 15, 6, 6, 'S')                               # a horned skull above it
    c.box(18, 20, 4, 2, 's')
    c.dot(18, 18, 'k')
    c.dot(21, 18, 'k')
    for x, way in ((16, -1), (23, 1)):
        c.line(((x, 17), (x + 2 * way, 15), (x + 2 * way, 13)), 'S')
    return c


def barracks():
    c = Canvas()
    c.box(3, 8, 34, 16, 'n')                # roof, seen from above
    for y in range(8, 24, 4):
        c.box(3, y, 34, 1, 'o')
        c.box(3, y + 3, 34, 1, 'm')
        for x in range(5 + y % 8, 37, 8):
            c.box(x, y, 1, 4, 'm')
    c.box(3, 8, 34, 1, 't')
    c.box(5, 24, 30, 23, 'n')               # front of logs
    for y in range(24, 47, 4):
        c.box(5, y, 30, 1, 'o')
        c.box(5, y + 3, 30, 1, 'm')
    for x in (5, 32):
        c.box(x, 24, 3, 23, 'o')
        c.box(x + 2, 24, 1, 23, 'm')
    c.box(3, 23, 34, 2, 'm')
    c.box(13, 29, 14, 18, 'b')              # the iron door, ajar
    c.box(14, 30, 12, 17, 'd')
    c.box(14, 30, 1, 17, 'e')
    c.box(19, 30, 7, 17, 'k')
    for y in (33, 41):
        c.box(14, y, 5, 2, 'c')
        c.dot(15, y, 'W')
    c.box(21, 36, 1, 1, 'R')
    c.box(24, 36, 1, 1, 'R')
    for x in (8, 29):                       # shields on both sides
        c.round(x, 31, 4, 6, 'R')
        c.dot(x + 1, 33, 'Y')
    for x in (4, 35):                       # spikes on the roof's corners
        c.line(((x, 3), (x, 8)), 'e')
    return c


def shrine():
    c = Canvas()
    c.round(3, 32, 34, 15, 'b')             # a round step
    c.round(4, 32, 32, 12, 'c')
    c.round(7, 33, 26, 8, 'd')
    for x, top, w, h in ((5, 13, 8, 25), (27, 13, 8, 25), (14, 5, 12, 20)):     # standing stones
        c.box(x, top + 1, w, h, 'c')
        c.box(x + 1, top, w - 2, h, 'c')
        c.box(x + 1, top, w - 4, h, 'd')
        c.box(x + 1, top, 1, h - 3, 'e')
    for x, y in ((7, 19), (7, 24), (30, 19), (30, 24), (18, 10), (18, 16)):     # runes
        c.box(x, y, 3, 1, 'V')
        c.box(x + 1, y - 1, 1, 3, 'P')
    c.box(14, 35, 12, 6, 'n')               # the bowl and its fire
    c.box(14, 35, 12, 1, 'o')
    c.box(16, 41, 8, 2, 'm')
    c.shape(((15, 34), (17, 27), (19, 30), (20, 23), (23, 30), (24, 27), (25, 34)), 'O')
    c.shape(((17, 34), (18, 30), (20, 27), (22, 31), (23, 34)), 'y')
    c.box(19, 31, 3, 4, 'Y')
    return c


def cracked(whole, seed):
    """Dark cracks that fork, and stones that came off."""
    out, dice = whole.copy(), random.Random(seed)
    alpha = whole.getchannel('A')
    fire = [rgb(name) for name in 'OyY']
    for _ in range(5):
        x, y, way = dice.randrange(8, 32), dice.randrange(10, 26), dice.choice((-1, 1))
        for _ in range(dice.randrange(9, 16)):
            if 0 < x < BW - 1 and y < BH - 2 and alpha.getpixel((x, y)) and out.getpixel((x, y)) not in fire:
                out.putpixel((x, y), rgb('k'))
                if dice.random() < 0.3 and alpha.getpixel((x + 1, y)):
                    out.putpixel((x + 1, y), rgb('m'))
            x, y = x + (way if dice.random() < 0.6 else 0), y + 1
    return out


def broken(whole, colors, seed):
    """The upper half is gone along a ragged line; stones lie at the foot."""
    out, dice = cracked(whole, seed), random.Random(seed + 1)
    middle = (whole.getbbox()[1] + BH) // 2 - 2
    ragged = middle
    for x in range(BW):
        ragged = min(middle + 5, max(middle - 5, ragged + dice.choice((-2, -1, -1, 0, 1, 1, 2))))
        for y in range(ragged):
            out.putpixel((x, y), (0, 0, 0, 0))
        for y in range(ragged, ragged + 2):
            if out.getpixel((x, y))[3]:
                out.putpixel((x, y), rgb('m'))
    stones(out, colors, 9, 40, 46, seed + 2)
    return out


def stones(picture, colors, count, top, bottom, seed):
    dice, draw = random.Random(seed), ImageDraw.Draw(picture)
    for _ in range(count):
        w, h = dice.randrange(3, 7), dice.randrange(2, 5)
        y = dice.randrange(top, bottom - h + 1)
        reach = 15 * math.sqrt((y - top + 3) / (bottom - top + 3))
        x = int(20 + dice.uniform(-reach, reach) - w / 2)
        dark, mid, light = colors
        draw.rectangle((x - 1, y - 1, x + w, y + h), fill=rgb('k'))
        draw.rectangle((x, y, x + w - 1, y + h - 1), fill=rgb(mid))
        draw.line((x, y, x + w - 1, y), fill=rgb(light))
        draw.line((x, y + h - 1, x + w - 1, y + h - 1), fill=rgb(dark))


def heap(colors, seed):
    out = Image.new('RGBA', (BW, BH))
    stones(out, colors, 34, 33, 46, seed)
    return out


def buildings():
    kinds = ((burrow, 'mno'), (hut, 'mot'), (barracks, 'mno'), (shrine, 'bcd'))
    sheet = Image.new('RGBA', (BW * 4, BH * len(kinds)))
    for row, (make, colors) in enumerate(kinds):
        whole = make().image
        for column, state in enumerate((whole, cracked(whole, 11 + row), broken(whole, colors, 21 + row),
                                        heap(colors, 31 + row))):
            sheet.paste(outline(state), (column * BW, row * BH))
    sheet.save(sheet_path('assets', 'textures', 'buildings', 'buildings_color.png'))


# ── Pickups, weapons and the rest, 16 x 16 each ──

POTION = ('...oo...', '...ee...', '...ee...', '..eMMe..', '.eMMMMe.', 'eMLMMMMe', 'eMLMMMNe', 'eMMMMNNe', '.eNMNNe.',
          '..eeee..')


def potion(main, light, dark):
    return [row.replace('M', main).replace('L', light).replace('N', dark) for row in POTION]


THINGS = [
    # food
    ['.....tttt..', '...ttsstoo.', '..tsstttooo', '..tstttooon', '..ttttooonn', '..tttooonn.', '...toonnn..',
     '..SS.nn....', 'SSS........', '.SS........'],
    potion('R', 'P', 'r'),
    potion('B', 'C', 'D'),
    # whetstone
    ['.......W..', '......WWW.', '..ee...W..', '.eeeee....', 'deeeeeee..', 'cddeeeeeee', '.ccdddeeed', '...cccddd.',
     '.....ccc..'],
    # shield
    ['eeeeeeeee', 'eBBBYBBBe', 'eBCBYBBBe', 'eBBBYBBBe', 'eYYYYYYYe', 'eBBBYBBDe', 'eBBBYBDDe', '.eBBYDDe.', '..eBYDe..',
     '...eee...'],
    # quiver
    ['.W..e.W..', '.R..W.R..', '.e..R.e..', 'yYYYYYYy.', 'otooooon.', 'otooooon.', '.otooon..', '.otooon..', '.oyyyyn..',
     '..ooon...', '..nnnn...'],
    # boots, with a wing
    ['..oooo....', '..oooo.W..', '..yyyy.WW.', '..tooWWWW.', '..toooWWe.', '..toooeee.', '..tooooo..', '..toooooon',
     '..nnnnnnnn'],
    # lantern
    ['...ddd...', '..d...d..', '.ddddddd.', '..cYYYc..', '..cYWYc..', '..cYWYc..', '..cyYyc..', '..cyOyc..', '.ddddddd.',
     '.ccccccc.'],
    # star
    ['.....Y.....', '.....Y.....', '....YYY....', '....YWY....', 'YYYYYWYYYYY', '.YYYYWYYYy.', '..YYYYYYy..', '..YYYYYyy..',
     '.YYYYyYyyy.', '.YYy...yyy.', '.y.......y.'],
    # map
    ['SSSSSSSSSS.', 'SoSSSSsSSs.', 'SSooSSSSRs.', 'SSSSoSsRSR.', 'SsSSooSSRs.', 'SSSSSSooRs.', 'SoSSSSSSSs.', 'sSSSsSSSss.',
     '.sssssssss.'],
    # key
    ['..YYYY......', '.YY..Yy.....', '.Y....y.....', '.Y....yYYYYY', '.Y....yyyyyy', '.YY..Yy..y.y', '..Yyyy...y.y'],
    # coins
    ['......YYY..', '.....YWYYy.', '.....YYyYy.', '..YYY.Yyyy.', '.YWYYy.yy..', 'YWYyYYy....', 'YYYyYYy.YY.', 'YYYyYyyYWYy',
     '.YYYyy.YYyy', '..yyy...yy.'],
    # treasure
    ['YYYYYYYYYY', 'YWYYYYYYyy', 'YWYRRYBByy', 'YWYRRYBByy', '.YYYYYyyy.', '..YYYYyy..', '....Yy....', '....Yy....',
     '...YYyy...', '..YYYyyy..'],
    # gravestone
    ['...eeeee...', '..eddddddc.', '.edddddddcc', '.eddccccdcc', '.edddccddcc', '.edddccddcc', '.edddddddcc', '.edddcdddcc',
     '.eddcddddcc', '.edddddddcc', 'GgeddddddcG', 'gGggdgggGgg'],
    # crown
    ['Y...Y...Y', 'YY.YYY.YY', 'YWYYYYYYy', 'YRYYBYYRy', 'yyyyyyyyy'],
]
AXE = ['...WWe.....', '..Weeeo....', '.WeeedooW..', '.Weedoooee.', '..eddooeed.', '....ooodd..', '...oon.....', '..oon......',
       '.oon.......', '.on........']
SWORD = ['.........WW', '........Wee', '.......Wee.', '......Wee..', '.....Wee...', '.y..Wee....', '.yyWee.....', '..yye......',
         '..oyy......', '.oo.yy.....', 'yo.........']

SPARE_TORCH = ['....R.....', '...RO..R..', '...OYR.O..', '..ROYYOR..', '..OYWYYO..', '..ROWWYR..', '...OYYO...', '...nttn...',
               '....oo....', '....on....', '....oo....', '....on....', '....nn....']


def ring():
    """Under a hero's feet, white: the player's color tints it."""
    picture = Image.new('RGBA', (T, T))
    ImageDraw.Draw(picture).ellipse((0, 3, 15, 12), outline=rgb('W'))
    ImageDraw.Draw(picture).ellipse((1, 4, 14, 11), outline=rgb('W'))
    return picture


def bars(picture, x, foot, tall):
    """One bar of a gate, with a point at its top."""
    draw = ImageDraw.Draw(picture)
    draw.rectangle((x, foot - tall, x + 3, foot), fill=rgb('k'))
    if tall > 2:
        draw.line((x + 1, foot - tall + 2, x + 1, foot - 1), fill=rgb('e'))
        draw.line((x + 2, foot - tall + 1, x + 2, foot - 1), fill=rgb('c'))
        picture.putpixel((x + 1, foot - tall + 1), rgb('W'))


def gate():
    """Two cells wide. The bars sink into the floor: four stages, in the upper row from the front, below a single bar.
    From the side a gate is made of single bars: one picture of it would stand upright and not follow the wall."""
    sheet = Image.new('RGBA', (4 * 2 * T, 24 + 24))
    for stage, tall in enumerate((20, 13, 6, 2)):
        front = Image.new('RGBA', (2 * T, 24))
        for x in range(0, 2 * T, 7):
            bars(front, x, 23, tall)
        for y in (23 - 15, 23 - 6):                 # two rails hold them together
            if tall > 23 - y + 2:
                ImageDraw.Draw(front).rectangle((0, y - 1, 31, y + 1), fill=rgb('k'))
                ImageDraw.Draw(front).line((0, y, 31, y), fill=rgb('d'))
        sheet.paste(front, (stage * 2 * T, 0))
        bars(sheet, stage * 2 * T, 47, tall)
    sheet.save(sheet_path('assets', 'textures', 'things', 'gate_color.png'))


def things():
    cells = [drawn(rows) for rows in THINGS]
    for weapon in (AXE, SWORD):
        picture = drawn(weapon)
        cells += [picture.rotate(-90 * turn) for turn in range(4)]      # quarter turns keep every pixel
    cells.append(ring())
    cells.append(drawn(SPARE_TORCH))
    sheet = Image.new('RGBA', (T * 8, T * 4))
    for i, cell in enumerate(cells):
        sheet.paste(cell, (i % 8 * T, i // 8 * T))
    sheet.save(sheet_path('assets', 'textures', 'things', 'own_color.png'))


# ── Controls for touch screens: round, the game shows through ──

def disc(size, rim, rim_alpha, inside, alpha):
    """A dark line, a light rim, and an inside one sees the game through."""
    image = Image.new('RGBA', (size, size))
    middle = (size - 1) / 2
    for y in range(size):
        for x in range(size):
            depth = size / 2 - math.hypot(x - middle, y - middle)
            if depth >= 0:
                color, opacity = ('k', rim_alpha) if depth < 1 else (rim, rim_alpha) if depth < 3 else (inside, alpha)
                image.putpixel((x, y), rgb(color)[:3] + (opacity,))
    return image


def touch():
    for name, picture in (('base', disc(84, 'd', 150, 'k', 80)), ('knob', disc(36, 'W', 220, 'd', 180)),
                          ('button', disc(64, 'd', 170, 'k', 110)), ('button-pressed', disc(64, 'W', 230, 'B', 190))):
        picture.save(sheet_path('assets', 'textures', 'touch', name + '_color.png'))


if __name__ == '__main__':
    barbarian()
    dungeon()
    buildings()
    things()
    gate()
    touch()
