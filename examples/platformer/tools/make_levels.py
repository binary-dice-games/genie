"""Drew the first version of the Tiled maps of art/levels/ and writes their tilesets.

    python3 make_levels.py            the tilesets only
    python3 make_levels.py --maps     also the maps: REPLACES what was drawn in Tiled

A level is described by rectangles of a material; the script picks the tile of each cell from
its neighbours, as Tiled's terrain brush would. Heights count from the lowest row, 0.
"""
import os
import sys
from xml.sax.saxutils import quoteattr

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "art", "levels")
WIDTH, HEIGHT = 128, 18

# ── Tilesets ─────────────────────────────────────────────────────────────────
# What every tile says about itself (docs/importing.md, "Maps for a side view").


def block(*ids):
    return {i: {"collision": "Full"} for i in ids}


def plank(*ids):
    return {i: {"collision": "Full", "one_way": True} for i in ids}


KIT = {
    **block(0, 1, 2, 3, 4, 16, 17, 18, 19, 20, 32, 33, 34), **block(6, 7, 8, 9, 10, 22, 23, 24, 25, 26, 38, 39, 40),
    **block(12, 13, 14, 15, 28, 29, 30, 31, 45, 46, 47), **block(64, 65, 66, 67, 68, 80, 81, 82, 83, 84, 96, 97, 98),
    **block(70, 71, 72, 73, 74, 86, 87, 88, 89, 90, 102, 103, 104), **block(76, 77, 78, 79, 92, 93, 94, 95, 109, 110, 111),
    **block(128, 129, 130, 131, 132, 144, 145, 146, 147, 148, 160, 161, 162),
    **block(134, 135, 136, 137, 138, 150, 151, 152, 153, 154, 166, 167, 168),
    **plank(140, 141, 142), **plank(156, 157, 158), **plank(172, 173, 174),
}
FRAMES = block(6, 7, 8, 9, 10, 21, 22, 23, 24, 25, 36, 37, 38, 60, 61, 62, 63, 64, 75, 76, 77, 78, 79, 90, 91, 92)


def write_tileset(name, image, columns, rows, properties):
    lines = ['<?xml version="1.0" encoding="UTF-8"?>',
             f'<tileset version="1.10" name="{name}" tilewidth="16" tileheight="16" tilecount="{columns * rows}" '
             f'columns="{columns}">',
             f' <image source={quoteattr(image)} width="{columns * 16}" height="{rows * 16}"/>']
    for tile, values in sorted(properties.items()):
        lines.append(f' <tile id="{tile}"><properties>')
        for key, value in sorted(values.items()):
            kind, text = (' type="bool"', "true") if value is True else ("", value)
            lines.append(f'  <property name="{key}"{kind} value="{text}"/>')
        lines.append(' </properties></tile>')
    lines.append('</tileset>\n')
    with open(os.path.join(OUT, name + ".tsx"), "w") as f:
        f.write("\n".join(lines))


# ── Materials ────────────────────────────────────────────────────────────────
# First id of each tileset in our maps, then the nine tiles of a material (corners, edges,
# inside) and its four inner corners (open to the lower right, lower left, upper right, upper left).
KIT_ID, FRAME_ID = 1, 201


def nine(first, columns, inner=True):
    rows = [first + columns * r + c for r in range(3) for c in range(3)]
    corners = [first + 3, first + 4, first + columns + 3, first + columns + 4]
    return rows, corners if inner else [rows[4]] * 4


MATERIAL = {
    "grass": nine(KIT_ID + 0, 16), "warm": nine(KIT_ID + 6, 16), "stone": nine(KIT_ID + 64, 16),
    "pillar": nine(KIT_ID + 70, 16), "crate": nine(KIT_ID + 134, 16), "girder": nine(KIT_ID + 128, 16),
    "metal": nine(FRAME_ID + 6, 15), "wood": nine(FRAME_ID + 60, 15),
}
PLANK = {"boards": 140, "bars": 156, "gems": 172}


