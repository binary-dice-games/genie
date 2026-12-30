#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Feasibility prototype for spec/71_block_shapes: shapes that fill a grid cell,
drawn as quads in painter's order (no depth buffer) with genie's projections.

  python3 block_shapes.py check            uv joins, quad counts, draw order
  python3 block_shapes.py render OUT_DIR   pictures of the shapes in three views
  python3 block_shapes.py guides OUT_DIR [SIZE]
      reference tiles for artists, SIZE pixels wide (default 256): SHAPE/SIDE.png
      with the edges of the shape's faces, and SHAPE.png, a sheet of its tiles and
      the shape wearing them

Needs numpy and Pillow. Cell coordinates: x east, y south, z up, 0..1. Every face
of a shape names the cell side whose tile it shows (`side`), as in DESIGN 3.3.
"""
import math
import os
import random
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
TERRAIN = os.path.join(HERE, "../../../projects/demo/assets/textures/terrain")
SIDES = ("south", "west", "north", "east")


# ── Projection of the cell's tiles onto a face (DESIGN 3.3) ──────────────────

def planar_uv(side, p):
    """Where the tile painted on `side` of the cell shows point p: straight in."""
    x, y, z = p
    return {"top": (x, y), "south": (x, 1 - z), "north": (1 - x, 1 - z), "west": (y, 1 - z),
            "east": (1 - y, 1 - z)}[side]


class Face:
    def __init__(self, side, points, uv=None):
        """`side` None: a surface with no slot, which only ever shows the block's color."""
        self.side = side
        self.p = [tuple(map(float, q)) for q in points]
        self.uv = uv or [planar_uv(side or "top", q) for q in self.p]
        a, b, c = (np.array(self.p[i]) for i in (0, 1, 2))
        n = np.cross(b - a, c - a)
        if np.linalg.norm(n) < 1e-9:  # a quad whose first corner is doubled
            n = np.cross(c - a, np.array(self.p[3]) - a)
        self.n = n / np.linalg.norm(n)


class Shape:
    """`parts`: convex pieces, each a list of faces. `foot`: the outline on the ground."""

    def __init__(self, parts, foot, height, top_at=None):
        self.parts, self.foot, self.height = parts, foot, height
        self.top_at = top_at or (lambda x, y: height)
        for part in parts:  # outward normals
            middle = np.mean([q for f in part for q in f.p], axis=0)
            for f in part:
                if np.dot(f.n, np.mean(f.p, axis=0) - middle) < 0:
                    f.n = -f.n

    def faces(self):
        return [f for part in self.parts for f in part]


def side_of(nx, ny):
    """The side of the cell a direction on the ground points at."""
    if abs(ny) >= abs(nx) - 1e-9:
        return "south" if ny > 0 else "north"
    return "east" if nx > 0 else "west"


def fan(side, pts):
    """A convex cap as quads (a triangle doubles its last corner)."""
    out = []
    for i in range(1, len(pts) - 1, 2):
        out.append(Face(side, [pts[0], pts[i], pts[i + 1], pts[min(i + 2, len(pts) - 1)]]))
    return out


def prism(foot, h=1.0, z0=0.0):
    n = len(foot)
    faces = []
    for i in range(n):
        (ax, ay), (bx, by) = foot[i], foot[(i + 1) % n]
        s = side_of(by - ay, ax - bx)
        faces.append(Face(s, [(ax, ay, h), (bx, by, h), (bx, by, z0), (ax, ay, z0)]))
    return faces + fan("top", [(x, y, h) for x, y in foot])


SQUARE = [(0, 0), (1, 0), (1, 1), (0, 1)]


def box(x0, y0, x1, y1, h, z0=0.0):
    return prism([(x0, y0), (x1, y0), (x1, y1), (x0, y1)], h, z0)


def arc_u(t):
    """Azimuth t (0 = south, turning to the east, in quarters) as (side, u): a quarter
    turn shows one whole tile, so the four tiles join as around a cube."""
    q = math.floor(t + 0.5 + 1e-9)
    return ("south", "east", "north", "west")[q % 4], t - q + 0.5


def ring(center, r, t0, t1, n):
    return [(center[0] + r * math.sin(t0 + (t1 - t0) * i / n), center[1] + r * math.cos(t0 + (t1 - t0) * i / n))
            for i in range(n + 1)]


def lathe(profile, segments, center=(0.5, 0.5), t0=0.0, t1=2 * math.pi, crop=1.0):
    """Curved side: `profile` lists (radius, z) from the bottom up. Where the shape gets
    narrower it shows less of the tile's width, so the art keeps its size and each
    quarter of a cone is one triangle of its tile, as a side of a pyramid is."""
    widest = max(r for r, _ in profile)
    faces = []
    quarter = math.pi / 2
    for i in range(segments):
        a, b = t0 + (t1 - t0) * i / segments, t0 + (t1 - t0) * (i + 1) / segments
        side, um = arc_u((a + b) / 2 / quarter)
        du = (b - a) / quarter / 2
        across = lambda u, r: 0.5 + (u - 0.5) * crop * r / widest
        at = lambda t, r, z: (center[0] + r * math.sin(t), center[1] + r * math.cos(t), z)
        for (r0, z0), (r1, z1) in zip(profile, profile[1:]):
            uv = [(across(um - du, r1), 1 - z1), (across(um + du, r1), 1 - z1),
                  (across(um + du, r0), 1 - z0), (across(um - du, r0), 1 - z0)]
            faces.append(Face(side, [at(a, r1, z1), at(b, r1, z1), at(b, r0, z0), at(a, r0, z0)], uv))
    return faces


def cylinder(r, h=1.0, segments=16, crop=1.0):
    pts = ring((0.5, 0.5), r, 0, 2 * math.pi, segments)[:-1]
    return Shape([lathe([(r, 0), (r, h)], segments, crop=crop) + fan("top", [(x, y, h) for x, y in pts])], pts, h)


def wedge(low=0.0, high=1.0):
    """Rises to the north."""
    slope = Face("top", [(0, 0, high), (1, 0, high), (1, 1, low), (0, 1, low)])
    faces = [slope, Face("north", [(1, 0, high), (0, 0, high), (0, 0, 0), (1, 0, 0)]),
             Face("east", [(1, 1, low), (1, 0, high), (1, 0, 0), (1, 1, 0)]),
             Face("west", [(0, 0, high), (0, 1, low), (0, 1, 0), (0, 0, 0)])]
    if low > 0:
        faces.append(Face("south", [(0, 1, low), (1, 1, low), (1, 1, 0), (0, 1, 0)]))
    return Shape([faces], SQUARE, high, lambda x, y: low + (high - low) * (1 - y))


