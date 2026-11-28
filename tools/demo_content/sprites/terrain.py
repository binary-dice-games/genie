"""Terrain atlas: 32x32 tile sheet, edge transitions, 512x512 ground chunks
and animated water/lava (spec/25_genie_app_and_demos DESIGN.md 5.4).

Materials are painted with noise in *world* coordinates, so every tile and
chunk of a material shares one look and tiles line up seamlessly.
"""

import numpy as np

from pixelkit import Canvas, atlas_dir, clear_dir, frame_name, rng, value_noise, write_atlas_meta

ATLAS = "terrain"
T = 32  # tile size
GROUND_BUDGET = 0.05  # depth band budget (DESIGN 5.3, "Ground")


# ── Materials ────────────────────────────────────────────────────────────────


def _noise(w, h, ox, oy, scale, seed, period=512):
    """World-space noise sampled at (ox.., oy..), periodic over ``period``."""
    big = _noise_cache(scale, seed, period)
    ys = (np.arange(h) + oy) % period
    xs = (np.arange(w) + ox) % period
    return big[np.ix_(ys, xs)]


_CACHE = {}


def _noise_cache(scale, seed, period):
    k = (scale, seed, period)
    if k not in _CACHE:
        _CACHE[k] = value_noise(period, period, scale, seed, octaves=3)
    return _CACHE[k]