class Slice:
    """A map of one layer. The slices of a level are maps of their own, because each one stands in a layer of the
    scene, whose *Camera Distance* moves it at its own speed.

    The ground is WIDTH cells long. A farther slice shows more of itself and needs more cells: @p beside more to the
    left and right, @p below more under the level. @p opacity lets the sky through."""

    def __init__(self, name, beside=0, below=0, opacity=1.0, tint=None):
        self.name = name
        self.solid = name == "Ground"       # the rest is scenery
        self.beside, self.below = beside, below
        self.opacity, self.tint = opacity, tint
        self.cells = {}  # (x, height) -> material
        self.tiles = {}  # (x, height) -> gid, single tiles

    def fill(self, material, x0, x1, low, high):
        """@p material in the columns x0..x1 and heights low..high, both included."""
        for x in range(x0, x1 + 1):
            for h in range(low, high + 1):
                self.tiles.pop((x, h), None)
                self.cells[(x, h)] = material

    def clear(self, x0, x1, low, high):
        for x in range(x0, x1 + 1):
            for h in range(low, high + 1):
                self.tiles.pop((x, h), None)
                self.cells.pop((x, h), None)

    def stamp(self, ids, x, high):
        """Rows of kit tiles, the first at height @p high."""
        for r, row in enumerate(ids):
            for c, tile in enumerate(row):
                self.cells.pop((x + c, high - r), None)
                self.tiles[(x + c, high - r)] = KIT_ID + tile

    def plank(self, kind, x0, x1, h):
        first = PLANK[kind]
        self.stamp([[first] + [first + 1] * (x1 - x0 - 1) + [first + 2]], x0, h)

    def tile(self, x, h):
        if (x, h) in self.tiles:
            return self.tiles[(x, h)]
        material = self.cells.get((x, h))
        if material is None:
            return 0
        edges, inner = MATERIAL[material]

        def same(dx, dh):  # the material goes on below the map and past its ends
            nx, nh = x + dx, h + dh
            return nh < -self.below or not -self.beside <= nx < WIDTH + self.beside or \
                self.cells.get((nx, nh)) == material
        row = 0 if not same(0, 1) else 2 if not same(0, -1) else 1
        column = 0 if not same(-1, 0) else 2 if not same(1, 0) else 1
        if row == column == 1:
            for corner, (dx, dh) in enumerate(((1, -1), (-1, -1), (1, 1), (-1, 1))):
                if not same(dx, dh):
                    return inner[corner]
        return edges[row * 3 + column]


def write_map(name, slice_):
    width, height = WIDTH + 2 * slice_.beside, HEIGHT + slice_.below
    look = f' tintcolor="{slice_.tint}"' if slice_.tint else ""
    if slice_.opacity < 1:
        look += f' opacity="{slice_.opacity}"'
    if slice_.beside or slice_.below:  # cell (0, 0) of the level stays at the prefab's position
        look += f' offsetx="{-16 * slice_.beside}" offsety="{16 * slice_.below}"'
    rows = [",".join(str(slice_.tile(x, h)) for x in range(-slice_.beside, WIDTH + slice_.beside))
            for h in range(HEIGHT - 1, -slice_.below - 1, -1)]
    lines = ['<?xml version="1.0" encoding="UTF-8"?>',
             f'<map version="1.10" orientation="orthogonal" renderorder="right-down" width="{width}" height="{height}" '
             'tilewidth="16" tileheight="16" infinite="0">',
             f' <tileset firstgid="{KIT_ID}" source="kit.tsx"/>', f' <tileset firstgid="{FRAME_ID}" source="frames.tsx"/>',
             f' <layer id="1" name="{slice_.name}" width="{width}" height="{height}"{look}>', '  <properties>',
             f'   <property name="collision" type="bool" value="{str(slice_.solid).lower()}"/>',
             '   <property name="thickness" type="int" value="0"/>', '  </properties>',
             '  <data encoding="csv">', ",\n".join(rows), '</data>', ' </layer>', '</map>\n']
    with open(os.path.join(OUT, name + ".tmx"), "w") as f:
        f.write("\n".join(lines))