def barrel(segments=8):
    """Half a cylinder lying east-west."""
    faces, end = [], []
    for i in range(segments + 1):
        a = math.pi * i / segments
        end.append((0.5 + 0.5 * math.cos(a), 0.5 * math.sin(a)))
    for i in range(segments):
        (ya, za), (yb, zb) = end[i], end[i + 1]
        steep = abs(yb - ya) < abs(zb - za)
        side = ("south" if ya > 0.5 else "north") if steep else "top"
        faces.append(Face(side, [(0, yb, zb), (1, yb, zb), (1, ya, za), (0, ya, za)]))
    for x, side in ((1, "east"), (0, "west")):
        faces += fan(side, [(x, y, z) for y, z in end])
    return Shape([faces], SQUARE, 0.5, lambda x, y: math.sqrt(max(0, 0.25 - (y - 0.5) ** 2)))


def dome(segments=16):
    """Half a ball. Its flatter cap shows the top's tile from straight above: sides
    reaching the middle would squeeze theirs into a star."""
    arc = [(0.5 * math.cos(a), 0.5 * math.sin(a)) for a in (0, math.pi / 6, math.pi / 3)]
    rim = [(x, y, arc[-1][1]) for x, y in ring((0.5, 0.5), arc[-1][0], 0, 2 * math.pi, segments)]
    tip = (0.5, 0.5, 0.5)
    cap = [Face("top", [tip, tip, b, a]) for a, b in zip(rim, rim[1:])]
    return Shape([lathe(arc, segments) + cap], ring((0.5, 0.5), 0.5, 0, 2 * math.pi, segments)[:-1], 0.5,
                 lambda x, y: math.sqrt(max(0, .25 - (x - .5) ** 2 - (y - .5) ** 2)))


def extruded(profile):
    """A convex outline in (y, z), listed from the south over the top to the north,
    drawn out from west to east. Steep faces show a side, the others the top."""
    faces = []
    for (ya, za), (yb, zb) in zip(profile, profile[1:]):
        steep = abs(yb - ya) < abs(zb - za)
        side = ("south" if ya > 0.5 else "north") if steep else "top"
        faces.append(Face(side, [(0, yb, zb), (1, yb, zb), (1, ya, za), (0, ya, za)]))
    for x, side in ((1, "east"), (0, "west")):
        faces += fan(side, [(x, y, z) for y, z in profile])
    return faces


def rounded_edge(segments=4):
    """A cube whose upper south edge is rounded, radius half a cell."""
    arc = [(0.5 + 0.5 * math.cos(a), 0.5 + 0.5 * math.sin(a)) for a in np.linspace(0, math.pi / 2, segments + 1)]
    return Shape([extruded([(1, 0)] + arc + [(0, 1), (0, 0)])], SQUARE, 1,
                 lambda x, y: 1 if y < .5 else .5 + math.sqrt(max(0, .25 - (y - .5) ** 2)))


def gable():
    """A roof whose ridge runs east-west."""
    faces = [Face("top", [(0, .5, 1), (1, .5, 1), (1, 1, 0), (0, 1, 0)]),
             Face("top", [(1, .5, 1), (0, .5, 1), (0, 0, 0), (1, 0, 0)]),
             Face("east", [(1, .5, 1), (1, .5, 1), (1, 0, 0), (1, 1, 0)]),
             Face("west", [(0, .5, 1), (0, .5, 1), (0, 1, 0), (0, 0, 0)])]
    return Shape([faces], SQUARE, 1, lambda x, y: 1 - abs(2 * y - 1))


def triangle(side, a, b, c):
    return Face(side, [a, a, b, c])


def outer_corner():
    """The corner of a hip roof: high at the north-west, down to the south and east."""
    top = (0, 0, 1)
    faces = [triangle("top", top, (1, 1, 0), (0, 1, 0)), triangle("top", top, (1, 0, 0), (1, 1, 0)),
             triangle("north", top, (0, 0, 0), (1, 0, 0)), triangle("west", top, (0, 1, 0), (0, 0, 0))]
    return Shape([faces], SQUARE, 1, lambda x, y: min(1 - x, 1 - y))


def inner_corner():
    """The valley where two slopes meet: low only at the south-east corner."""
    a, low = (0, 0, 1), (1, 1, 0)
    east = [triangle("top", a, (1, 0, 1), low), triangle("east", (1, 0, 1), (1, 0, 0), low),
            Face("north", [(1, 0, 1), a, (0, 0, 0), (1, 0, 0)])]
    south = [triangle("top", a, low, (0, 1, 1)), triangle("south", (0, 1, 1), low, (0, 1, 0)),
             Face("west", [a, (0, 1, 1), (0, 1, 0), (0, 0, 0)])]
    return Shape([east, south], SQUARE, 1, lambda x, y: max(1 - x, 1 - y))


def rounded():
    """A cube whose south-east edge is rounded, radius half a cell."""
    arc = ring((0.5, 0.5), 0.5, 0, math.pi / 2, 4)
    foot = [(0, 0), (0, 1)] + arc + [(1, 0)]
    faces = lathe([(0.5, 0), (0.5, 1)], 4, t0=0, t1=math.pi / 2)
    faces += [Face("south", [(0, 1, 1), (.5, 1, 1), (.5, 1, 0), (0, 1, 0)]),
              Face("east", [(1, .5, 1), (1, 0, 1), (1, 0, 0), (1, .5, 0)]),
              Face("north", [(1, 0, 1), (0, 0, 1), (0, 0, 0), (1, 0, 0)]),
              Face("west", [(0, 0, 1), (0, 1, 1), (0, 1, 0), (0, 0, 0)])]
    return Shape([faces + fan("top", [(x, y, 1) for x, y in foot])], foot, 1)


def quarter_round():
    arc = ring((0, 0), 1, 0, math.pi / 2, 6)
    foot = [(0, 0)] + arc
    # One quarter turn is two tiles, as the two sides of the cell it replaces.
    faces = lathe([(1, 0), (1, 1)], 6, center=(0, 0), t0=0, t1=math.pi / 2)
    for f in faces:  # south shows its 0..1 over the first eighth of a turn
        ts = [math.atan2(q[0], q[1]) / (math.pi / 4) for q in f.p]
        f.uv = [((t if f.side == "south" else t - 1), 1 - q[2]) for t, q in zip(ts, f.p)]
    faces += [Face("north", [(1, 0, 1), (0, 0, 1), (0, 0, 0), (1, 0, 0)]),
              Face("west", [(0, 0, 1), (0, 1, 1), (0, 1, 0), (0, 0, 0)])]
    return Shape([faces + fan("top", [(x, y, 1) for x, y in foot])], foot, 1)


def pyramid():
    c = (0.5, 0.5, 1)
    f = [Face("south", [c, c, (1, 1, 0), (0, 1, 0)]), Face("east", [c, c, (1, 0, 0), (1, 1, 0)]),
         Face("north", [c, c, (0, 0, 0), (1, 0, 0)]), Face("west", [c, c, (0, 1, 0), (0, 0, 0)])]
    return Shape([f], SQUARE, 1, lambda x, y: 2 * min(x, y, 1 - x, 1 - y))