def paint_material(c: Canvas, mask: np.ndarray, material: str, ox: int = 0, oy: int = 0, frame: int = 0) -> None:
    """Fill ``mask`` of ``c`` with ``material`` as seen at world offset."""
    w, h = c.w, c.h
    if material in ("grass", "grass_dark", "tallgrass"):
        n = _noise(w, h, ox, oy, 24, "grass")
        fine = _noise(w, h, ox, oy, 96, "grass_fine")
        base = {"grass": 0.5, "grass_dark": 0.3, "tallgrass": 0.42}[material]
        shade = base + 0.2 * (np.round(n * 4) / 4 - 0.5) + 0.1 * (fine > 0.66) - 0.08 * (fine < 0.28)
        # Short blade strokes: a pixel lighter than the one below it.
        yy, xx = np.mgrid[0:h, 0:w]
        blades = _noise(w, h, ox, oy, 160, "blades")
        stroke = (blades > 0.7) & (((xx + ox) * 7 + (yy + oy) * 3) % 5 == 0)
        shade = shade + 0.16 * stroke
        c.paint(mask, "grass", shade, 1.0 + 2 * n + stroke, 0.6)
        if material == "tallgrass":
            r = rng("tallgrass", ox, oy)
            for _ in range(w * h // 18):
                x, y = r.integers(0, w), r.integers(2, h)
                if mask[y, x]:
                    c.line(x, y, x + r.integers(-1, 2), y - r.integers(3, 6), "grass", 0.75, 1, height=4)
    elif material == "dirt":
        n = _noise(w, h, ox, oy, 20, "dirt")
        pebbles = _noise(w, h, ox, oy, 128, "pebbles") > 0.78
        c.paint(mask, "dirt", 0.42 + 0.25 * (np.round(n * 3) / 3 - 0.5) + 0.25 * pebbles, 0.5 + n + pebbles, 0.8)
    elif material == "sand":
        n = _noise(w, h, ox, oy, 16, "sand")
        ripple = np.sin((np.arange(h)[:, None] + oy) * 0.55 + n * 6) > 0.6
        c.paint(mask, "sand", 0.62 + 0.18 * (n - 0.5) - 0.12 * ripple, 0.5 + n * 0.6, 0.5)
    elif material in ("cobble", "dungeon"):
        ramp = "stone" if material == "cobble" else "brick"
        cell = 12 if material == "cobble" else 16
        yy, xx = np.mgrid[0:h, 0:w]
        gx, gy = (xx + ox), (yy + oy)
        if material == "dungeon":
            row = gy // (cell // 2)
            gx = gx + (row % 2) * (cell // 2)
            bx, by = gx % cell, gy % (cell // 2)
            edge = np.minimum(np.minimum(bx, cell - 1 - bx), np.minimum(by, cell // 2 - 1 - by))
        else:
            # Voronoi-ish cobbles from jittered cell centres.
            r = rng("cobble")
            jit = r.random((64, 64, 2)) * 0.6 + 0.2
            cx, cy = gx // cell, gy // cell
            best = np.full((h, w), 1e9)
            second = np.full((h, w), 1e9)
            for dy in (-1, 0, 1):
                for dx in (-1, 0, 1):
                    nxc, nyc = cx + dx, cy + dy
                    j = jit[nyc % 64, nxc % 64]
                    px, py = (nxc + j[..., 0]) * cell, (nyc + j[..., 1]) * cell
                    d = np.hypot(gx - px, gy - py)
                    second = np.where(d < best, best, np.minimum(second, d))
                    best = np.minimum(best, d)
            edge = (second - best) / 2
        n = _noise(w, h, ox, oy, 32, material)
        stone = np.clip(edge / 3.0, 0, 1)
        shade = 0.3 + 0.35 * stone + 0.15 * (np.round(n * 3) / 3 - 0.5)
        c.paint(mask, ramp, shade, 3 * stone + n, 1.6)
    elif material in ("water", "lava"):
        ramp = material
        t = frame / 8.0 * 2 * np.pi
        yy, xx = np.mgrid[0:h, 0:w]
        gx, gy = xx + ox, yy + oy
        n = _noise(w, h, ox, oy, 12, material)
        wave = np.sin(gx * 0.19 + gy * 0.07 + t + n * 4) + np.sin(gy * 0.23 - t + n * 3)
        if material == "water":
            shade = 0.45 + 0.08 * wave + 0.25 * (wave > 1.45)
            c.paint(mask, ramp, shade, 1.5 + wave, 0.7)
        else:
            crust = n > 0.62
            shade = np.where(crust, 0.12 + 0.1 * wave, 0.62 + 0.14 * wave + 0.2 * (wave > 1.3))
            c.paint(mask, ramp, shade, np.where(crust, 3.0, 1.0 + 0.4 * wave), 0.8, emit=False)
            c.emit[mask & ~crust] = True
    elif material == "wall_top":
        n = _noise(w, h, ox, oy, 20, "walltop")
        c.paint(mask, "stone", 0.55 + 0.15 * (np.round(n * 3) / 3 - 0.5), 6 + n, 1.2)
    elif material == "wall_face":
        yy, xx = np.mgrid[0:h, 0:w]
        gy, gx = yy + oy, xx + ox
        gx = gx + ((gy // 8) % 2) * 8
        mortar = ((gy % 8) == 0) | ((gx % 16) == 0)
        n = _noise(w, h, ox, oy, 40, "wallface")
        c.paint(mask, "brick", np.where(mortar, 0.15, 0.35 + 0.2 * (n - 0.5)), np.where(mortar, 0, 2), 1.6)
    elif material == "cliff":
        yy, xx = np.mgrid[0:h, 0:w]
        n = _noise(w, h, ox, oy, 10, "cliff")
        strata = np.sin((yy + oy) * 0.5 + n * 5)
        c.paint(mask, "stone", 0.3 + 0.12 * strata + 0.1 * (n - 0.5), 2 + strata * 1.5 + n * 3, 1.8)
    elif material == "planks":
        yy, xx = np.mgrid[0:h, 0:w]
        gx = xx + ox
        seam = (gx % 8) == 0
        n = _noise(w, h, ox, oy, 30, "planks")
        c.paint(mask, "wood", np.where(seam, 0.15, 0.5 + 0.2 * (n - 0.5)), np.where(seam, 0, 2), 1.3)
    else:
        raise ValueError(material)


def tile(material: str, ox: int = 0, oy: int = 0, frame: int = 0, size: int = T) -> Canvas:
    c = Canvas(size, size)
    paint_material(c, np.ones((size, size), bool), material, ox, oy, frame)
    return c


# ── Transitions ──────────────────────────────────────────────────────────────


def corner_mask(bits: int, ox: int, oy: int, seed: str) -> np.ndarray:
    """Where the *overlay* material lies in a tile whose corners (TL=1, TR=2,
    BR=4, BL=8) are set in ``bits`` -- a marching-squares blob with a noisy
    edge, continuous with its neighbours."""
    yy, xx = np.mgrid[0:T, 0:T]
    u, v = (xx + 0.5) / T, (yy + 0.5) / T
    corners = [(bits >> i) & 1 for i in range(4)]
    tl, tr, br, bl = corners
    f = tl * (1 - u) * (1 - v) + tr * u * (1 - v) + br * u * v + bl * (1 - u) * v
    n = _noise(T, T, ox, oy, 24, seed)
    return f + 0.35 * (n - 0.5) > 0.5


def transition(base: str, overlay: str, bits: int) -> Canvas:
    c = tile(base)
    m = corner_mask(bits, 0, 0, base + overlay)
    paint_material(c, m, overlay)
    # A darker rim where the overlay meets the base.
    rim = m & ~_erode(m)
    if overlay == "water":
        c.shade[rim] = 0.85  # foam
    else:
        c.shade[rim] = np.clip(c.shade[rim] - 0.18, 0, 1)
    return c


def _erode(m):
    e = m.copy()
    e[1:, :] &= m[:-1, :]
    e[:-1, :] &= m[1:, :]
    e[:, 1:] &= m[:, :-1]
    e[:, :-1] &= m[:, 1:]
    return e


# ── Chunks ───────────────────────────────────────────────────────────────────

CHUNK = 512


def chunk(kind: str) -> Canvas:
    c = Canvas(CHUNK, CHUNK)
    full = np.ones((CHUNK, CHUNK), bool)
    yy, xx = np.mgrid[0:CHUNK, 0:CHUNK]
    n = value_noise(CHUNK, CHUNK, 4, "chunk_" + kind)
    if kind == "meadow":
        paint_material(c, full, "grass")
        paint_material(c, n > 0.66, "tallgrass")
        path = np.abs(yy - (CHUNK * 0.55 + 60 * np.sin(xx / 90.0))) < 18 + 6 * n
        paint_material(c, path, "dirt")
        _flowers(c, ~path, "meadow")
    elif kind == "village":
        paint_material(c, full, "grass")
        square = (np.abs(xx - 256) < 170 + 20 * n) & (np.abs(yy - 256) < 150 + 20 * n)
        paint_material(c, square, "cobble")
        roads = ((np.abs(xx - 256) < 26) | (np.abs(yy - 256) < 26)) & ~square
        paint_material(c, roads, "dirt")
    elif kind == "forest":
        paint_material(c, full, "grass_dark")
        paint_material(c, n > 0.6, "dirt")
        r = rng("forest_leaves")
        for _ in range(900):
            x, y = r.integers(0, CHUNK), r.integers(0, CHUNK)
            c.pixel(x, y, "wood" if r.random() < 0.5 else "gold", 0.45 + 0.3 * r.random(), 1.0)
    elif kind == "shore":
        line = CHUNK * 0.5 + 40 * np.sin(xx / 70.0) + 30 * (n - 0.5)
        sand = yy > line - 90
        paint_material(c, ~sand, "grass")
        paint_material(c, sand, "sand")
        water = yy > line + 40
        paint_material(c, water, "water")
        foam = water & ~_erode(_erode(water))
        c.shade[foam] = 0.9
    elif kind == "dungeon":
        paint_material(c, full, "dungeon")
        border = (xx < 32) | (xx >= CHUNK - 32) | (yy < 32) | (yy >= CHUNK - 32)
        paint_material(c, border, "wall_top")
    else:
        raise ValueError(kind)
    return c


def _flowers(c: Canvas, allowed: np.ndarray, seed: str) -> None:
    r = rng("flowers", seed)
    for _ in range(140):
        x, y = int(r.integers(2, c.w - 2)), int(r.integers(2, c.h - 2))
        if not allowed[y, x]:
            continue
        ramp = ["red", "gold", "purple", "ui"][int(r.integers(0, 4))]
        for dx, dy in ((0, -1), (-1, 0), (1, 0), (0, 1)):
            c.pixel(x + dx, y + dy, ramp, 0.8, 1.5)
        c.pixel(x, y, "gold", 0.95, 2.0)


# ── Build ────────────────────────────────────────────────────────────────────

TILES = ["grass", "grass_dark", "tallgrass", "dirt", "sand", "cobble", "dungeon", "wall_top", "wall_face",
         "cliff", "planks"]
PAIRS = [("grass", "dirt"), ("grass", "sand"), ("grass", "water")]
CHUNKS = ["meadow", "village", "forest", "shore", "dungeon"]


def build() -> None:
    out = atlas_dir(ATLAS)
    clear_dir(out)
    for name in TILES:
        for variant in range(2 if name in ("grass", "dirt") else 1):
            t = tile(name, ox=variant * 97, oy=variant * 53)
            t.save(out, f"tile-{name}{'-' + str(variant) if variant else ''}", outline=False,
                   depth_mode="relief", depth_budget=GROUND_BUDGET)
    for base, overlay in PAIRS:
        for bits in range(1, 15):
            transition(base, overlay, bits).save(out, f"edge-{base}-{overlay}-{bits:02d}", outline=False,
                                                 depth_mode="relief", depth_budget=GROUND_BUDGET)
    for kind in CHUNKS:
        chunk(kind).save(out, f"chunk-{kind}", outline=False, depth_mode="relief", depth_budget=GROUND_BUDGET)
    for material in ("water", "lava"):
        for f in range(8):
            tile(material, frame=f).save(out, frame_name(f"tile-{material}", "flow", f + 1), outline=False,
                                         depth_mode="relief", depth_budget=GROUND_BUDGET)
            tile(material, frame=f, size=128).save(out, frame_name(f"pool-{material}", "flow", f + 1),
                                                   outline=False, depth_mode="relief",
                                                   depth_budget=GROUND_BUDGET)
    write_atlas_meta(ATLAS)
