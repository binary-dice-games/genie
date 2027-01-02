"""Town atlas: the buildings and the diamond ground of the isometric town demo
(spec/75_buildings), and its tileset.

Each building is a small model of convex solids in cells (x to the east, y to
the south, z up; its front faces south). Every pixel of every picture looks up
what the view sees there, without smoothing, so all sides agree. The isometric
pictures have cells of 64x32 pixels, the top ones of 48x48.
"""

import math
import os

import numpy as np

import pixelkit
from pixelkit import PALETTE, RAMP_SIZE, atlas_dir, clear_dir, rng, value_noise, write_meta, write_png

ATLAS = "town"
ISOMETRIC_WIDTH = 64
TILE_SIZE = 48
ROOT_HALF = math.sqrt(0.5)

# ── Solids ───────────────────────────────────────────────────────────────────


class Solid:
    """The points where ``n . p <= c`` for every plane, painted by
    ``paint(normal, x, y, z) -> (ramp name, shade)`` arrays."""

    def __init__(self, planes, paint):
        self.planes = [(np.array(n, float) / np.linalg.norm(n), c / np.linalg.norm(n)) for n, c in planes]
        self.paint = paint


def box(x0, y0, z0, x1, y1, z1, paint):
    return Solid([((1, 0, 0), x1), ((-1, 0, 0), -x0), ((0, 1, 0), y1), ((0, -1, 0), -y0), ((0, 0, 1), z1),
                  ((0, 0, -1), -z0)], paint)


def gable(x0, y0, x1, y1, z0, z1, paint):
    """A roof whose ridge runs along x."""
    slope = (z1 - z0) / ((y1 - y0) / 2)
    return Solid([((1, 0, 0), x1), ((-1, 0, 0), -x0), ((0, 0, -1), -z0), ((0, slope, 1), z0 + slope * y1),
                  ((0, -slope, 1), z0 - slope * y0)], paint)


def pyramid(x0, y0, x1, y1, z0, z1, paint):
    sx, sy = (z1 - z0) / ((x1 - x0) / 2), (z1 - z0) / ((y1 - y0) / 2)
    return Solid([((0, 0, -1), -z0), ((sx, 0, 1), z0 + sx * x1), ((-sx, 0, 1), z0 - sx * x0),
                  ((0, sy, 1), z0 + sy * y1), ((0, -sy, 1), z0 - sy * y0)], paint)


# ── Materials ────────────────────────────────────────────────────────────────


def along(normal, x, y):
    """The coordinate that runs along a wall."""
    return x if abs(normal[1]) > abs(normal[0]) else y


def fill(shape, ramp, shade):
    return np.full(shape, list(PALETTE).index(ramp)), np.full(shape, float(shade))


def plain(ramp, shade):
    return lambda n, x, y, z: fill(x.shape, ramp, shade)


def bricks(ramp, shade=0.55, rows=8):
    def paint(n, x, y, z):
        r, s = fill(x.shape, ramp, shade)
        if n[2] > 0.5:
            return r, s + 0.12
        row = np.floor(z * rows)
        u = along(n, x, y) * rows / 2 + 0.5 * (row % 2)
        s -= 0.2 * ((z * rows) % 1 < 0.22)
        s -= 0.2 * (u % 1 < 0.12)
        s += 0.05 * ((np.floor(u) * 7 + row * 3) % 5 == 0)
        return r, s
    return paint


def timber(height, ramp="bone"):
    """Plaster between beams, on a stone foot."""
    def paint(n, x, y, z):
        r, s = fill(x.shape, ramp, 0.72)
        u = along(n, x, y)
        beam = (np.abs((u + 0.5) % 1 - 0.5) < 0.055) | (z > height - 0.1) | (np.abs(z - height * 0.55) < 0.035)
        r[beam], s[beam] = list(PALETTE).index("wood"), 0.35
        foot = z < 0.14
        r[foot], s[foot] = list(PALETTE).index("stone"), 0.45
        return r, s
    return paint


def tiles(ramp, z0, rows=7, gable_end=None):
    """Roof tiles in rows that overlap downward; ``gable_end`` paints the upright
    sides."""
    def paint(n, x, y, z):
        if gable_end and abs(n[2]) < 0.01:
            return gable_end(n, x, y, z)
        r, s = fill(x.shape, ramp, 0.55)
        v = (z - z0) * rows
        row = np.floor(v)
        u = (x if abs(n[1]) >= abs(n[0]) else y) * 5 + 0.5 * (row % 2)
        s += 0.16 * (v % 1) - 0.14 * (v % 1 < 0.25) - 0.08 * (u % 1 < 0.15)
        return r, s
    return paint


