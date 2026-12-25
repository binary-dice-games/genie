#!/usr/bin/env python3
# MIT License © 2026 Binary Dice Games
"""Draws the art of the editor's effect and shader previews
(spec/62_shader_thumbnails/DESIGN.md section 4) into
resources/embedded/preview/. Needs Pillow and numpy.

The rectangles in IMAGES are repeated in src/editor/asset_preview_scene.cpp.
After a change raise kAssetPreviewVersion there: sessions keep the old files.
"""
import math
import random
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

PAGE = 1024
SCALE = 4  # supersampling
IMAGES = {  # name: x, y, w, h
    "backdrop": (0, 0, 512, 512),
    "hills": (0, 512, 512, 256),
    "ground": (0, 768, 512, 128),
    "hero": (520, 0, 192, 224),
    "crate": (720, 0, 128, 128),
    "tree": (856, 0, 160, 224),
    "lamp": (520, 232, 96, 192),
}


class Canvas:
    """A supersampled image with a height field that becomes its normals."""

    def __init__(self, w, h):
        self.size = (w, h)
        self.color = Image.new("RGBA", (w * SCALE, h * SCALE))
        self.height = Image.new("L", self.color.size)
        self.draw = ImageDraw.Draw(self.color)

    def shape(self, kind, box, fill, bulge=0, **kw):
        """A shape; `bulge` rounds it off over that many pixels."""
        box = [v * SCALE for v in box]
        if "radius" in kw:
            kw["radius"] *= SCALE
        getattr(self.draw, kind)(box, fill=fill, **kw)
        if bulge:
            mask = Image.new("L", self.color.size)
            getattr(ImageDraw.Draw(mask), kind)(box, fill=255, **kw)
            soft = np.asarray(mask.filter(ImageFilter.GaussianBlur(bulge * SCALE)), dtype=float)
            inside = np.asarray(mask) > 0
            grown = np.where(inside, np.clip(soft * 2 - 255, 0, 255) * min(1, bulge / 24), 0)
            self.height = Image.fromarray(
                np.where(inside, grown, np.asarray(self.height)).astype(np.uint8))

    def finish(self):
        albedo = self.color.resize(self.size, Image.LANCZOS)
        height = np.asarray(self.height.resize(self.size, Image.LANCZOS)
                            .filter(ImageFilter.GaussianBlur(1)), dtype=float) / 255 * 24
        dy, dx = np.gradient(height)
        # Image axes: +x right, +y down.
        n = np.dstack([-dx, -dy, np.ones_like(dx)])
        n /= np.linalg.norm(n, axis=2, keepdims=True)
        rgb = np.clip((n * 0.5 + 0.5) * 255 + 0.5, 0, 255).astype(np.uint8)
        alpha = np.full(rgb.shape[:2] + (1,), 255, np.uint8)
        return albedo, Image.fromarray(np.dstack([rgb, alpha]), "RGBA")


def gradient(size, stops):
    """A vertical gradient of (position, colour) stops."""
    w, h = size
    ys = np.linspace(0, 1, h)
    channels = [np.interp(ys, [s[0] for s in stops], [s[1][c] for s in stops]) for c in range(3)]
    column = np.stack(channels, axis=1)[:, None, :]
    rgb = np.repeat(column, w, axis=1).astype(np.uint8)
    return Image.fromarray(np.dstack([rgb, np.full((h, w), 255, np.uint8)]), "RGBA")


def backdrop(w, h):
    c = Canvas(w, h)
    c.color.paste(gradient(c.color.size, [(0, (28, 38, 92)), (0.45, (122, 78, 150)), (0.75, (255, 158, 108)),
                                          (1, (255, 214, 140))]))
    rng = random.Random(7)
    for _ in range(70):
        x, y, r = rng.uniform(0, w), rng.uniform(0, h * 0.4), rng.uniform(0.8, 2.0)
        c.shape("ellipse", (x - r, y - r, x + r, y + r), (255, 250, 225, 255))
    c.shape("ellipse", (90, 80, 170, 160), (255, 244, 205, 255))
    c.shape("ellipse", (110, 72, 182, 144), (52, 48, 108, 255))
    for base, amp, color, seed in ((330, 80, (112, 82, 142), 3), (380, 60, (78, 62, 118), 5)):
        rng = random.Random(seed)
        points = [(0, h)]
        x = -30
        while x < w + 60:
            points += [(x, base + rng.uniform(0, 25)), (x + 45, base - amp + rng.uniform(0, 40))]
            x += 90
        points.append((w, h))
        c.draw.polygon([(px * SCALE, py * SCALE) for px, py in points], fill=color + (255,))
    return c


def hills(w, h):
    c = Canvas(w, h)
    top = lambda x: 90 + 34 * math.sin(x / 62) + 14 * math.sin(x / 23 + 1)
    points = [(x * SCALE, top(x) * SCALE) for x in range(0, w + 1, 4)]
    c.draw.polygon([(0, h * SCALE)] + points + [(w * SCALE, h * SCALE)], fill=(48, 118, 112, 255))
    points = [(x, y + 18 * SCALE) for x, y in points]
    c.draw.polygon([(0, h * SCALE)] + points + [(w * SCALE, h * SCALE)], fill=(38, 98, 100, 255))
    for x in range(20, w, 58):
        y = top(x) + 8
        c.draw.polygon([(p * SCALE, q * SCALE) for p, q in ((x - 15, y), (x, y - 52), (x + 15, y))],
                       fill=(24, 78, 84, 255))
    return c