def stairs(steps=4):
    parts = []
    for i in range(steps):
        y1, z0, z1 = 1 - i / steps, i / steps, (i + 1) / steps
        y0 = y1 - 1 / steps
        step = [Face("top", [(0, y0, z1), (1, y0, z1), (1, y1, z1), (0, y1, z1)]),
                Face("south", [(0, y1, z1), (1, y1, z1), (1, y1, z0), (0, y1, z0)]),
                Face("east", [(1, y1, z1), (1, y0, z1), (1, y0, 0), (1, y1, 0)]),
                Face("west", [(0, y0, z1), (0, y1, z1), (0, y1, 0), (0, y0, 0)])]
        if i == steps - 1:
            step.append(Face("north", [(1, y0, 1), (0, y0, 1), (0, y0, 0), (1, y0, 0)]))
        parts.append(step)
    return Shape(parts, SQUARE, 1, lambda x, y: min(1.0, (math.floor((1 - y) * steps + 1e-9) + 1) / steps))


THICK = 1 / 16


def thin_wall(sides):
    """One upright panel inside each of the cell's `sides`, meeting in mitred corners
    (DESIGN 3.2). Each panel is a shape, and an item in the draw order, of its own."""
    out = []
    for q, side in enumerate(SIDES):
        if side not in sides:
            continue
        # Built on the south side and turned: x runs from the west end to the east end.
        before, after = SIDES[(q + 1) % 4] in sides, SIDES[(q + 3) % 4] in sides
        a, b = THICK * before, 1 - THICK * after
        foot = [(0, 1), (1, 1), (b, 1 - THICK), (a, 1 - THICK)]
        faces = [Face("south", [(0, 1, 1), (1, 1, 1), (1, 1, 0), (0, 1, 0)]),
                 Face(None, [(b, 1 - THICK, 1), (a, 1 - THICK, 1), (a, 1 - THICK, 0), (b, 1 - THICK, 0)])]
        faces += fan(None, [(x, y, 1) for x, y in foot])
        if not before:
            faces.append(Face(None, [(0, 1 - THICK, 1), (0, 1, 1), (0, 1, 0), (0, 1 - THICK, 0)]))
        if not after:
            faces.append(Face(None, [(1, 1, 1), (1, 1 - THICK, 1), (1, 1 - THICK, 0), (1, 1, 0)]))
        out.append(turned(Shape([faces], foot, 1), q))
    return out


def circle(r, n=16):
    return ring((0.5, 0.5), r, 0, 2 * math.pi, n)[:-1]


CATALOGUE = {
    "cube": lambda: Shape([prism(SQUARE)], SQUARE, 1),
    "slab_low": lambda: Shape([prism(SQUARE, 0.25)], SQUARE, 0.25),
    "slab": lambda: Shape([prism(SQUARE, 0.5)], SQUARE, 0.5),
    "slab_high": lambda: Shape([prism(SQUARE, 0.75)], SQUARE, 0.75),
    "half": lambda: Shape([box(0, 0.5, 1, 1, 1)], [(0, .5), (1, .5), (1, 1), (0, 1)], 1),
    "panel": lambda: Shape([box(0, 0.75, 1, 1, 1)], [(0, .75), (1, .75), (1, 1), (0, 1)], 1),
    "diagonal": lambda: Shape([prism([(0, 0), (1, 0), (0, 1)])], [(0, 0), (1, 0), (0, 1)], 1),
    "wedge": wedge,
    "wedge_low": lambda: wedge(0, 0.5),
    "wedge_high": lambda: wedge(0.5, 1),
    "outer_corner": outer_corner,
    "inner_corner": inner_corner,
    "stairs": stairs,
    "gable": gable,
    "pyramid": pyramid,
    "rounded": rounded,
    "quarter": quarter_round,
    "cylinder": lambda: cylinder(0.5),
    "column": lambda: cylinder(0.25, segments=12, crop=0.5),
    "pole": lambda: cylinder(0.125, segments=8, crop=0.25),
    "cone": lambda: Shape([lathe([(0.5, 0), (0, 1)], 16)], circle(0.5), 1,
                          lambda x, y: max(0, 1 - 2 * math.hypot(x - .5, y - .5))),
    "dome": dome,
    "barrel": barrel,
    "rounded_edge": rounded_edge,
}
SHAPES = {name: make() for name, make in CATALOGUE.items()}
# Surfaces without thickness (DESIGN 3.2): the engine turns the Card to the viewer.
# Apart, as the draw order check only takes solids.
_MIDDLE = Face("south", [(0, .5, 1), (1, .5, 1), (1, .5, 0), (0, .5, 0)])
_BACK = Face("north", [(1, .5, 1), (0, .5, 1), (0, .5, 0), (1, .5, 0)])
_STRIP = [(0, .47), (1, .47), (1, .53), (0, .53)]
FLAT = {"card": Shape([[_MIDDLE]], _STRIP, 1), "sheet": Shape([[_MIDDLE, _BACK]], _STRIP, 1)}


def turned(shape, quarters):
    """The shape turned to the right about the cell's middle. Its tiles stay on their
    sides of the cell: a face turned from south to west shows the west tile."""
    quarters %= 4
    if not quarters:
        return shape

    def turn(p):
        x, y = p[0], p[1]
        for _ in range(quarters):
            x, y = 1 - y, x
        return (x, y) + tuple(p[2:])

    def face(f):
        q = [turn(p) for p in f.p]
        if f.side == "top":
            # A slope keeps the tile's top uphill; a level top stays with the map.
            return Face("top", q, f.uv if abs(f.n[2]) < 0.999 else None)
        if f.side is None:
            return Face(None, q)
        return Face(SIDES[(SIDES.index(f.side) + quarters) % 4], q, f.uv)

    def top_at(x, y):
        for _ in range(quarters):
            x, y = y, 1 - x
        return shape.top_at(x, y)

    return Shape([[face(f) for f in part] for part in shape.parts], [turn(p) for p in shape.foot], shape.height, top_at)


# ── Views: genie's view_2d, camera at the origin ─────────────────────────────

class View:
    def __init__(self, kind, size, zoom, camera=(0, 0), perspective=0.0):
        self.kind, self.size, self.zoom, self.camera, self.persp = kind, size, zoom, camera, perspective

    def turn(self, x, y):
        x, y = x - self.camera[0], y - self.camera[1]
        return ((x - y) * math.sqrt(.5), (x + y) * math.sqrt(.5)) if self.kind == "isometric" else (x, y)

    def project(self, p):
        """Screen x, y and clip w of a point (heights are not foreshortened)."""
        qx, qy = self.turn(p[0], p[1])
        squash = 0.5 if self.kind == "isometric" else 1.0
        w = max(1 - self.persp * 2 * self.zoom / self.size[1] * squash * qy, 0.02)
        k = self.zoom / w
        return self.size[0] / 2 + qx * k, self.size[1] / 2 + (qy * squash - p[2]) * k, w

    def near(self, p):
        """Grows toward the viewer along a line of sight."""
        return self.turn(p[0], p[1])[1]