def gable_wall(trim, half, height, z0):
    """The triangle under a roof: planks with a trim in the roof's color."""
    def paint(n, x, y, z):
        r, s = fill(x.shape, "wood", 0.55)
        s -= 0.14 * ((y * 7) % 1 < 0.16)
        rim = (height - (z - z0)) * half / height - np.abs(y - 1) < 0.12
        r[rim], s[rim] = list(PALETTE).index(trim), 0.5
        return r, s
    return paint


def striped(a, b, width=0.25):
    def paint(n, x, y, z):
        r, s = fill(x.shape, a, 0.62)
        odd = np.floor(x / width) % 2 == 1
        r[odd], s[odd] = list(PALETTE).index(b), 0.85
        return r, s
    return paint


def window(ramp="crystal"):
    """Glass with a cross bar, in a frame as large as its solid."""
    def paint(n, x, y, z):
        r, s = fill(x.shape, ramp, 0.42)
        u = along(n, x, y)
        mid_u, mid_z = (u.min() + u.max()) / 2, (z.min() + z.max()) / 2
        s += 0.3 * ((u - u.min()) + (z.max() - z) < 0.16)
        bar = (np.abs(u - mid_u) < 0.02) | (np.abs(z - mid_z) < 0.02) | (u < u.min() + 0.035) | \
            (u > u.max() - 0.035) | (z < z.min() + 0.035) | (z > z.max() - 0.035)
        r[bar], s[bar] = list(PALETTE).index("wood"), 0.6
        return r, s
    return paint


def door(ramp="wood"):
    def paint(n, x, y, z):
        r, s = fill(x.shape, ramp, 0.42)
        u = along(n, x, y)
        s -= 0.14 * (((u - u.min()) * 12) % 1 < 0.2)
        edge = (u < u.min() + 0.04) | (u > u.max() - 0.04) | (z > z.max() - 0.04)
        s[edge] = 0.2
        return r, s
    return paint


def on_wall(side, size, u0, z0, u1, z1, paint, thick=0.02):
    """A thin slab on a wall of a ``size = (x0, y0, x1, y1)`` house."""
    x0, y0, x1, y1 = size
    if side == "south":
        return box(u0, y1, z0, u1, y1 + thick, z1, paint)
    if side == "north":
        return box(u0, y0 - thick, z0, u1, y0, z1, paint)
    if side == "east":
        return box(x1, u0, z0, x1 + thick, u1, z1, paint)
    return box(x0 - thick, u0, z0, x0, u1, z1, paint)


# ── Buildings ────────────────────────────────────────────────────────────────


def cottage(roof):
    wall = (0.12, 0.2, 1.88, 1.8)
    parts = [box(wall[0], wall[1], 0, wall[2], wall[3], 0.95, timber(0.95)),
             gable(0.04, 0.06, 1.96, 1.94, 0.92, 1.75, tiles(roof, 0.92, gable_end=gable_wall(roof, 0.94, 0.83, 0.92))),
             box(1.35, 0.55, 1.1, 1.6, 0.8, 2.05, bricks("brick")),
             on_wall("south", wall, 0.8, 0, 1.15, 0.66, door()),
             on_wall("south", wall, 0.28, 0.34, 0.62, 0.68, window()),
             on_wall("south", wall, 1.38, 0.34, 1.72, 0.68, window()),
             on_wall("north", wall, 0.55, 0.34, 0.89, 0.68, window())]
    for side in ("east", "west"):
        parts.append(on_wall(side, wall, 0.83, 0.34, 1.17, 0.68, window()))
    return parts


def shop():
    wall = (0.08, 0.15, 2.92, 1.75)
    parts = [box(0.08, 0.15, 0, 2.92, 1.75, 1.72, bricks("brick", 0.6)),
             box(0.02, 0.09, 1.72, 2.98, 1.81, 1.86, plain("stone", 0.6)),
             box(0.14, 0.21, 1.86, 2.86, 1.69, 1.87, plain("stone", 0.38)),
             box(2.2, 0.4, 1.86, 2.55, 0.75, 2.3, bricks("stone")),
             box(0.5, 0.5, 1.86, 1.2, 1.1, 2.05, plain("steel", 0.6)),
             on_wall("south", wall, 0.2, 0.16, 1.15, 0.72, window("gold")),
             on_wall("south", wall, 1.85, 0.16, 2.8, 0.72, window("gold")),
             on_wall("south", wall, 1.32, 0, 1.68, 0.72, door("foliage")),
             # The awning, over the pavement.
             Solid([((1, 0, 0), 2.9), ((-1, 0, 0), -0.1), ((0, 1, 0), 2.02), ((0, -1, 0), -1.75),
                    ((0, 0.9, 1), 0.98 + 0.9 * 1.75), ((0, -0.9, -1), -(0.9 + 0.9 * 1.75))], striped("red", "bone"))]
    for side, width in (("south", 2.92), ("north", 2.92), ("east", 1.7), ("west", 1.7)):
        step = 0.68 if width > 2 else 0.62
        u = 0.3
        while u + 0.36 < width:
            parts.append(on_wall(side, wall, u, 1.16, u + 0.36, 1.54, window()))
            u += step
    return parts


