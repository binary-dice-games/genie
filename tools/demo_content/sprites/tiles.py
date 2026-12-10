"""Tiles atlas for the tilemap demos (spec/30_tilemaps): a 128x128 house the
atlas toolchain slices into a 4x4 stamp, small village props, a stone wall
tile that casts shadows (spec/33_2d_shadows), side-view
ramps, and isometric (64x32 diamond) and hexagonal (32x28 pointy-top)
terrain sets with every corner transition.

Corner bits follow the tileset convention: bit i marks vertex i as the
second terrain (square/diamond: TL=1, TR=2, BR=4, BL=8; hexagon: clockwise
from the top vertex).
"""

import json
import os

import numpy as np

import pixelkit
from pixelkit import Canvas, atlas_dir, clear_dir, frame_name
from terrain import paint_material

ATLAS = "tiles"
T = 32
ISO_W, ISO_H = 64, 32
HEX_W, HEX_H, HEX_SIDE = 32, 28, 14


# ── Village props ────────────────────────────────────────────────────────────


def house() -> Canvas:
    """A 128x128 cottage, drawn whole and sliced into 32x32 stamp pieces."""
    c = Canvas(128, 128)
    # Walls: a plastered front with timber framing.
    c.box(12, 52, 116, 124, "sand", shade=0.72, bevel=2, height=6, front=60, front_shade=0.62)
    for x in (12, 44, 82, 114):
        c.rect(x, 64, x + 3, 124, "wood", shade=0.32, height=7)
    c.rect(12, 92, 116, 95, "wood", shade=0.32, height=7)
    # Door and windows.
    c.box(54, 92, 74, 124, "wood", shade=0.38, bevel=1, height=4)
    c.pixel(70, 110, "gold", 0.9)
    for x in (22, 90):
        c.box(x, 70, x + 16, 86, "water", shade=0.55, bevel=1, height=2)
        c.rect(x + 7, 70, x + 9, 86, "wood", shade=0.3, height=5)
    # Roof: a gable of red tiles over the walls.
    c.polygon([(4, 60), (64, 6), (124, 60)], "red", shade=0.5, height=14, z=8)
    for y in range(16, 60, 6):
        half = (y - 6) * 60 / 54
        c.line(64 - half, y, 64 + half, y, "red", shade=0.35, z=8, height=12)
    c.box(84, 14, 96, 38, "brick", shade=0.4, bevel=1, height=18)  # chimney
    return c


def rock() -> Canvas:
    c = Canvas(T, T)
    c.dome(16, 20, 12, 9, "stone", shade=0.5, height=8)
    c.dome(11, 18, 5, 4, "stone", shade=0.62, height=9)
    return c


def bush() -> Canvas:
    c = Canvas(T, T)
    for cx, cy, r in ((11, 18, 8), (21, 17, 8), (16, 12, 8)):
        c.dome(cx, cy, r, r * 0.85, "foliage", shade=0.5, height=7)
    return c


def tall_pine() -> Canvas:
    """A 32x64 tree: one oversized tile reaching a cell above its own."""
    c = Canvas(T, 2 * T)
    c.box(13, 48, 19, 63, "wood", shade=0.35, bevel=1, height=3)
    for i, (y, r) in enumerate(((44, 14), (32, 12), (20, 9), (10, 6))):
        c.polygon([(16 - r, y + 6), (16, y - 10), (16 + r, y + 6)], "foliage", shade=0.45 + 0.05 * i, height=6)
    return c


