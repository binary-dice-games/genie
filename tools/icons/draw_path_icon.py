#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Draw the Path Follower icon: a winding path between two points.

White on a transparent 64x64 background, like the rest of the set. Writes
resources/embedded/icons/path.png; the PNG is committed, so a normal build
needs neither this script nor Pillow.

Usage: tools/icons/draw_path_icon.py
"""
import math
import pathlib

from PIL import Image, ImageDraw

ICON_DIR = (pathlib.Path(__file__).resolve().parents[2]
            / "resources" / "embedded" / "icons")
SIZE = 64
SCALE = 8  # supersampling factor, for antialiased edges
WHITE = (255, 255, 255, 255)
CLEAR = (255, 255, 255, 0)
START, END = (12, 50), (52, 14)
DOT, HOLE, STROKE = 9, 4, 5


def disc(draw, at, radius, fill):
    draw.ellipse([(at[0] - radius) * SCALE, (at[1] - radius) * SCALE,
                  (at[0] + radius) * SCALE, (at[1] + radius) * SCALE], fill=fill)


def main():
    image = Image.new("RGBA", (SIZE * SCALE, SIZE * SCALE), CLEAR)
    draw = ImageDraw.Draw(image)
    steps = 200
    for i in range(steps + 1):  # an S from one point to the other
        t = i / steps
        x = START[0] + (END[0] - START[0]) * t + 13 * math.sin(2 * math.pi * t)
        y = START[1] + (END[1] - START[1]) * t + 5 * math.sin(2 * math.pi * t)
        disc(draw, (x, y), STROKE / 2, WHITE)
    for at in (START, END):
        disc(draw, at, DOT, WHITE)
    disc(draw, START, HOLE, CLEAR)
    image.resize((SIZE, SIZE), Image.LANCZOS).save(ICON_DIR / "path.png")


if __name__ == "__main__":
    main()