def block_key(view, cell):
    """Back to front order of whole cells: exact, because their boxes are disjoint."""
    x, y, z = cell
    if view.kind == "isometric":
        return (x + y, z)
    return (y, z, -abs(x + 0.5 - view.camera[0]))


def item_key(view, cell, shape):
    """Blocks by cell; the panels of one cell's thin walls far to near."""
    return block_key(view, cell) + (round(view.near(np.mean(shape.foot, axis=0)), 6),)


def ordered_parts(view, shape):
    """Convex pieces of one shape, far to near, bottom up."""
    middle = lambda part: np.mean(list({(round(q[0], 6), round(q[1], 6)) for f in part for q in f.p}), axis=0)
    return sorted(shape.parts, key=lambda p: round(view.near(middle(p)), 6))


def screen_quad(view, f, cell):
    pts = [view.project((p[0] + cell[0], p[1] + cell[1], p[2] + cell[2])) for p in f.p]
    area = sum(pts[i][0] * pts[(i + 1) % 4][1] - pts[(i + 1) % 4][0] * pts[i][1] for i in range(4))
    return pts, area


def visible_faces(view, shape, cell):
    for part in ordered_parts(view, shape):
        for f in part:
            pts, area = screen_quad(view, f, cell)
            n = f.n
            qx, qy = view.turn(n[0] + view.camera[0], n[1] + view.camera[1])
            squash = 0.5 if view.kind == "isometric" else 1.0
            # Toward the viewer: ground depth grows as height does along a sight line.
            facing = qy + n[2] * squash if not view.persp else None
            if facing is not None:
                if facing <= 1e-6:
                    continue
            elif area * winding(f) <= 1e-6:
                continue
            yield f, pts


def winding(f):
    a, b, c, d = map(np.array, f.p)
    n = np.cross(b - a, c - a) + np.cross(c - a, d - a)
    return 1 if np.dot(n, f.n) > 0 else -1


# ── Rasterizer ───────────────────────────────────────────────────────────────

def raster(pts, shape_hw):
    """Pixels of a quad (two triangles, 0-1-2 and 0-2-3): ys, xs and corner weights."""
    for tri in ((0, 1, 2), (0, 2, 3)):
        (x0, y0, _), (x1, y1, _), (x2, y2, _) = (pts[i] for i in tri)
        den = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
        if abs(den) < 1e-9:
            continue
        xa, xb = max(0, int(min(x0, x1, x2) - .5)), min(shape_hw[1] - 1, int(max(x0, x1, x2) + .5))
        ya, yb = max(0, int(min(y0, y1, y2) - .5)), min(shape_hw[0] - 1, int(max(y0, y1, y2) + .5))
        if xa > xb or ya > yb:
            continue
        ys, xs = np.mgrid[ya:yb + 1, xa:xb + 1]
        px, py = xs + .5, ys + .5
        b1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / den
        b2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / den
        b0 = 1 - b1 - b2
        ok = (b0 >= -1e-7) & (b1 >= -1e-7) & (b2 >= -1e-7)
        if ok.any():
            weights = np.zeros((4, int(ok.sum())))
            for i, b in zip(tri, (b0, b1, b2)):
                weights[i] = b[ok]
            yield ys[ok], xs[ok], weights


# ── Checks ───────────────────────────────────────────────────────────────────

def check_uv():
    """A face lying on a side of the cell shows what the cube's face shows there, and
    where two faces share an edge their tiles meet as on the cube."""
    plane = {"south": lambda p: p[1] > 1 - 1e-6, "north": lambda p: p[1] < 1e-6, "east": lambda p: p[0] > 1 - 1e-6,
             "west": lambda p: p[0] < 1e-6, "top": lambda p: p[2] > 1 - 1e-6}
    bad = checked = 0
    for name, base in SHAPES.items():
        if name in ("column", "pole"):
            continue
        for q in range(4):
            for f in turned(base, q).faces():
                if all(plane[f.side](p) for p in f.p):
                    checked += 1
                    bad += any(max(abs(a - b) for a, b in zip(uv, planar_uv(f.side, p))) > 1e-6
                               for uv, p in zip(f.uv, f.p))
                if any(not -1e-6 <= c <= 1 + 1e-6 for uv in f.uv for c in uv):
                    bad += 1
    for mask in range(1, 16):
        for f in (f for panel in thin_wall([s for i, s in enumerate(SIDES) if mask >> i & 1]) for f in panel.faces()):
            if f.side:
                checked += 1
                bad += not plane[f.side](f.p[0]) or any(max(abs(a - b) for a, b in zip(uv, planar_uv(f.side, p))) > 1e-6
                                                        for uv, p in zip(f.uv, f.p))
    print(f"uv: {checked} faces on a side of the cell checked, {bad} differ from the cube's")
    # Where side faces meet: inside one tile, and where two tiles meet.
    twice = [name for name in SHAPES for side, used in tile_use(name, 128).items() if (used > 1).sum() > 128]
    print(f"uv: tiles with a pixel that shows in two places: {twice or 'none'}")
    bad += len(twice)
    inside_tile, seams = {}, {}
    for name in ("cube", "rounded", "quarter", "cylinder", "column", "cone", "dome"):
        at = {}
        for f in SHAPES[name].faces():
            if f.side != "top":
                for p, uv in zip(f.p, f.uv):
                    at.setdefault(tuple(round(c, 5) for c in p), []).append((SIDES[::-1].index(f.side), *uv))
        same = seam = 0.0
        for uvs in at.values():
            for a in uvs:
                for b in uvs:
                    if a[0] == b[0]:
                        same = max(same, abs(a[1] - b[1]), abs(a[2] - b[2]))
                    else:
                        d = abs(a[0] + a[1] - b[0] - b[1]) % 4
                        seam = max(seam, min(d, 4 - d) if uvs[0][2] > .999 or name not in ("cone", "dome") else 0)
        inside_tile[name], seams[name] = round(same, 3), round(seam, 3)
    print("uv: largest jump between faces inside one tile:", inside_tile)
    print("uv: largest jump where two tiles meet (cone and dome: at the base):", seams)
    bad += max(inside_tile.values()) > 1e-6
    return bad


def check_quads():
    iso, top = View("isometric", (100, 100), 32), View("top", (100, 100), 32)
    print("quads drawn per block (worst turn):  shape, all faces, isometric, top")
    for name, s in SHAPES.items():
        counts = [max(sum(1 for _ in visible_faces(v, turned(s, q), (0, 0, 0))) for q in range(4)) for v in (iso, top)]
        print(f"  {name:11s} {len(s.faces()):3d} {counts[0]:3d} {counts[1]:3d}")


