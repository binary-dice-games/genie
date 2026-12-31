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
# What every tile says about itself: its collision, and which tiles its block shows on
# the top and on the sides (docs/importing.md, "Maps for a side view").

GRASS, WARM, CRATE_TOP, STONE_TOP = "floors:0,1,2,3", "floors:4,5,6,7", "floors:8", "floors:10"
PLATE_TOP, SLAB_TOP, TREAD_TOP, GEM_TOP = "floors:11", "floors:12,13", "floors:14", "floors:16"


def block(ids, side, top):
    return {i: {"collision": "Full", "side": side, "top": top} for i in ids}


def plank(ids, top):
    return {i: {"collision": "Full", "one_way": True, "top": top} for i in ids}


KIT = {
    **block([0, 1, 2], "17", GRASS), **block([3, 4, 16, 17, 18, 19, 20, 32, 33, 34], "17", "17"),
    **block([6, 7, 8], "23", WARM), **block([9, 10, 22, 23, 24, 25, 26, 38, 39, 40], "23", "23"),
    **block([12, 13, 14, 15, 28, 29, 30, 31, 45, 46, 47], "28", PLATE_TOP),
    **block([64, 65, 66, 67, 68, 80, 81, 82, 83, 84, 96, 97, 98], "65", STONE_TOP),
    **block([70, 71, 72, 73, 74, 86, 87, 88, 89, 90, 102, 103, 104], "floors:13", SLAB_TOP),
    **block([76, 77, 78, 79, 92, 93, 94, 95, 109, 110, 111], "92", GEM_TOP),
    **block([128, 129, 130, 131, 132, 144, 145, 146, 147, 148, 160, 161, 162], "28", TREAD_TOP),
    **block([134, 135, 136, 137, 138, 150, 151, 152, 153, 154, 166, 167, 168], "134", CRATE_TOP),
    **plank([140, 141, 142], "floors:17"), **plank([156, 157, 158], "floors:18"), **plank([172, 173, 174], "floors:19"),
}
FRAMES = {
    **block([6, 7, 8, 9, 10, 21, 22, 23, 24, 25, 36, 37, 38], "kit:28", TREAD_TOP),
    **block([60, 61, 62, 63, 64, 75, 76, 77, 78, 79, 90, 91, 92], "76", "floors:9"),
}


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
KIT_ID, FRAME_ID, FLOOR_ID = 1, 201, 401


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


class Layer:
    """One layer of the map: blocks @p thickness deep whose fronts are in the row @p depth. Far layers are
    pale (@p opacity lets the sky through) and lie @p lower rows deeper, for perspective lifts them."""

    def __init__(self, name, depth, thickness, opacity=1.0, tint=None, lower=0):
        self.name, self.depth, self.thickness = name, depth, thickness
        self.opacity, self.tint, self.lower = opacity, tint, lower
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
            return nh < 0 or not 0 <= nx < WIDTH or self.cells.get((nx, nh)) == material
        row = 0 if not same(0, 1) else 2 if not same(0, -1) else 1
        column = 0 if not same(-1, 0) else 2 if not same(1, 0) else 1
        if row == column == 1:
            for corner, (dx, dh) in enumerate(((1, -1), (-1, -1), (1, 1), (-1, 1))):
                if not same(dx, dh):
                    return inner[corner]
        return edges[row * 3 + column]


def write_map(name, layers):
    lines = ['<?xml version="1.0" encoding="UTF-8"?>',
             f'<map version="1.10" orientation="orthogonal" renderorder="right-down" width="{WIDTH}" height="{HEIGHT}" '
             'tilewidth="16" tileheight="16" infinite="0">',
             f' <tileset firstgid="{KIT_ID}" source="kit.tsx"/>', f' <tileset firstgid="{FRAME_ID}" source="frames.tsx"/>',
             f' <tileset firstgid="{FLOOR_ID}" source="floors.tsx"/>']
    for number, layer in enumerate(layers, 1):
        tint = f' tintcolor="{layer.tint}"' if layer.tint else ""
        if layer.opacity < 1:
            tint += f' opacity="{layer.opacity}"'
        if layer.lower:
            tint += f' offsetx="0" offsety="{layer.lower * 16}"'
        lines += [f' <layer id="{number}" name="{layer.name}" width="{WIDTH}" height="{HEIGHT}"{tint}>', '  <properties>',
                  f'   <property name="depth" type="int" value="{layer.depth}"/>',
                  f'   <property name="thickness" type="int" value="{layer.thickness}"/>', '  </properties>',
                  '  <data encoding="csv">']
        rows = [",".join(str(layer.tile(x, h)) for x in range(WIDTH)) for h in range(HEIGHT - 1, -1, -1)]
        lines += [",\n".join(rows), '</data>', ' </layer>']
    lines.append('</map>\n')
    with open(os.path.join(OUT, name + ".tmx"), "w") as f:
        f.write("\n".join(lines))