def stone_wall() -> Canvas:
    """A 32x48 wall tile for the wall-shadows demo (spec/33_2d_shadows 5.3):
    a 12 px capstone (the top face) over a 36 px brick front that stands on
    the cell's bottom edge, so the image reaches 16 px into the cell above.
    Bricks are offset per row and cut at the tile edges so a row of tiles
    reads as one wall."""
    c = Canvas(T, 48)
    c.rect(0, 12, T, 48, "stone", shade=0.22, height=1)  # mortar
    for row, y in enumerate(range(13, 48, 7)):
        # Bricks 15 px wide on a 16 px pitch, odd rows half a brick over;
        # flat rects, so a brick cut by the tile edge joins its neighbour.
        for x in range(-8 if row % 2 else 0, T, 16):
            x0, x1 = max(x, 0), min(x + 15, T)
            shade = 0.42 + 0.04 * ((x + 8 * row) // 16 % 3)
            c.rect(x0, y, x1, min(y + 6, 48), "stone", shade=shade, height=2)
            c.rect(x0, y, x1, y + 1, "stone", shade=shade + 0.12, height=2)  # lit top edge
    c.rect(0, 0, T, 11, "stone", shade=0.72, height=4)  # capstone
    c.rect(0, 0, T, 1, "stone", shade=0.82, height=4)
    c.rect(0, 11, T, 12, "stone", shade=0.3, height=2)  # cap shadow line
    return c


# ── Side-view ramps ──────────────────────────────────────────────────────────


def ground_block(top_grass: bool = True) -> Canvas:
    c = Canvas(T, T)
    paint_material(c, np.ones((T, T), bool), "dirt")
    if top_grass:
        yy, _ = np.mgrid[0:T, 0:T]
        paint_material(c, yy < 6, "grass")
    return c


def ramp(rising_right: bool, h0: float, h1: float) -> Canvas:
    """A dirt slope under the line from height ``h0`` at the low end to
    ``h1`` (fractions of the tile), grass on its surface."""
    c = Canvas(T, T)
    yy, xx = np.mgrid[0:T, 0:T]
    t = (xx + 0.5) / T
    if not rising_right:
        t = 1.0 - t
    surface = T - (h0 + (h1 - h0) * t) * T
    solid = yy + 0.5 >= surface
    paint_material(c, solid, "dirt")
    paint_material(c, solid & (yy + 0.5 < surface + 5), "grass")
    return c


# ── Isometric diamonds ───────────────────────────────────────────────────────


def _iso_uv():
    yy, xx = np.mgrid[0:ISO_H, 0:ISO_W]
    a = (xx + 0.5 - ISO_W / 2) / (ISO_W / 2)
    b = (yy + 0.5) / (ISO_H / 2)
    u, v = (a + b) / 2, (b - a) / 2
    inside = (u >= 0) & (u < 1) & (v >= 0) & (v < 1)
    return u, v, inside


def iso_tile(base: str, overlay: str, bits: int) -> Canvas:
    """A diamond of ``base`` with ``overlay`` at the corners in ``bits``."""
    c = Canvas(ISO_W, ISO_H)
    u, v, inside = _iso_uv()
    tl, tr, br, bl = [(bits >> i) & 1 for i in range(4)]
    f = tl * (1 - u) * (1 - v) + tr * u * (1 - v) + br * u * v + bl * (1 - u) * v
    paint_material(c, inside, base)
    if bits:
        paint_material(c, inside & (f > 0.5), overlay)
    return c


# ── Hexagons (pointy-top) ────────────────────────────────────────────────────


def _hex_vertices():
    slant = (HEX_H - HEX_SIDE) / 2
    return [(HEX_W / 2, 0), (HEX_W, slant), (HEX_W, slant + HEX_SIDE), (HEX_W / 2, HEX_H),
            (0, slant + HEX_SIDE), (0, slant)]


def hex_tile(base: str, overlay: str, bits: int) -> Canvas:
    """A hexagon of ``base`` with ``overlay`` at the vertices in ``bits``:
    the value is interpolated over the triangle fan from the centre (whose
    value is the vertex mean), so along an edge it depends only on that
    edge's two vertices and neighbouring tiles meet seamlessly."""
    c = Canvas(HEX_W, HEX_H)
    verts = _hex_vertices()
    vals = [(bits >> i) & 1 for i in range(6)]
    cx, cy, cv = HEX_W / 2, HEX_H / 2, sum(vals) / 6.0
    yy, xx = np.mgrid[0:HEX_H, 0:HEX_W]
    px, py = xx + 0.5, yy + 0.5
    value = np.full((HEX_H, HEX_W), -1.0)
    for i in range(6):
        (ax, ay), (bx, by) = verts[i], verts[(i + 1) % 6]
        det = (ay - by) * (cx - bx) + (bx - ax) * (cy - by)
        l1 = ((ay - by) * (px - bx) + (bx - ax) * (py - by)) / det  # weight of the centre
        l2 = ((by - cy) * (px - bx) + (cx - bx) * (py - by)) / det  # weight of vertex a
        l3 = 1 - l1 - l2
        inside = (l1 >= -1e-6) & (l2 >= -1e-6) & (l3 >= -1e-6)
        value = np.where(inside & (value < 0), l1 * cv + l2 * vals[i] + l3 * vals[(i + 1) % 6], value)
    inside = value >= 0
    paint_material(c, inside, base)
    if bits:
        paint_material(c, inside & (value > 0.5), overlay)
    return c


# ── Build ────────────────────────────────────────────────────────────────────


def build() -> None:
    out = atlas_dir(ATLAS)
    clear_dir(out)
    house().save(out, "house", outline=False)
    rock().save(out, "rock", outline=False)
    bush().save(out, "bush", outline=False)
    tall_pine().save(out, "tall-pine", outline=False)
    stone_wall().save(out, "stone-wall", outline=False)
    ground_block().save(out, "ground", outline=False)
    ground_block(top_grass=False).save(out, "ground-deep", outline=False)
    ramp(True, 0.0, 1.0).save(out, "ramp-right", outline=False)
    ramp(False, 0.0, 1.0).save(out, "ramp-left", outline=False)
    ramp(True, 0.0, 0.5).save(out, "ramp-right-low", outline=False)
    ramp(True, 0.5, 1.0).save(out, "ramp-right-high", outline=False)
    ramp(False, 0.0, 0.5).save(out, "ramp-left-low", outline=False)
    ramp(False, 0.5, 1.0).save(out, "ramp-left-high", outline=False)
    for bits in range(16):
        iso_tile("grass", "sand", bits).save(out, f"iso-grass-sand-{bits:02d}", outline=False)
    for bits in range(64):
        hex_tile("grass", "water", bits).save(out, f"hex-grass-water-{bits:02d}", outline=False)
    # The house is sliced into 32x32 stamp pieces by the atlas toolchain.
    meta = {"toolchain": "texture_atlas", "sources": [{"role": "images", "path": ATLAS}], "output_name": ATLAS,
            "page_size": 2048, "filter": "nearest", "padding": 2,
            "slices": [{"image": "house", "tile_size": [T, T]}]}
    with open(os.path.join(pixelkit.ASSETS, "textures", ATLAS + ".meta"), "w") as f:
        json.dump(meta, f)
        f.write("\n")