def column_span(view, foot, s):
    """Depth range of a convex outline (view space) on screen column s."""
    lo, hi = math.inf, -math.inf
    for i in range(len(foot)):
        (ax, ay), (bx, by) = foot[i], foot[(i + 1) % len(foot)]
        if (ax - s) * (bx - s) <= 0:
            for y in ((ay, by) if abs(ax - bx) < 1e-9 else (ay + (by - ay) * (s - ax) / (bx - ax),)):
                lo, hi = min(lo, y), max(hi, y)
    return lo, hi


HALF, TALL, BODY = 0.25, 0.9, 0.2


def relation(view, obj, block):
    """-1: the object is drawn before the block, 1: after it, 0: no matter (DESIGN 4.2)."""
    (ox, oy, oz), (cell, shape) = obj, block
    qx, qy = view.turn(ox, oy)
    foot = [view.turn(x + cell[0], y + cell[1]) for x, y in shape.foot]
    left, right = max(min(p[0] for p in foot), qx - HALF), min(max(p[0] for p in foot), qx + HALF)
    if left >= right - 1e-6:
        return 0
    squash = 0.5 if view.kind == "isometric" else 1.0
    bottom, top = cell[2], cell[2] + shape.height
    lo, hi = column_span(view, foot, min(max(qx, left + 1e-6), right - 1e-6))
    if qy * squash - oz <= lo * squash - top or qy * squash - oz - TALL >= hi * squash - bottom:
        return 0  # apart on every screen column they share: higher but behind, or lower but in front
    lx, ly = ox - cell[0], oy - cell[1]
    if oz >= top - 1e-6:
        return 1
    if oz + TALL <= bottom + 1e-6:
        return -1
    if inside(shape.foot, lx, ly) and oz >= bottom + shape.top_at(lx, ly) - 0.26:
        # Stands on it: after it, unless it is on the far side and the crest hides its feet.
        return -1 if crest_hides(view, shape, lx, ly, oz - bottom, squash) else 1
    return 1 if qy > (lo + hi) / 2 else -1


def crest_hides(view, shape, x, y, z, squash):
    """Whether the shape rises toward the viewer faster than the line of sight does."""
    s = math.sqrt(.5)
    dx, dy = (s, s) if view.kind == "isometric" else (0, 1)
    for i in range(1, 29):
        d = i / 20
        px, py = x + dx * d, y + dy * d
        if not (0 <= px <= 1 and 0 <= py <= 1 and inside(shape.foot, px, py)):
            return False
        if shape.top_at(px, py) > z + squash * d + 0.02:
            return True
    return False


def inside(foot, x, y, grow=0.0):
    sign = 0
    for i in range(len(foot)):
        (ax, ay), (bx, by) = foot[i], foot[(i + 1) % len(foot)]
        length = math.hypot(bx - ax, by - ay)
        c = ((bx - ax) * (y - ay) - (by - ay) * (x - ax)) / length
        if abs(c) <= grow:
            continue
        if sign and (c > 0) != (sign > 0):
            return False
        sign = 1 if c > 0 else -1
    return True


def distance(foot, x, y):
    if inside(foot, x, y):
        return 0.0
    best = math.inf
    for i in range(len(foot)):
        (ax, ay), (bx, by) = foot[i], foot[(i + 1) % len(foot)]
        dx, dy = bx - ax, by - ay
        t = min(1, max(0, ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy)))
        best = min(best, math.hypot(ax + t * dx - x, ay + t * dy - y))
    return best


def draw_order(view, blocks, objects):
    """Blocks by cell; each object tied to the blocks its card meets; then a topological sort."""
    blocks = sorted(blocks, key=lambda b: item_key(view, *b))
    n = len(blocks)
    after = [[] for _ in range(n + len(objects))]
    waits = [0] * (n + len(objects))

    def tie(a, b):
        after[a].append(b)
        waits[b] += 1

    span = []
    for cell, shape in blocks:
        xs = [view.turn(x + cell[0], y + cell[1])[0] for x, y in shape.foot]
        span.append((min(xs), max(xs)))
    for i in range(n):  # only blocks that share screen columns have an order
        for k in range(i):
            if min(span[i][1], span[k][1]) > max(span[i][0], span[k][0]) + 1e-6:
                tie(k, i)
    for j, o in enumerate(objects):
        for i, b in enumerate(blocks):
            r = relation(view, o, b)
            if r > 0:
                tie(i, n + j)
            elif r < 0:
                tie(n + j, i)
        for k in range(j):
            if abs(view.turn(*o[:2])[0] - view.turn(*objects[k][:2])[0]) >= 2 * HALF:
                continue
            a, b = (j, k) if view.near(o) < view.near(objects[k]) else (k, j)
            tie(n + a, n + b)
    out, left, cycles = [], set(range(len(after))), 0
    while left:
        ready = [i for i in left if waits[i] == 0]
        if not ready:  # no right order: the farthest goes
            cycles += 1
            near = lambda i: view.near(objects[i - n]) if i >= n else view.near([c + .5 for c in blocks[i][0]])
            ready = [min(left, key=near)]
        i = min(ready)
        left.discard(i)
        out.append(blocks[i] if i < n else objects[i - n])
        for k in after[i]:
            waits[k] -= 1
    return out, cycles


def pierces(view, obj, blocks):
    """Whether the object's flat card cuts into a block: no draw order is right then."""
    dx, dy = (math.sqrt(.5), -math.sqrt(.5)) if view.kind == "isometric" else (1, 0)
    for cell, shape in blocks:
        for a in np.linspace(-HALF, HALF, 21):
            x, y = obj[0] + a * dx - cell[0], obj[1] + a * dy - cell[1]
            if 0 <= x <= 1 and 0 <= y <= 1 and inside(shape.foot, x, y):
                low, high = max(obj[2], cell[2]), min(obj[2] + TALL, cell[2] + shape.top_at(x, y))
                if high - low > 0.02:
                    return True
    return False


def random_scene(rng, names):
    blocks, tops = [], {}
    for x in range(5):
        for y in range(5):
            h = rng.choice((0, 0, 0, 1, 1, 2))
            for z in range(h):
                name = rng.choice(names) if z == h - 1 else "cube"
                if name == "thin":
                    sides = [side for side in SIDES if rng.random() < .5] or ["south"]
                    blocks += [((x, y, z), panel) for panel in thin_wall(sides)]
                    continue
                blocks.append(((x, y, z), turned(SHAPES[name], rng.randrange(4))))
            tops[x, y] = h
    objects = []
    for _ in range(200):
        if len(objects) == 4:
            break
        x, y = rng.uniform(.3, 4.7), rng.uniform(.3, 4.7)
        cell = (int(x), int(y))
        h = tops[cell]
        z = 0.0
        if h:  # beside a narrow shape in its cell, or on it
            here = [b for b in blocks if b[0] == cell + (h - 1,)]
            c, s = here[0]
            z = float(h - 1)
            if any(distance(b[1].foot, x - c[0], y - c[1]) < BODY for b in here[1:]):
                continue
            if distance(s.foot, x - c[0], y - c[1]) < BODY:
                z += s.top_at(x - c[0], y - c[1])
                if not inside(s.foot, x - c[0], y - c[1]):
                    continue
        # A body keeps its radius from everything that stands higher than its feet.
        if any(b[0] != cell + (int(z),) and b[0][2] + b[1].height > z + .3 and b[0][2] < z + TALL and
               distance([(px + b[0][0], py + b[0][1]) for px, py in b[1].foot], x, y) < BODY for b in blocks):
            continue
        objects.append((x, y, z))
    return blocks, objects