PLATE = [[29, 30], [45, 46]]
LONG_PLATE = [[12, 13, 14]]
GEM = [[93, 94], [109, 110]]

# ── Level 1: Meadow ──────────────────────────────────────────────────────────


def meadow():
    g = Layer("Ground", 0, 3)
    # Screen 1: running, a step, planks, the first gap.
    g.fill("grass", 0, 21, 0, 3)
    g.fill("pillar", 0, 2, 4, 11)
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
    g.fill("pillar", 125, 127, 5, 12)

    far = Layer("Far", -9, 2, opacity=0.6, lower=5)
    for x, h in ((-0, 9), (13, 12), (29, 8), (45, 13), (61, 10), (77, 12), (94, 9), (109, 13), (123, 10)):
        far.fill("pillar", x, x + 2, 0, h + 4)
    for x, h in ((5, 6), (20, 9), (36, 5), (52, 8), (68, 5), (84, 8), (100, 5), (115, 7)):
        far.fill("crate", x, x + 5, h + 4, h + 5)
    hills = Layer("Hills", -18, 2, opacity=0.35, lower=8)
    for x0, x1, h in ((0, 12, 6), (8, 20, 4), (20, 37, 8), (38, 50, 5), (48, 66, 9), (67, 80, 6), (78, 96, 10),
                      (97, 110, 5), (108, 127, 8)):
        hills.fill("grass", x0, x1, 0, h + 7)
    front = Layer("Front", 3, 1, tint="#2b2940")
    for x0, x1, h in ((0, 4, 1), (15, 18, 0), (28, 31, 1), (53, 57, 1), (63, 65, 0), (83, 87, 1), (112, 114, 0),
                      (121, 127, 1)):
        front.fill("warm", x0, x1, 0, h)
    return [hills, far, g, front]


# ── Level 2: Factory ─────────────────────────────────────────────────────────


def factory():
    g = Layer("Ground", 0, 3)
    # Screen 1: crates, crumbling planks (prefabs) over the first pit.
    g.fill("metal", 0, 17, 0, 3)
    g.fill("metal", 0, 1, 4, 13)
    g.fill("crate", 9, 10, 4, 4)
    g.stamp(PLATE, 13, 5)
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
    g.fill("metal", 126, 127, 5, 13)

    far = Layer("Far", -9, 2, opacity=0.6, lower=5)
    for x, h in ((0, 13), (16, 9), (33, 12), (47, 9), (63, 13), (80, 10), (97, 12), (113, 9), (125, 13)):
        far.fill("metal", x, x + 2, 0, h + 4)
    for x, h in ((5, 9), (21, 6), (37, 7), (52, 5), (68, 8), (85, 6), (102, 8), (117, 5)):
        far.fill("girder", x, x + 6, h + 4, h + 5)
    hills = Layer("Hills", -18, 2, opacity=0.35, lower=8)
    for x0, x1, h in ((0, 10, 8), (11, 22, 5), (22, 38, 10), (39, 52, 6), (52, 66, 9), (67, 84, 5), (84, 98, 11),
                      (99, 112, 7), (112, 127, 9)):
        hills.fill("stone", x0, x1, 0, h + 7)
    front = Layer("Front", 3, 1, tint="#211f30")
    for x0, x1, h in ((0, 3, 1), (12, 15, 0), (28, 31, 1), (64, 68, 1), (74, 76, 0), (88, 93, 1), (118, 120, 0),
                      (123, 127, 1)):
        front.fill("crate", x0, x1, 0, h)
    return [hills, far, g, front]


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    write_tileset("kit", "../craftpix/2 Locations/Tiles/Tileset.png", 16, 11, KIT)
    write_tileset("frames", "../craftpix/5 GUI/Interface/Tileset.png", 15, 7, FRAMES)
    write_tileset("floors", "../own/floors.png", 4, 5, {})
    if "--maps" in sys.argv[1:]:
        write_map("meadow", meadow())
        write_map("factory", factory())