def far_slice():
    return Slice("Far", beside=12, below=8, opacity=0.4)


def hills_slice():
    return Slice("Hills", beside=22, below=12, opacity=0.25)


def front_slice(tint):
    return Slice("Front", tint=tint)


PLATE = [[29, 30], [45, 46]]
LONG_PLATE = [[12, 13, 14]]
GEM = [[93, 94], [109, 110]]

# ── Level 1: Meadow ──────────────────────────────────────────────────────────


def meadow():
    g = Slice("Ground")
    # Screen 1: running, a step, planks, the first gap.
    g.fill("grass", 0, 21, 0, 3)
    g.fill("pillar", 0, 2, 4, 17)
    g.fill("crate", 17, 18, 4, 5)
    g.plank("boards", 11, 14, 7)
    g.fill("warm", 25, 31, 0, 3)
    g.fill("grass", 28, 32, 0, 6)
    # Screen 2: the kit's first room.
    g.fill("grass", 32, 40, 0, 6)
    g.fill("crate", 31, 33, 7, 8)
    g.fill("crate", 32, 33, 9, 10)
    g.fill("crate", 36, 40, 11, 12)
    g.fill("warm", 38, 43, 0, 2)
    g.fill("grass", 32, 40, 3, 6)
    g.stamp(GEM, 32, 1)
    g.stamp([[92]], 32, 2)
    g.stamp([[92]], 34, 0)
    g.plank("gems", 43, 45, 5)
    g.fill("pillar", 48, 50, 0, 6)
    g.fill("pillar", 48, 50, 9, 12)
    g.fill("crate", 51, 58, 11, 12)
    g.fill("wood", 43, 45, 11, 12)
    g.fill("grass", 51, 67, 0, 4)
    # Screen 3: a wide gap with planks, blocks with spikes between them, a high ledge.
    g.plank("boards", 70, 72, 5)
    g.plank("boards", 75, 77, 6)
    g.fill("warm", 80, 98, 0, 4)
    g.fill("stone", 88, 89, 5, 6)
    g.fill("stone", 93, 94, 5, 6)
    g.fill("crate", 84, 87, 10, 11)
    # Screen 4: pillars to jump over, then the last meadow.
    g.fill("pillar", 101, 103, 0, 6)
    g.fill("pillar", 106, 108, 0, 8)
    g.fill("grass", 111, 127, 0, 4)
    g.fill("crate", 115, 116, 5, 5)
    g.fill("pillar", 125, 127, 5, 17)

    far = far_slice()
    for x, top in ((-9, 8), (4, 12), (18, 9), (31, 13), (45, 8), (58, 11), (71, 14), (85, 9), (98, 12), (112, 8), (126, 13)):
        far.fill("pillar", x, x + 2, -8, top)
    for x, top in ((-4, 6), (9, 9), (23, 5), (37, 8), (50, 10), (63, 6), (77, 9), (91, 5), (104, 8), (118, 6), (132, 9)):
        far.fill("crate", x, x + 5, top - 1, top)
    hills = hills_slice()
    for x0, x1, top in ((-22, -6, 9), (-8, 6, 6), (5, 22, 10), (21, 34, 7), (33, 52, 11), (51, 64, 8), (63, 82, 12),
                        (81, 95, 7), (94, 112, 10), (111, 126, 8), (125, 149, 11)):
        hills.fill("grass", x0, x1, -12, top)
    front = front_slice("#2b2940")
    for x0, x1, top in ((0, 4, 2), (15, 18, 1), (28, 31, 2), (53, 57, 2), (63, 65, 1), (83, 87, 2), (112, 114, 1),
                        (121, 127, 2)):
        front.fill("warm", x0, x1, 0, top)
    return {"": g, "-far": far, "-hills": hills, "-front": front}


# ── Level 2: Factory ─────────────────────────────────────────────────────────