def check_order(scenes=300):
    names = list(SHAPES) + ["thin"] * 3
    for kind in ("isometric", "top"):
        rng = random.Random(71)
        size, zoom = (260, 260), 30
        block_px = block_bad = obj_px = cycles = 0
        # Cards clear of every block, and cards that cut into one.
        count, bad, bad_px = [0, 0], [0, 0], [0, 0]
        for _ in range(scenes):
            blocks, objects = random_scene(rng, names)
            view = View(kind, size, zoom, camera=(2.5, 2.5))
            order, c = draw_order(view, blocks, objects)
            cycles += c
            owner = np.zeros(size[::-1], int)
            truth = np.zeros(size[::-1], int)
            depth = np.full(size[::-1], -1e9)
            edge = np.zeros(size[::-1], bool)
            tag = 0
            is_obj, cut = {0: False}, {}
            for item in order:
                quads = []
                if len(item) == 3 and not isinstance(item[1], Shape):
                    qx, qy = view.turn(item[0], item[1])
                    s = math.sqrt(.5)
                    dx, dy = (s, -s) if kind == "isometric" else (1, 0)
                    p = [(item[0] + a * dx * HALF, item[1] + a * dy * HALF, item[2] + h)
                         for a, h in ((-1, TALL), (1, TALL), (1, 0), (-1, 0))]
                    quads.append((p, [view.project(q) for q in p]))
                    tag += 1
                    is_obj[tag] = True
                    cut[tag] = int(pierces(view, item, blocks))
                    count[cut[tag]] += 1
                    tags = [tag]
                else:
                    cell, shape = item
                    tags = []
                    for f, pts in visible_faces(view, shape, cell):
                        quads.append(([(a + cell[0], b + cell[1], c + cell[2]) for a, b, c in f.p], pts))
                        tag += 1
                        is_obj[tag] = False
                        tags.append(tag)
                for t, (p, pts) in zip(tags, quads):
                    near = np.array([view.near(q) for q in p])
                    for ys, xs, w in raster(pts, size[::-1]):
                        owner[ys, xs] = t
                        d = near @ w
                        tie = np.abs(d - depth[ys, xs]) < 0.03  # surfaces that touch
                        edge[ys, xs] |= tie
                        win = d > depth[ys, xs]
                        truth[ys[win], xs[win]] = t
                        depth[ys[win], xs[win]] = d[win]
            objs = np.vectorize(lambda t: is_obj[t])
            wrong = (owner != truth) & ~edge
            either = objs(owner) | objs(truth)
            block_px += int(((truth > 0) & ~either).sum())
            block_bad += int((wrong & ~either).sum())
            obj_px += int(either.sum())
            for t in cut:
                n = int((wrong & ((owner == t) | (truth == t))).sum())
                bad_px[cut[t]] += n
                bad[cut[t]] += n > 0.05 * ((truth == t).sum() + 1)
        print(f"order, {kind}: {scenes} random scenes of {len(set(names))} shapes, {cycles} cycles\n"
              f"  blocks: {block_bad} of {block_px} pixels wrong; pixels with objects: {obj_px}\n"
              f"  cards clear of every block: {bad[0]} of {count[0]} visibly wrong ({bad_px[0]} pixels)\n"
              f"  cards that cut into a block: {bad[1]} of {count[1]} visibly wrong ({bad_px[1]} pixels)")


# ── Pictures ─────────────────────────────────────────────────────────────────

def tile(name):
    return np.asarray(Image.open(os.path.join(TERRAIN, name)).convert("RGB")).astype(float)


def checker():
    img = np.full((32, 32, 3), 200.0)
    img[::8] = img[:, ::8] = 120
    img[:16, :16] *= (1, .8, .8)
    img[16:, 16:] *= (.8, .85, 1)
    return img


def smoothstep(a, b, x):
    t = min(1, max(0, (x - a) / (b - a)))
    return t * t * (3 - 2 * t)


def light(view, f):
    """DESIGN 5.1: a cube's walls and any other face go through one rule."""
    travel = np.array([-0.87, -0.5]) if view.kind == "top" else np.array([-0.95, 0.3])
    qx, qy = view.turn(f.n[0] + view.camera[0], f.n[1] + view.camera[1])
    flat = math.hypot(qx, qy)
    steep = 1.0 if flat > 0.75 else 0.5 if flat > 0.3 else 0.0
    vis = 1 - steep * smoothstep(-0.9, 1.0, float(np.dot(travel, (qx, qy)) / flat)) if steep else 1
    return 0.45 + 0.6 * vis


def form_shade(view, f):
    """DESIGN 5.2: fixed light over the viewer's left shoulder, so colours show the shape."""
    qx, qy = view.turn(f.n[0] + view.camera[0], f.n[1] + view.camera[1])
    return 0.42 + 0.62 * max(0.0, float(np.dot((qx, qy, f.n[2]), (-0.42, 0.30, 0.857))))


def textured_quad(img, pts, uv, tex, shade):
    uv = np.array(uv)
    for ys, xs, w in raster(pts, img.shape[:2]):
        inv = w / np.array([[q[2]] for q in pts])  # clip w: perspective-correct
        at = (uv.T @ inv) / inv.sum(axis=0)
        tx = np.clip((at * len(tex)).astype(int), 0, len(tex) - 1)
        img[ys, xs] = np.minimum(255, tex[tx[1], tx[0]] * shade)


def draw(view, blocks, tiles, ground=None):
    """A block is (cell, shape) with tiles, or (cell, shape, color) in one solid colour."""
    img = np.zeros((view.size[1], view.size[0], 3)) + (0x68, 0x6d, 0x99)
    quad = lambda *args: textured_quad(img, *args)
    for cell in ground or ():
        p = [(cell[0] + a, cell[1] + b, 0) for a, b in SQUARE]
        quad([view.project(q) for q in p], SQUARE, tiles["ground"], 1.0)
    for cell, shape, *color in sorted(blocks, key=lambda b: item_key(view, *b[:2])):
        for f, pts in visible_faces(view, shape, cell):
            if color:
                solid = color[0] if len(color[0]) == 3 else None
                if solid is None:  # (tile name,): that tile, and nothing where there is no slot
                    if f.side:
                        quad(pts, f.uv, tiles[color[0][0]], light(view, f))
                    continue
                if len(color) > 1 and f.side:
                    quad(pts, f.uv, tiles[color[1]], light(view, f))
                    continue
                quad(pts, f.uv, np.full((32, 32, 3), solid, float), form_shade(view, f))
                continue
            quad(pts, f.uv, tiles["top" if f.side == "top" else "side"], light(view, f))
    return Image.fromarray(img.astype(np.uint8))