def tower():
    wall = (0.12, 0.12, 0.88, 0.88)
    parts = [box(0.12, 0.12, 0, 0.88, 0.88, 2.3, bricks("stone", 0.55, 7)),
             box(0.04, 0.04, 0, 0.96, 0.96, 0.18, bricks("stone", 0.45)),
             box(0.04, 0.04, 2.3, 0.96, 0.96, 2.42, plain("wood", 0.45)),
             pyramid(0.0, 0.0, 1.0, 1.0, 2.42, 3.25, tiles("blue", 2.42, 8)),
             on_wall("south", wall, 0.35, 0.18, 0.65, 0.72, door())]
    for side in ("south", "north", "east", "west"):
        parts.append(on_wall(side, wall, 0.38, 1.0, 0.62, 1.34, window()))
        parts.append(on_wall(side, wall, 0.3, 1.74, 0.7, 2.14, window("gold")))
    return parts


def well():
    water = plain("water", 0.5)
    parts = [box(0.2, 0.2, 0, 0.8, 0.8, 0.3, bricks("stone", 0.6)), box(0.3, 0.3, 0.3, 0.7, 0.7, 0.301, water),
             gable(0.12, 0.14, 0.88, 0.86, 0.85, 1.1, tiles("red", 0.85, 10))]
    for x in (0.2, 0.72):
        parts.append(box(x, 0.46, 0.3, x + 0.08, 0.54, 0.88, plain("wood", 0.45)))
    return parts


#: name -> (box, the model).
BUILDINGS = {
    "cottage-red": ((2, 2, 2), lambda: cottage("red")),
    "cottage-blue": ((2, 2, 2), lambda: cottage("blue")),
    "shop": ((3, 2, 2), shop),
    "tower": ((1, 1, 3), tower),
    "well": ((1, 1, 1), well),
}

#: View -> its picture names by quarter turns of the front: south, east, north, west.
SLOTS = {"isometric": ("down-left", "down-right", "up-right", "up-left"), "top": ("down", "right", "up", "left")}


# ── Drawing ──────────────────────────────────────────────────────────────────


def view_axes(view):
    """(right, up, back) unit vectors of the screen in the map's axes."""
    if view == "top":
        return np.array([1, 0, 0]), np.array([0, -ROOT_HALF, ROOT_HALF]), np.array([0, ROOT_HALF, ROOT_HALF])
    c = math.sqrt(3) / 2
    return (np.array([ROOT_HALF, -ROOT_HALF, 0]), np.array([-ROOT_HALF / 2, -ROOT_HALF / 2, c]),
            np.array([ROOT_HALF * c, ROOT_HALF * c, 0.5]))