def factory():
    g = Slice("Ground")
    # Screen 1: crates, crumbling planks (prefabs) over the first pit.
    g.fill("metal", 0, 17, 0, 3)
    g.fill("metal", 0, 1, 4, 17)
    g.fill("crate", 9, 10, 4, 4)
    g.fill("metal", 26, 31, 0, 7)
    g.fill("crate", 24, 25, 0, 5)
    # Screen 2: the kit's second room; the ceiling is left open.
    g.fill("metal", 32, 33, 0, 7)
    g.fill("metal", 34, 42, 0, 2)
    g.fill("metal", 32, 42, 11, 12)
    g.fill("stone", 34, 38, 3, 5)
    g.stamp(PLATE, 34, 4)
    g.stamp(LONG_PLATE, 38, 3)
    g.fill("metal", 45, 48, 0, 2)
    g.fill("crate", 45, 48, 3, 4)
    g.fill("metal", 51, 54, 0, 2)
    g.fill("crate", 53, 54, 3, 3)
    g.plank("bars", 55, 56, 2)
    g.plank("bars", 55, 56, 7)
    g.fill("metal", 57, 61, 0, 2)
    g.fill("crate", 57, 61, 3, 4)
    g.fill("crate", 58, 61, 5, 5)
    g.fill("crate", 59, 61, 6, 6)
    g.stamp(PLATE, 57, 7)
    g.fill("girder", 45, 48, 11, 12)
    g.fill("girder", 51, 54, 11, 12)
    g.plank("bars", 43, 44, 12)
    g.plank("bars", 49, 50, 12)
    g.plank("bars", 55, 56, 12)
    g.stamp(PLATE, 57, 12)
    # Screen 3: saws and the coil, under a girder.
    g.fill("metal", 62, 79, 0, 7)
    g.fill("girder", 70, 75, 12, 13)
    g.fill("metal", 84, 95, 0, 4)
    g.plank("bars", 81, 82, 6)
    g.fill("crate", 91, 92, 5, 5)
    # Screen 4: crushers, the last pit, the flag.
    g.fill("metal", 96, 107, 0, 4)
    g.fill("girder", 110, 113, 3, 4)
    g.fill("metal", 116, 127, 0, 4)
    g.fill("metal", 126, 127, 5, 17)

    far = far_slice()
    for x, top in ((-10, 12), (4, 9), (17, 13), (31, 8), (44, 11), (58, 14), (72, 9), (85, 12), (99, 8), (112, 13), (126, 10)):
        far.fill("metal", x, x + 2, -8, top)
    for x, top in ((-5, 7), (8, 6), (22, 9), (35, 5), (49, 7), (63, 10), (76, 6), (90, 8), (103, 5), (117, 9), (131, 6)):
        far.fill("girder", x, x + 6, top - 1, top)
    hills = hills_slice()
    for x0, x1, top in ((-22, -5, 10), (-4, 9, 7), (10, 27, 11), (28, 41, 8), (42, 60, 12), (61, 74, 7), (75, 93, 10),
                        (94, 108, 6), (109, 127, 11), (128, 149, 8)):
        hills.fill("stone", x0, x1, -12, top)
    front = front_slice("#211f30")
    for x0, x1, top in ((0, 3, 2), (12, 15, 1), (28, 31, 2), (64, 68, 2), (74, 76, 1), (88, 93, 2), (118, 120, 1),
                        (123, 127, 2)):
        front.fill("crate", x0, x1, 0, top)
    return {"": g, "-far": far, "-hills": hills, "-front": front}


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    write_tileset("kit", "../craftpix/2 Locations/Tiles/Tileset.png", 16, 11, KIT)
    write_tileset("frames", "../craftpix/5 GUI/Interface/Tileset.png", 15, 7, FRAMES)
    if "--maps" in sys.argv[1:]:
        for level, slices in (("meadow", meadow()), ("factory", factory())):
            for ending, slice_ in slices.items():
                write_map(level + ending, slice_)