def render(out):
    os.makedirs(out, exist_ok=True)
    art = {"side": tile("tile-wall_face_color.png"), "top": tile("tile-wall_top_color.png"),
           "ground": tile("tile-grass_color.png")}
    test = {"side": checker(), "top": checker(), "ground": tile("tile-dirt_color.png")}
    blocks = [((i % 6 * 2, i // 6 * 2, 0), s) for i, s in enumerate(SHAPES.values())]
    ground = [(x, y) for y in range(-1, 8) for x in range(-1, 12)]
    views = {"isometric": View("isometric", (900, 560), 48, (5.5, 3.5)),
             "top": View("top", (900, 560), 64, (5.5, 3.2)),
             "3d": View("top", (900, 560), 58, (5.5, 3.2), 0.35)}
    for name, view in views.items():
        draw(view, blocks, test, ground).save(os.path.join(out, f"catalogue_{name}.png"))
    S, T = SHAPES, turned
    scene = [((x, 0, z), S["cube"]) for x in range(1, 7) for z in range(2)]
    scene += [((0, 0, z), T(S["quarter"], 1)) for z in range(2)] + [((7, 0, z), S["rounded"]) for z in range(2)]
    scene += [((x, 0, 2), S["wedge"]) for x in range(1, 7)]
    scene += [((x, 2, z), S["column"]) for x in (1, 3, 5) for z in range(2)] + [((x, 2, 2), S["cone"]) for x in (1, 3, 5)]
    scene += [((7, 2, 0), S["cube"]), ((7, 3, 0), S["wedge"]), ((6, 2, 0), T(S["stairs"], 1))]
    scene += [((0, 4, 0), S["slab"]), ((1, 4, 0), S["slab"]), ((1, 4, 0.5), S["dome"]), ((3, 4, 0), T(S["barrel"], 1)),
              ((3, 5, 0), T(S["barrel"], 1)), ((5, 4, 0), S["cylinder"]), ((5, 4, 1), S["pyramid"])]
    ground = [(x, y) for y in range(-1, 7) for x in range(-1, 9)]
    for name, view in {"isometric": View("isometric", (900, 600), 60, (3.8, 2.2)),
                       "top": View("top", (900, 600), 72, (4, 2)),
                       "3d": View("top", (900, 600), 66, (4, 2), 0.35)}.items():
        draw(view, scene, art, ground).save(os.path.join(out, f"scene_{name}.png"))
    # The same shapes in Blocks mode: solid colours, no tiles and no lights.
    grass, stone, wood, red, water = (126, 178, 92), (178, 178, 186), (196, 146, 88), (206, 92, 74), (88, 156, 206)
    island = [((x, y, 0), S["cube"], grass) for x in range(1, 8) for y in range(1, 7) if (x, y) not in
              ((1, 1), (7, 1), (1, 6), (7, 6))]
    island += [((1, 1, 0), T(S["quarter"], 2), grass), ((7, 1, 0), T(S["quarter"], 3), grass),
               ((1, 6, 0), T(S["quarter"], 1), grass), ((7, 6, 0), S["quarter"], grass)]
    island += [((x, y, 1), S["cube"], stone) for x in (2, 3, 4) for y in (2, 3)]
    island += [((x, 2, 2), T(S["wedge"], 2), red) for x in (2, 3, 4)] + [((x, 3, 2), S["wedge"], red) for x in (2, 3, 4)]
    island += [((5, 3, 1), T(S["stairs"], 3), wood), ((6, 5, 1), S["cylinder"], stone), ((6, 5, 2), S["cone"], red)]
    island += [((x, 5, z), S["column"], stone) for x in (2, 4) for z in (1, )] + \
              [((x, 5, 2), S["slab"], wood) for x in (2, 3, 4)]
    island += [((6, 2, 1), S["pole"], wood), ((6, 2, 2), S["dome"], grass), ((1, 4, 1), S["pyramid"], stone),
               ((7, 4, 1), T(S["barrel"], 1), wood)]
    sea = [((x, y, -0.5), S["slab"], water) for x in range(0, 9) for y in range(0, 8)]
    for name, view in {"isometric": View("isometric", (900, 620), 62, (4.6, 3.4)),
                       "3d": View("top", (900, 620), 74, (4.5, 3), 0.35)}.items():
        draw(view, sea + island, art).save(os.path.join(out, f"colors_{name}.png"))
    # Thin walls: as painted today (no color), with a color, and blocked out in colors.
    def room(x0, *look):
        out = []
        for x in range(3):
            for y in range(3):
                sides = [s for s, on in (("west", x == 0), ("north", y == 0), ("east", x == 2), ("south", y == 2 and x != 1))
                         if on]
                out += [((x0 + x, y, 0), panel, *look) for panel in thin_wall(sides)]
        return out

    view = View("isometric", (1200, 560), 62, (5.5, 1.6))
    walls = room(0, ("side",)) + room(4, stone, "side") + room(8, red)
    ground = [(x, y) for y in range(-1, 5) for x in range(-1, 12)]
    draw(view, walls, art, ground).save(os.path.join(out, "thin_walls.png"))


# ── Reference tiles (DESIGN 7.1) ─────────────────────────────────────────────

HUES = {"top": (240, 205, 90), "south": (236, 138, 92), "east": (104, 168, 226), "north": (178, 140, 220),
        "west": (120, 192, 124)}
LINE = (214, 20, 90)
GUIDES = ["thin_wall"] + list(SHAPES) + list(FLAT)


def guide_faces(name):
    if name == "thin_wall":
        return [f for panel in thin_wall(SIDES) for f in panel.faces()]
    if name == "card":  # it shows whichever side faces the viewer
        return [Face(side, _MIDDLE.p, _MIDDLE.uv) for side in SIDES]
    return {**SHAPES, **FLAT}[name].faces()


def tile_use(name, size):
    """Per slot the shape shows: how many places each pixel of its tile lands on."""
    used = {}
    for f in guide_faces(name):
        if not f.side:
            continue
        count = used.setdefault(f.side, np.zeros((size, size), int))
        mask = np.zeros((size, size), bool)
        for ys, xs, _ in raster([(u * size, v * size, 1) for u, v in f.uv], mask.shape):
            mask[ys, xs] = True
        count += mask
    return used


def font(size):
    return ImageFont.load_default(size=size)


def guide_edges(name, side, size):
    """Where to draw: the outline of every flat surface, as the tile of `side` sees it.
    Quads of one surface have no line between them."""
    surface = np.zeros((size, size), int)
    ids = {}
    for f in guide_faces(name):
        if f.side == side:
            plane = tuple(np.round((*f.n, np.dot(f.n, f.p[0])), 4) + 0.0)
            tag = ids.setdefault(plane, len(ids) + 1)
            for ys, xs, _ in raster([(u * size, v * size, 1) for u, v in f.uv], surface.shape):
                surface[ys, xs] = tag
    width = max(1, size // 128)
    padded = np.pad(surface, width)
    at = lambda dy, dx: padded[width + dy:width + dy + size, width + dx:width + dx + size]
    outside = [at(dy, dx) == 0 for dy, dx in ((-width, 0), (width, 0), (0, -width), (0, width))]
    between = [(at(dy, dx) != surface) & (at(dy, dx) > 0) for dy, dx in ((width, 0), (0, width))]
    return (surface > 0) & np.any(outside + between, axis=0)


def guide_tile(name, side, size):
    """The reference tile: the edges of the shape's faces and nothing else."""
    px = np.zeros((size, size, 4), np.uint8)
    px[guide_edges(name, side, size)] = (*LINE, 255)
    return Image.fromarray(px, "RGBA")


def tinted(name, side, size):
    """The same edges over a tint for the side: for the sheet and the pictures only."""
    px = np.full((size, size, 3), HUES[side], np.uint8)
    px[guide_edges(name, side, size)] = LINE
    return px.astype(float)


def worn(name, view, tiles, back=False):
    """The shape wearing its reference tiles, seen from the south-east or the north-west."""
    panels = thin_wall(SIDES) if name == "thin_wall" else [{**SHAPES, **FLAT}[name]]
    img = np.full((view.size[1], view.size[0], 3), 250.0)
    if name == "card":  # it turns to the viewer, who is south-east in Isometric
        back = False
        if view.kind == "isometric":
            c = math.sqrt(.5)
            face = lambda p: (.5 + (p[0] - .5) * c, .5 - (p[0] - .5) * c) + tuple(p[2:])
            panels = [Shape([[Face(f.side, [face(q) for q in f.p], f.uv) for f in s.faces()]],
                            [face(q) for q in s.foot], s.height) for s in panels]
    if back:  # walk around it: the geometry turns, the paint goes along
        flip = lambda p: (1 - p[0], 1 - p[1]) + tuple(p[2:])
        panels = [Shape([[Face(f.side, [flip(q) for q in f.p], f.uv) for f in part] for part in s.parts],
                        [flip(q) for q in s.foot], s.height) for s in panels]
    blank = np.full((2, 2, 3), 190.0)
    for s in sorted(panels, key=lambda s: item_key(view, (0, 0, 0), s)):
        for f, pts in visible_faces(view, s, (0, 0, 0)):
            textured_quad(img, pts, f.uv, tiles[f.side] if f.side else blank, 0.35 + 0.65 * form_shade(view, f))
    return Image.fromarray(img.astype(np.uint8)).resize((view.size[0] // 2, view.size[1] // 2), Image.LANCZOS)


def overview(path):
    """Every reference tile on one page."""
    cell, gap, label, rows = 88, 14, 120, (len(GUIDES) + 1) // 2
    width = label + 5 * (cell + gap) + 30
    page = Image.new("RGB", (2 * width, 50 + rows * (cell + gap)), (250, 250, 250))
    d = ImageDraw.Draw(page)
    for i, name in enumerate(GUIDES):
        x0, y = i // rows * width + 16, 40 + i % rows * (cell + gap)
        d.text((x0, y + cell / 2), name.replace("_", " "), fill=(30, 30, 40), font=font(15), anchor="lm")
        used = tile_use(name, cell)
        for k, side in enumerate(("top", "south", "east", "north", "west")):
            x = x0 + label + k * (cell + gap)
            if i % rows == 0:
                d.text((x + cell / 2, 22), side, fill=(30, 30, 40), font=font(15), anchor="mm")
            d.rectangle((x - 1, y - 1, x + cell, y + cell), outline=(214, 214, 220))
            if side in used:
                img = guide_tile(name, side, cell)
                page.paste(img, (x, y), img)
    page.save(path, optimize=True)


def guides(out, size=256):
    os.makedirs(out, exist_ok=True)
    overview(os.path.join(out, "overview.png"))
    for name in GUIDES:
        os.makedirs(os.path.join(out, name), exist_ok=True)
        used = tile_use(name, size)
        for side in used:
            guide_tile(name, side, size).quantize(8).save(os.path.join(out, name, side + ".png"), optimize=True)
        cell, gap, head = 160, 40, 70
        sheet = Image.new("RGB", (gap + 5 * (cell + gap), head + cell + 350), (250, 250, 250))
        d = ImageDraw.Draw(sheet)
        ink, soft = (30, 30, 40), (120, 120, 130)
        d.text((gap, 12), name.replace("_", " "), fill=ink, font=font(24))
        for i, side in enumerate(("top", "south", "east", "north", "west")):
            x, y = gap + i * (cell + gap), head
            d.text((x + cell / 2, y - 12), side if side in used else side + ": not shown", fill=ink if side in used else soft,
                   font=font(15), anchor="mm")
            d.rectangle((x - 1, y - 1, x + cell, y + cell), outline=(200, 200, 206))
            if side in used:
                px = np.full((cell, cell, 3), 250.0)
                shown = tile_use(name, cell)[side] > 0
                px[shown] = tinted(name, side, cell)[shown]
                sheet.paste(Image.fromarray(px.astype(np.uint8)), (x, y))
        big = {side: tinted(name, side, 512) for side in used}
        for i, (label, kind, zoom, back) in enumerate((("isometric, from the south-east", "isometric", 260, False),
                                                       ("isometric, from the north-west", "isometric", 260, True),
                                                       ("top view", "top", 230, False))):
            pic = worn(name, View(kind, (600, 560), zoom, (-.207, -.207) if kind == "isometric" else (.5, 0)), big, back)
            x, y = gap + i * 330, head + cell + 30
            sheet.paste(pic, (x, y + 34))
            d.text((x + 150, y + 12), label, fill=ink, font=font(14), anchor="mm")
        sheet.quantize(256, dither=0).save(os.path.join(out, name + ".png"), optimize=True)


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "render":
        render(sys.argv[2])
    elif len(sys.argv) in (3, 4) and sys.argv[1] == "guides":
        guides(sys.argv[2], *map(int, sys.argv[3:]))
    elif len(sys.argv) == 2 and sys.argv[1] == "check":
        failed = check_uv()
        check_quads()
        check_order()
        sys.exit(1 if failed else 0)
    else:
        sys.exit(__doc__)