def ground(w, h):
    c = Canvas(w, h)
    c.shape("rectangle", (0, 0, w, h), (94, 62, 58, 255))
    c.shape("rectangle", (0, 0, w, 20), (104, 178, 76, 255), 4)
    for x in range(0, w, 16):
        c.shape("ellipse", (x, 10, x + 16, 30), (104, 178, 76, 255), 3)
    for row in range(3):
        for col in range(-1, 9):
            x, y = col * 64 + (row % 2) * 32, 36 + row * 32
            shade = 118 + (col * 7 + row * 5) % 3 * 14
            c.shape("rounded_rectangle", (x + 2, y + 2, x + 60, y + 28), (shade, shade - 34, shade - 44, 255), 5,
                    radius=6)
    return c


def hero(w, h):
    """A small robot: flat colours, hard edges, thin lines and round shapes."""
    c = Canvas(w, h)
    dark, red, white = (44, 48, 74, 255), (226, 70, 62, 255), (240, 236, 222, 255)
    c.shape("rectangle", (93, 12, 99, 40), dark)
    c.shape("ellipse", (84, 2, 108, 26), (255, 206, 72, 255), 8)
    for x in (54, 110):
        c.shape("rounded_rectangle", (x, 180, x + 28, 214), dark, 6, radius=6)
        c.shape("rounded_rectangle", (x - 6, 204, x + 34, 222), red, 6, radius=8)
    c.shape("rounded_rectangle", (8, 124, 38, 176), dark, 9, radius=14)
    c.shape("rounded_rectangle", (154, 124, 184, 176), dark, 9, radius=14)
    c.shape("rounded_rectangle", (36, 112, 156, 192), red, 16, radius=20)
    for i in range(4):
        c.shape("rectangle", (66 + 16 * i, 160, 72 + 16 * i, 182), white)
    c.shape("ellipse", (80, 122, 112, 154), (92, 214, 232, 255), 10)
    c.shape("rounded_rectangle", (24, 34, 168, 120), white, 20, radius=30)
    c.shape("rounded_rectangle", (40, 50, 152, 106), dark, 4, radius=18)
    for x in (58, 108):
        c.shape("ellipse", (x, 62, x + 26, 92), (92, 232, 214, 255))
        c.shape("ellipse", (x + 13, 66, x + 21, 74), (255, 255, 255, 255))
    return c


def crate(w, h):
    c = Canvas(w, h)
    c.shape("rounded_rectangle", (2, 2, 126, 126), (138, 88, 48, 255), 6, radius=8)
    for i in range(4):
        c.shape("rectangle", (16, 16 + i * 25, 112, 37 + i * 25), (196, 138, 78, 255), 4)
    c.draw.line([(22 * SCALE, 106 * SCALE), (106 * SCALE, 22 * SCALE)], fill=(138, 88, 48, 255), width=12 * SCALE)
    for x in (6, 112):
        for y in (6, 112):
            c.shape("ellipse", (x, y, x + 10, y + 10), (232, 214, 160, 255), 3)
    return c


def tree(w, h):
    c = Canvas(w, h)
    c.shape("rounded_rectangle", (66, 140, 94, 222), (112, 74, 58, 255), 8, radius=6)
    for box, color in (((6, 70, 100, 156), (44, 126, 78)), ((64, 62, 156, 154), (56, 146, 84)),
                       ((30, 6, 132, 108), (88, 184, 96))):
        c.shape("ellipse", box, color + (255,), 18)
    for x, y in ((52, 48), (96, 34), (34, 110), (116, 104), (82, 84)):
        c.shape("ellipse", (x - 8, y - 8, x + 8, y + 8), (240, 84, 92, 255), 6)
    return c


def lamp(w, h):
    c = Canvas(w, h)
    c.shape("rectangle", (43, 60, 53, 184), (52, 54, 78, 255), 3)
    c.shape("rounded_rectangle", (26, 176, 70, 192), (52, 54, 78, 255), 5, radius=6)
    c.shape("rounded_rectangle", (22, 8, 74, 70), (52, 54, 78, 255), 5, radius=10)
    c.shape("rounded_rectangle", (30, 16, 66, 62), (255, 236, 160, 255), 0, radius=8)
    return c


def main():
    out = Path(__file__).resolve().parents[2] / "resources" / "embedded" / "preview"
    out.mkdir(parents=True, exist_ok=True)
    albedo = Image.new("RGBA", (PAGE, PAGE))
    normal = Image.new("RGBA", (PAGE, PAGE), (128, 128, 255, 255))
    for name, (x, y, w, h) in IMAGES.items():
        a, n = globals()[name](w, h).finish()
        albedo.paste(a, (x, y))
        normal.paste(n, (x, y))
    # 896 rows are used.
    for channel, page in (("albedo", albedo), ("normal", normal)):
        page.crop((0, 0, PAGE, 896)).save(out / f"preview.{channel}.0.png", optimize=True)


if __name__ == "__main__":
    main()
