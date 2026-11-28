"""Pixel-art toolkit for the demo asset pack (spec/26_genie_app_and_demos
DESIGN.md section 5).

A sprite is drawn as code into a :class:`Canvas`: shapes (domes, capsules,
bevelled boxes, polygons, lines) each write, per pixel,

* a palette **ramp** and a **shade** (0 = darkest .. 1 = lightest), quantized
  to one of the ramp's colours -- so every sprite draws from the one master
  palette (``palette.json``);
* a **height** (in pixels, toward the viewer), from the shape's analytic
  profile;
* a normal-map **strength** (stone/metal strong, cloth/foliage soft).

:meth:`Canvas.save` then writes the three channels the ``texture_atlas``
toolchain expects, ``<name>_color.png``, ``<name>_normal.png`` and
``<name>_depth.png``:

* colour: the quantized palette colours, with a selective (ramp-darkened)
  1 px outline around opaque pixels when ``outline`` is set;
* normal: ``n = normalize(-dh/dx, -dh/dy, 1 / strength)`` in image axes
  (+x right, +y DOWN, +z toward larger depth, where genie's lights sit),
  encoded ``rgb = n * 0.5 + 0.5``; transparent pixels get the flat normal --
  the convention verified in DESIGN section 5.2;
* depth: a per-pixel offset (8-bit, ``value / 255`` is added to the
  object's base depth; larger = further back). ``depth_mode="standing"``
  ramps from 0 at the sprite's base row (its feet) up to ``depth_budget`` at
  the top row, so a character in front of the trunk also covers the canopy;
  ``"relief"`` pushes low (un-raised) pixels back by up to the budget, for
  ground and flat props; ``"flat"`` writes zeros.

Everything is deterministic: randomness comes from :func:`rng` seeded by
name, and PNGs are written without timestamps.
"""

from __future__ import annotations

import colorsys
import hashlib
import json
import math
import os
from typing import Dict, Iterable, List, Optional, Sequence, Tuple

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
ASSETS = os.path.join(REPO, "projects", "demo", "assets")

# ── Palette ──────────────────────────────────────────────────────────────────

#: Ramp name -> (base hue in degrees, saturation, hue shift across the ramp,
#: darkest lightness, lightest lightness). Six shades each: hue-shifted
#: (shadows cooler, highlights warmer), saturation peaking mid-ramp.
RAMP_SPECS: Dict[str, Tuple[float, float, float, float, float]] = {
    "grass": (98, 0.42, 34, 0.12, 0.60),
    "foliage": (125, 0.50, 30, 0.08, 0.55),
    "dirt": (28, 0.40, 18, 0.10, 0.62),
    "sand": (42, 0.45, 14, 0.30, 0.86),
    "stone": (215, 0.10, 20, 0.12, 0.80),
    "brick": (12, 0.38, 18, 0.10, 0.62),
    "wood": (24, 0.45, 18, 0.08, 0.58),
    "water": (205, 0.62, 25, 0.12, 0.78),
    "lava": (16, 0.90, 35, 0.18, 0.72),
    "skin": (24, 0.48, 16, 0.25, 0.86),
    "red": (355, 0.62, 20, 0.12, 0.66),
    "blue": (225, 0.55, 20, 0.12, 0.70),
    "purple": (275, 0.42, 22, 0.10, 0.68),
    "steel": (210, 0.12, 15, 0.12, 0.88),
    "gold": (44, 0.78, 22, 0.20, 0.82),
    "bone": (45, 0.20, 12, 0.24, 0.92),
    "slime": (150, 0.55, 28, 0.12, 0.74),
    "flame": (32, 0.95, 32, 0.30, 0.94),
    "crystal": (190, 0.70, 28, 0.18, 0.88),
    "ui": (225, 0.18, 12, 0.06, 0.95),
}
RAMP_SIZE = 6
OUTLINE_RGB = (24, 20, 28)


def _ramp_colors(hue: float, sat: float, shift: float, lo: float, hi: float) -> List[Tuple[int, int, int]]:
    colors = []
    for i in range(RAMP_SIZE):
        t = i / (RAMP_SIZE - 1)
        h = ((hue + (t - 0.5) * shift) % 360) / 360.0
        s = min(1.0, sat * (0.75 + 0.5 * math.sin(math.pi * t)))
        l = lo + (hi - lo) * t
        r, g, b = colorsys.hls_to_rgb(h, l, s)
        colors.append((round(r * 255), round(g * 255), round(b * 255)))
    return colors