def picture(size, parts, view, turns):
    """One side of a building: (RGBA colour, RGBA normals, pivot)."""
    w, d = (size[0], size[1]) if turns % 2 == 0 else (size[1], size[0])
    right, up, back = view_axes(view)
    pad = 16
    if view == "isometric":
        cell = ISOMETRIC_WIDTH * ROOT_HALF
        width, left = (w + d) * 32, d * 32  # of the far corner
        tall = math.ceil(size[2] * cell)
        origin = (left + pad, tall + pad)
        pivot = (origin[0] + (w - d) * 32, origin[1] + (w + d) * 16)
        ground = np.array([[1, -1], [0.5, 0.5]]) * ROOT_HALF * cell
    else:
        cell = TILE_SIZE
        width, tall = w * cell, size[2] * cell
        origin = (pad, tall + pad)
        pivot = (origin[0] + width / 2, origin[1] + d * cell)
        ground = np.array([[1, 0], [0, 1]]) * cell
    shape = (round(pivot[1]) + pad, width + 2 * pad)
    yy, xx = np.mgrid[0:shape[0], 0:shape[1]] + 0.5
    # The point of the plane z = 0 seen at each pixel, and the way to the eye.
    on_ground = np.einsum("ij,jyx->iyx", np.linalg.inv(ground), np.stack([xx - origin[0], yy - origin[1]]))
    point = np.concatenate([on_ground, np.zeros((1, *shape))])
    step = np.append(-np.linalg.inv(ground) @ np.array([0, -cell]), 1.0)  # one level up at the same pixel

    def to_model(v, moved):
        """Turned back to a front that faces south."""
        x, y = (v[0] - w / 2, v[1] - d / 2) if moved else (v[0], v[1])
        for _ in range(turns):
            x, y = -y, x
        return np.stack([x + size[0] / 2, y + size[1] / 2, v[2]]) if moved else np.stack([x, y, v[2]])

    p, s = to_model(point, True), to_model(step, False)
    best = np.full(shape, -np.inf)
    ramp, shade = np.full(shape, -1), np.zeros(shape)
    normals = np.zeros((*shape, 3))
    frame = [to_model(a, False) for a in (right, up, back)]
    for solid in parts:
        enter, leave = np.full(shape, np.inf), np.full(shape, -np.inf)  # heights along the ray
        face = np.zeros(shape, int)
        for i, (n, c) in enumerate(solid.planes):
            slope, rest = n @ s, c - np.einsum("i,iyx->yx", n, p)
            if abs(slope) < 1e-9:
                enter[rest < 0] = -np.inf
                continue
            t = rest / slope
            if slope > 0:
                face[t < enter] = i
                enter = np.minimum(enter, t)
            else:
                leave = np.maximum(leave, t)
        hit = (enter > leave) & (enter > best) & np.isfinite(enter)
        for i, (n, _) in enumerate(solid.planes):
            here = hit & (face == i)
            if not here.any():
                continue
            at = p[:, here] + s[:, None] * enter[here]
            ramp[here], shade[here] = solid.paint(n, *at)
            across, rise, toward = (n @ a for a in frame)
            normals[here] = (across, -rise, toward)
            shade[here] += 0.1 * rise - 0.14 * across  # a soft light from the upper left
        best[hit] = enter[hit]

    solid_px = ramp >= 0
    inside = np.pad(solid_px, 1)
    edge = solid_px & ~(inside[:-2, 1:-1] & inside[2:, 1:-1] & inside[1:-1, :-2] & inside[1:-1, 2:])
    shade[edge] -= 0.22
    levels = np.clip(np.round(shade * (RAMP_SIZE - 1)), 0, RAMP_SIZE - 1).astype(int)
    colors = np.array(list(PALETTE.values()))
    rgba = np.zeros((*shape, 4), np.uint8)
    rgba[solid_px] = np.concatenate([colors[ramp[solid_px], levels[solid_px]], np.full((solid_px.sum(), 1), 255)], 1)
    normal = encoded(normals, solid_px)
    rows, cols = np.nonzero(solid_px)
    top, first, last = rows.min(), cols.min(), cols.max() + 1
    bottom = rows.max() + 1
    crop = (slice(top, bottom), slice(first, last))
    return rgba[crop], normal[crop], [pivot[0] - int(first), pivot[1] - int(top)]


def encoded(normals, mask):
    out = np.zeros((*mask.shape, 4), np.uint8)
    out[...] = (128, 128, 255, 0)
    out[mask, :3] = np.round(normals[mask] * 127.5 + 127.5)
    out[mask, 3] = 255
    return out


# ── Ground ───────────────────────────────────────────────────────────────────


def ground(kind, bits=15, seed=0):
    """A 64x32 diamond of ``kind`` ("grass" or "road") or, with both, of the
    road at the corners in ``bits``."""
    h, w = ISOMETRIC_WIDTH // 2, ISOMETRIC_WIDTH
    yy, xx = np.mgrid[0:h, 0:w] + 0.5
    a, b = (xx - w / 2) / w, yy / h - 0.5
    u, v = b + a + 0.5, b - a + 0.5  # across the cell, to the east and to the south
    inside = (u >= 0) & (v >= 0) & (u < 1) & (v < 1)
    names = list(PALETTE)
    noise = value_noise(w, h, 9, f"town-{kind}-{seed}", 2)
    fleck = rng("town-fleck", kind, seed).random((h, w))
    grass = 0.52 + 0.14 * np.round(noise * 2 - 1, 1) + 0.16 * (fleck > 0.965) - 0.12 * (fleck < 0.03)
    row = np.floor(v * 4)
    stone = u * 4 + 0.5 * (row % 2)
    joint = (stone % 1 < 0.13) | ((v * 4) % 1 < 0.13)
    road = 0.56 + 0.05 * ((np.floor(stone) * 5 + row * 3 + seed) % 4 - 1.5) - 0.2 * joint + 0.06 * (fleck > 0.93)
    corner = [float(bits >> i & 1) for i in range(4)]  # north-west, north-east, south-east, south-west
    weight = (corner[0] * (1 - u) + corner[1] * u) * (1 - v) + (corner[3] * (1 - u) + corner[2] * u) * v
    rough = 12 * np.clip(u * (1 - u) * v * (1 - v), 0, None) * (noise - 0.5)
    on_road = np.full((h, w), kind == "road") if kind != "edge" else weight + rough > 0.5
    ramp = np.where(on_road, names.index("stone"), names.index("grass"))
    shade = np.where(on_road, road, grass)
    if kind == "edge":  # the kerb
        kerb = on_road & (weight + rough < 0.62)
        shade = np.where(kerb, 0.34, shade)
    levels = np.clip(np.round(shade * (RAMP_SIZE - 1)), 0, RAMP_SIZE - 1).astype(int)
    rgba = np.zeros((h, w, 4), np.uint8)
    rgba[..., :3] = np.array(list(PALETTE.values()))[ramp, levels]
    rgba[..., 3] = inside * 255
    rgba[~inside] = 0
    return rgba


# ── Output ───────────────────────────────────────────────────────────────────


def build():
    folder = atlas_dir(ATLAS)
    clear_dir(folder)
    os.makedirs(folder, exist_ok=True)
    pivots, directions, buildings = [], [], []
    for name, (size, model) in BUILDINGS.items():
        parts = model()
        for view, slots in SLOTS.items():
            image = name if view == "isometric" else f"{name}-top"
            directions.append({"image": image})
            for turns, slot in enumerate(slots):
                color, normal, pivot = picture(size, parts, view, turns)
                write_png(os.path.join(folder, f"{image}-{slot}_color.png"), color)
                write_png(os.path.join(folder, f"{image}-{slot}_normal.png"), normal)
                pivots.append({"image": f"{image}-{slot}", "pivot_px": pivot})
    tiles = {f"tile-{kind}{f'-{i}' if i else ''}": ground(kind, 15, i)
             for kind, count in (("grass", 3), ("road", 2)) for i in range(count)}
    tiles |= {f"edge-grass-road-{bits:02}": ground("edge", bits) for bits in range(1, 15)}
    for name, color in tiles.items():
        flat = np.broadcast_to([0.0, 0.0, 1.0], (*color.shape[:2], 3))
        write_png(os.path.join(folder, f"{name}_color.png"), color)
        write_png(os.path.join(folder, f"{name}_normal.png"), encoded(flat, color[..., 3] > 0))

    textures = os.path.join(pixelkit.ASSETS, "textures")
    write_meta(os.path.join(textures, ATLAS + ".meta"), {
        "toolchain": "texture_atlas", "sources": [{"role": "images", "path": ATLAS}], "output_name": ATLAS,
        "page_size": 4096, "filter": "nearest", "padding": 2, "diamonds": ["tile-*", "edge-*"],
        "directions": directions, "pivots": pivots}, edited=True)
    for name, images in (("cottage", ["cottage-red", "cottage-blue"]), ("shop", ["shop"]), ("tower", ["tower"]),
                         ("well", ["well"])):
        buildings.append({"name": name, "box": list(BUILDINGS[images[0]][0]),
                          "images": [{"isometric": i, "top": f"{i}-top"} for i in images]})
    # Not drawn yet, on purpose: it shows as blocks.
    buildings.append({"name": "hall", "box": [3, 3, 2], "color": [0.85, 0.62, 0.35, 1]})
    write_meta(os.path.join(pixelkit.ASSETS, "tilesets", ATLAS + ".meta"), {
        "toolchain": "tileset",
        "sources": [{"role": "images", "path": f"../textures/{ATLAS}"},
                    {"role": "atlas", "path": f"../textures/{ATLAS}.meta"}],
        "atlas": f"textures/{ATLAS}.atlas",
        "grid": {"tile_size": [TILE_SIZE, TILE_SIZE], "isometric_width": ISOMETRIC_WIDTH},
        "terrains": [{"name": "grass", "color": [0.35, 0.7, 0.3, 1]}, {"name": "road", "color": [0.6, 0.6, 0.65, 1]}],
        "transitions": ["edge-{a}-{b}-{bits:02}"],
        "buildings": buildings}, edited=True)


if __name__ == "__main__":
    build()