PALETTE: Dict[str, List[Tuple[int, int, int]]] = {
    name: _ramp_colors(*spec) for name, spec in RAMP_SPECS.items()
}


def write_palette_json(path: str = os.path.join(HERE, "palette.json")) -> None:
    """Write the master palette (ramp -> hex colours) for reference/review."""
    doc = {name: ["#%02x%02x%02x" % c for c in cols] for name, cols in PALETTE.items()}
    doc["outline"] = ["#%02x%02x%02x" % OUTLINE_RGB]
    with open(path, "w") as f:
        json.dump(doc, f, indent=2)
        f.write("\n")


# ── Determinism ──────────────────────────────────────────────────────────────


def rng(*names) -> np.random.Generator:
    """A random generator seeded by ``names`` (stable across runs/machines)."""
    digest = hashlib.sha256("/".join(str(n) for n in names).encode()).digest()
    return np.random.default_rng(int.from_bytes(digest[:8], "little"))


def value_noise(w: int, h: int, scale: float, seed: str, octaves: int = 3) -> np.ndarray:
    """Smooth tileable-ish value noise in [0, 1], shape (h, w)."""
    out = np.zeros((h, w))
    amp, total = 1.0, 0.0
    for o in range(octaves):
        cells = max(1, int(round(scale * (2 ** o))))
        grid = rng(seed, o).random((cells + 1, cells + 1))
        grid[-1, :] = grid[0, :]
        grid[:, -1] = grid[:, 0]
        ys = np.linspace(0, cells, h, endpoint=False)
        xs = np.linspace(0, cells, w, endpoint=False)
        y0 = np.floor(ys).astype(int)
        x0 = np.floor(xs).astype(int)
        fy = (ys - y0)[:, None]
        fx = (xs - x0)[None, :]
        fy = fy * fy * (3 - 2 * fy)
        fx = fx * fx * (3 - 2 * fx)
        a = grid[y0][:, x0]
        b = grid[y0][:, x0 + 1]
        c = grid[y0 + 1][:, x0]
        d = grid[y0 + 1][:, x0 + 1]
        out += amp * ((a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy)
        total += amp
        amp *= 0.5
    return out / total


# ── Canvas ───────────────────────────────────────────────────────────────────

LIGHT = np.array([-0.45, -0.6, 0.66])  # baked soft key light: top-left, toward viewer
LIGHT = LIGHT / np.linalg.norm(LIGHT)


class Canvas:
    """A ``w`` x ``h`` sprite: per-pixel ramp, shade, height, strength."""

    def __init__(self, w: int, h: int, base_row: Optional[int] = None):
        self.w, self.h = w, h
        self.ramp = np.full((h, w), -1, dtype=np.int16)      # -1 = transparent
        self.shade = np.zeros((h, w))
        self.height = np.zeros((h, w))
        self.strength = np.ones((h, w))
        self.emit = np.zeros((h, w), dtype=bool)               # flat-lit (no baked shading)
        #: Row of the sprite's ground contact (feet); default the bottom row.
        self.base_row = h - 1 if base_row is None else base_row
        self._ramp_ids = {name: i for i, name in enumerate(PALETTE)}
        self._ramp_names = list(PALETTE)

    # ── Low level ──────────────────────────────────────────────────────────
    def paint(self, mask: np.ndarray, ramp: str, shade, height, strength: float = 1.0,
              nx=None, ny=None, nz=None, light: float = 0.55, emit: bool = False) -> None:
        """Write ``mask`` pixels. ``shade`` (scalar/array) is the base tone;
        when a surface normal (nx, ny, nz) is given, a soft baked light
        modulates it by ``light``."""
        if not mask.any():
            return
        tone = np.broadcast_to(np.asarray(shade, dtype=float), mask.shape).copy()
        if nx is not None and not emit:
            lam = np.clip(nx * LIGHT[0] + ny * LIGHT[1] + nz * LIGHT[2], -1, 1)
            tone = tone + light * (lam - 0.55) * 0.9
        self.ramp[mask] = self._ramp_ids[ramp]
        self.shade[mask] = np.clip(tone, 0, 1)[mask]
        self.height[mask] = np.broadcast_to(np.asarray(height, dtype=float), mask.shape)[mask]
        self.strength[mask] = strength
        self.emit[mask] = emit

    def grid(self) -> Tuple[np.ndarray, np.ndarray]:
        yy, xx = np.mgrid[0:self.h, 0:self.w]
        return xx + 0.5, yy + 0.5

    # ── Shapes ─────────────────────────────────────────────────────────────
    def dome(self, cx, cy, rx, ry, ramp, shade=0.55, height=None, z=0.0, strength=1.0,
             light=0.55, emit=False, clip=None):
        """Ellipse shaded as a dome; peak height ``height`` (default min radius)."""
        xx, yy = self.grid()
        dx, dy = (xx - cx) / rx, (yy - cy) / ry
        r2 = dx * dx + dy * dy
        mask = r2 <= 1.0
        if clip is not None:
            mask &= clip
        hgt = (min(rx, ry) if height is None else height)
        prof = np.sqrt(np.clip(1 - r2, 0, 1))
        nx, ny, nz = dx * 0.9, dy * 0.9, prof + 0.25
        norm = np.sqrt(nx * nx + ny * ny + nz * nz)
        self.paint(mask, ramp, shade, z + hgt * prof, strength, nx / norm, ny / norm, nz / norm, light, emit)
        return mask

    def capsule(self, x0, y0, x1, y1, r, ramp, shade=0.55, z=0.0, strength=1.0, light=0.55, emit=False):
        """A rounded limb from (x0, y0) to (x1, y1), radius ``r``, cylinder-shaded."""
        xx, yy = self.grid()
        vx, vy = x1 - x0, y1 - y0
        ll = vx * vx + vy * vy or 1e-9
        t = np.clip(((xx - x0) * vx + (yy - y0) * vy) / ll, 0, 1)
        px, py = x0 + t * vx - xx, y0 + t * vy - yy
        d = np.sqrt(px * px + py * py)
        mask = d <= r
        prof = np.sqrt(np.clip(1 - (d / max(r, 1e-6)) ** 2, 0, 1))
        nx, ny = -px / max(r, 1e-6), -py / max(r, 1e-6)
        nz = prof + 0.2
        norm = np.sqrt(nx * nx + ny * ny + nz * nz)
        self.paint(mask, ramp, shade, z + r * prof, strength, nx / norm, ny / norm, nz / norm, light, emit)
        return mask

    def box(self, x0, y0, x1, y1, ramp, shade=0.55, bevel=2.0, height=4.0, z=0.0, strength=1.0,
            light=0.55, emit=False, front=0, front_shade=None):
        """A bevelled box (crate, wall, chest). ``front`` rows at the bottom
        are a vertical front face (3/4 view), shaded ``front_shade``."""
        xx, yy = self.grid()
        mask = (xx >= x0) & (xx < x1) & (yy >= y0) & (yy < y1)
        ex = np.minimum(xx - x0, x1 - xx)
        ey = np.minimum(yy - y0, y1 - front - yy)
        e = np.clip(np.minimum(ex, ey) / max(bevel, 1e-6), 0, 1)
        nx = np.where(ex < ey, np.sign(xx - (x0 + x1) / 2), 0) * (1 - e)
        ny = np.where(ey <= ex, np.sign(yy - (y0 + y1 - front) / 2), 0) * (1 - e)
        nz = np.ones_like(nx)
        norm = np.sqrt(nx * nx + ny * ny + nz * nz)
        hgt = z + height * e
        self.paint(mask, ramp, shade, hgt, strength, nx / norm, ny / norm, nz / norm, light, emit)
        if front > 0:
            fmask = mask & (yy >= y1 - front)
            fs = shade - 0.2 if front_shade is None else front_shade
            self.paint(fmask, ramp, fs, z + height * 0.3, strength, np.zeros_like(nx), np.ones_like(nx) * 0.9,
                       np.ones_like(nx) * 0.45, light, emit)
        return mask

    def polygon(self, pts: Sequence[Tuple[float, float]], ramp, shade=0.55, height=2.0, z=0.0,
                strength=1.0, light=0.4, emit=False, bulge=True):
        """A filled polygon; ``bulge`` raises it toward its interior."""
        xx, yy = self.grid()
        mask = _point_in_poly(xx, yy, pts)
        if not mask.any():
            return mask
        if bulge:
            dist = _distance_inside(mask)
            prof = np.clip(dist / max(dist.max(), 1), 0, 1)
            gy, gx = np.gradient(prof)
            nx, ny, nz = -gx * 3, -gy * 3, np.ones_like(prof)
            norm = np.sqrt(nx * nx + ny * ny + nz * nz)
            self.paint(mask, ramp, shade, z + height * prof, strength, nx / norm, ny / norm, nz / norm, light, emit)
        else:
            self.paint(mask, ramp, shade, z + height, strength, emit=emit)
        return mask

    def line(self, x0, y0, x1, y1, ramp, shade=0.5, width=1.0, z=0.0, height=0.5, emit=False):
        """A thin flat line (seams, cracks, blades)."""
        xx, yy = self.grid()
        vx, vy = x1 - x0, y1 - y0
        ll = vx * vx + vy * vy or 1e-9
        t = np.clip(((xx - x0) * vx + (yy - y0) * vy) / ll, 0, 1)
        d = np.hypot(x0 + t * vx - xx, y0 + t * vy - yy)
        mask = d <= width / 2
        self.paint(mask, ramp, shade, z + height, 1.0, emit=emit)
        return mask

    def rect(self, x0, y0, x1, y1, ramp, shade=0.5, height=0.0, z=0.0, emit=False, strength=1.0):
        xx, yy = self.grid()
        mask = (xx >= x0) & (xx < x1) & (yy >= y0) & (yy < y1)
        self.paint(mask, ramp, shade, z + height, strength, emit=emit)
        return mask

    def pixel(self, x, y, ramp, shade=0.5, height=None, emit=False):
        x, y = int(x), int(y)
        if 0 <= x < self.w and 0 <= y < self.h:
            self.ramp[y, x] = self._ramp_ids[ramp]
            self.shade[y, x] = shade
            if height is not None:
                self.height[y, x] = height
            self.emit[y, x] = emit

    def texture(self, mask, ramp, base, amount, noise: np.ndarray, levels: int = 0):
        """Re-shade ``mask`` pixels as ``base + amount * (noise - 0.5)``;
        with ``levels`` > 0 the noise is posterized (crisp pixel clusters)."""
        n = noise
        if levels:
            n = np.round(n * levels) / levels
        self.paint(mask, ramp, base + amount * (n - 0.5), self.height + amount * (n - 0.5) * 2,
                   float(self.strength[mask].mean()) if mask.any() else 1.0)

    def shift(self, dx: int, dy: int) -> "Canvas":
        """A copy moved by whole pixels (transparent fill)."""
        out = Canvas(self.w, self.h, self.base_row)
        for a, b in (("ramp", -1), ("shade", 0), ("height", 0), ("strength", 1), ("emit", False)):
            src = getattr(self, a)
            dst = np.full_like(src, b)
            ys = slice(max(dy, 0), self.h + min(dy, 0))
            xs = slice(max(dx, 0), self.w + min(dx, 0))
            yd = slice(max(-dy, 0), self.h + min(-dy, 0))
            xd = slice(max(-dx, 0), self.w + min(-dx, 0))
            dst[ys, xs] = src[yd, xd]
            setattr(out, a, dst)
        return out

    def rotated(self, angle: float, px: float, py: float) -> "Canvas":
        """A copy rotated by ``angle`` radians (clockwise on screen) about
        (px, py), nearest-neighbour. Heights rotate with the pixels, so the
        derived normal map stays consistent with the colours."""
        out = Canvas(self.w, self.h, self.base_row)
        yy, xx = np.mgrid[0:self.h, 0:self.w]
        ca, sa = math.cos(-angle), math.sin(-angle)
        sx = np.round(ca * (xx + 0.5 - px) - sa * (yy + 0.5 - py) + px - 0.5).astype(int)
        sy = np.round(sa * (xx + 0.5 - px) + ca * (yy + 0.5 - py) + py - 0.5).astype(int)
        ok = (sx >= 0) & (sx < self.w) & (sy >= 0) & (sy < self.h)
        for a in ("ramp", "shade", "height", "strength", "emit"):
            src = getattr(self, a)
            dst = getattr(out, a)
            dst[ok] = src[sy[ok], sx[ok]]
        return out

    # ── Output ─────────────────────────────────────────────────────────────
    def colors(self, outline: bool = True) -> np.ndarray:
        """RGBA (h, w, 4) uint8: palette-quantized, optional selective outline."""
        rgba = np.zeros((self.h, self.w, 4), dtype=np.uint8)
        idx = np.clip(np.round(self.shade * (RAMP_SIZE - 1)).astype(int), 0, RAMP_SIZE - 1)
        for rid, name in enumerate(self._ramp_names):
            m = self.ramp == rid
            if not m.any():
                continue
            cols = np.array(PALETTE[name], dtype=np.uint8)
            rgba[m, :3] = cols[idx[m]]
            rgba[m, 3] = 255
        if outline:
            opaque = self.ramp >= 0
            border = _dilate(opaque) & ~opaque
            # Selective outline: the darkest shade of the neighbouring ramp.
            neighbour = _neighbour_ramp(self.ramp)
            for rid, name in enumerate(self._ramp_names):
                m = border & (neighbour == rid)
                if m.any():
                    dark = np.array(PALETTE[name][0], dtype=float) * 0.6 + np.array(OUTLINE_RGB) * 0.4
                    rgba[m, :3] = dark.astype(np.uint8)
                    rgba[m, 3] = 255
        return rgba

    def normals(self, outline: bool = True) -> np.ndarray:
        h = self.height * self.strength
        gy, gx = np.gradient(h)
        n = np.dstack([-gx, -gy, np.ones_like(h)])
        n /= np.linalg.norm(n, axis=2, keepdims=True)
        out = np.zeros((self.h, self.w, 4), dtype=np.uint8)
        out[..., :3] = np.round((n * 0.5 + 0.5) * 255).astype(np.uint8)
        out[..., 3] = 255
        opaque = self.ramp >= 0
        if outline:
            opaque = opaque | (_dilate(opaque))
        out[~opaque, :3] = (128, 128, 255)
        # Emissive (flat-lit) pixels keep a flat normal too.
        out[self.emit & (self.ramp >= 0), :3] = (128, 128, 255)
        return out

    def depths(self, mode: str = "standing", budget: float = 0.10) -> np.ndarray:
        """8-bit depth offsets (value / 255 is added to the base depth)."""
        out = np.zeros((self.h, self.w, 4), dtype=np.uint8)
        out[..., 3] = 255
        if mode == "flat" or budget <= 0:
            return out
        if mode == "standing":
            rows = np.arange(self.h)[:, None] * np.ones((1, self.w))
            frac = np.clip((self.base_row - rows) / max(self.base_row, 1), 0, 1)
            val = frac * budget
        elif mode == "relief":
            hmax = max(float(self.height.max()), 1e-6)
            val = (1 - np.clip(self.height / hmax, 0, 1)) * budget
        else:
            raise ValueError(mode)
        v = np.clip(np.round(val * 255), 0, 255).astype(np.uint8)
        out[..., 0] = out[..., 1] = out[..., 2] = v
        return out

    def save(self, directory: str, name: str, outline: bool = True, depth_mode: str = "standing",
             depth_budget: float = 0.10) -> None:
        """Write ``<name>_color/_normal/_depth.png`` (``name`` may carry the
        ``_<anim>_<frame>`` suffix *after* the channel, see :func:`frame_name`)."""
        os.makedirs(directory, exist_ok=True)
        base, suffix = split_frame_name(name)
        write_png(os.path.join(directory, f"{base}_color{suffix}.png"), self.colors(outline))
        write_png(os.path.join(directory, f"{base}_normal{suffix}.png"), self.normals(outline))
        write_png(os.path.join(directory, f"{base}_depth{suffix}.png"), self.depths(depth_mode, depth_budget))


# ── Naming ───────────────────────────────────────────────────────────────────


def frame_name(base: str, anim: str, frame: int) -> str:
    """``hero`` + ``walk-down`` + 3 -> ``hero|walk-down_03`` (see split)."""
    return f"{base}|{anim}_{frame:02d}"


def split_frame_name(name: str) -> Tuple[str, str]:
    if "|" in name:
        base, rest = name.split("|", 1)
        return base, "_" + rest
    return name, ""


# ── Helpers ──────────────────────────────────────────────────────────────────


def write_png(path: str, rgba: np.ndarray) -> None:
    """Deterministic PNG (no timestamp/text chunks, fixed compression)."""
    Image.fromarray(rgba, "RGBA").save(path, format="PNG", optimize=False, compress_level=9)


def _dilate(m: np.ndarray) -> np.ndarray:
    out = m.copy()
    out[1:, :] |= m[:-1, :]
    out[:-1, :] |= m[1:, :]
    out[:, 1:] |= m[:, :-1]
    out[:, :-1] |= m[:, 1:]
    return out


def _neighbour_ramp(ramp: np.ndarray) -> np.ndarray:
    out = np.full_like(ramp, -1)
    for sl_dst, sl_src in (((slice(1, None), slice(None)), (slice(None, -1), slice(None))),
                           ((slice(None, -1), slice(None)), (slice(1, None), slice(None))),
                           ((slice(None), slice(1, None)), (slice(None), slice(None, -1))),
                           ((slice(None), slice(None, -1)), (slice(None), slice(1, None)))):
        src = ramp[sl_src]
        dst = out[sl_dst]
        take = (dst < 0) & (src >= 0)
        dst[take] = src[take]
    return out


def _point_in_poly(xx, yy, pts) -> np.ndarray:
    inside = np.zeros(xx.shape, dtype=bool)
    n = len(pts)
    for i in range(n):
        x0, y0 = pts[i]
        x1, y1 = pts[(i + 1) % n]
        cond = ((y0 > yy) != (y1 > yy))
        xi = (x1 - x0) * (yy - y0) / ((y1 - y0) if y1 != y0 else 1e-9) + x0
        inside ^= cond & (xx < xi)
    return inside


def _distance_inside(mask: np.ndarray) -> np.ndarray:
    """Approximate distance (px) of each mask pixel to the mask edge."""
    dist = np.zeros(mask.shape)
    cur = mask.copy()
    d = 0
    while cur.any() and d < 64:
        d += 1
        dist[cur] = d
        er = cur.copy()
        er[1:, :] &= cur[:-1, :]
        er[:-1, :] &= cur[1:, :]
        er[:, 1:] &= cur[:, :-1]
        er[:, :-1] &= cur[:, 1:]
        er[0, :] = er[-1, :] = False
        er[:, 0] = er[:, -1] = False
        cur = er
    return dist


def atlas_dir(atlas: str) -> str:
    """Source image directory of atlas ``atlas`` (``textures/<atlas>/``)."""
    return os.path.join(ASSETS, "textures", atlas)


def png_size(path: str):
    """(width, height) from a PNG's IHDR chunk."""
    with open(path, "rb") as f:
        head = f.read(24)
    return int.from_bytes(head[16:20], "big"), int.from_bytes(head[20:24], "big")


def feet_pivots(atlas: str, names) -> list:
    """`.meta` "pivots" entries placing each base image's pivot at its feet:
    horizontally centred, 4 px above the bottom edge (spec/27_sprite_sorting,
    the point standing sprites are y-sorted by). The size comes from the
    image's first colour source in ``textures/<atlas>/``."""
    files = sorted(os.listdir(atlas_dir(atlas)))
    out = []
    for name in names:
        first = next(f for f in files if f.startswith(name + "_color"))
        w, h = png_size(os.path.join(atlas_dir(atlas), first))
        out.append({"image": name, "pivot_px": [w / 2, h - 4]})
    return out


def write_atlas_meta(atlas: str, page_size: int = 4096, feet=()) -> None:
    """The atlas ``.meta``; ``feet`` names base images that stand on the
    ground and get a feet pivot (see feet_pivots())."""
    path = os.path.join(ASSETS, "textures", atlas + ".meta")
    meta = {"toolchain": "texture_atlas", "sources": [{"role": "images", "path": atlas}],
            "output_name": atlas, "page_size": page_size, "filter": "nearest", "padding": 2}
    if feet:
        meta["pivots"] = feet_pivots(atlas, feet)
    with open(path, "w") as f:
        json.dump(meta, f)
        f.write("\n")


def clear_dir(path: str) -> None:
    """Remove every generated PNG in ``path`` (so renamed sprites don't linger)."""
    if os.path.isdir(path):
        for f in os.listdir(path):
            if f.endswith(".png"):
                os.remove(os.path.join(path, f))
