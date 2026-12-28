#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Draw the Snap to Grid icon: a horseshoe magnet pulling towards a grid.

White on a transparent 64x64 background, like the rest of the set. Writes
resources/embedded/icons/snap.png; the PNG is committed, so a normal build
needs neither this script nor Pillow.

Usage: tools/icons/draw_snap_icon.py
"""
import pathlib

from PIL import Image, ImageDraw

ICON_DIR = (pathlib.Path(__file__).resolve().parents[2]
            / "resources" / "embedded" / "icons")
SIZE = 64
SCALE = 8  # supersampling factor, for antialiased edges
WHITE = (255, 255, 255, 255)
CLEAR = (255, 255, 255, 0)

# The magnet, drawn upright (opening upwards) and then turned to face the grid.
OUTER, INNER = 18, 7     # radii of the horseshoe bend
ARM = 12                 # straight part of each arm
TIP, TIP_GAP = 8, 3      # the pole pieces and the gap that sets them apart
CENTER = (25, 40)        # where the middle of the turned magnet lands

# The grid in the top right corner: two lines each way.
GRID_LEFT, GRID_TOP, GRID_SIDE, GRID_STROKE = 40, 2, 22, 3


def box(x0, y0, x1, y1):
    return [x0 * SCALE, y0 * SCALE, x1 * SCALE - 1, y1 * SCALE - 1]


def magnet():
    """The magnet on its own canvas, centred, so it turns about its middle."""
    height = TIP + TIP_GAP + ARM + OUTER
    image = Image.new("RGBA", (SIZE * SCALE, SIZE * SCALE), CLEAR)
    draw = ImageDraw.Draw(image)
    left, top = SIZE / 2 - OUTER, SIZE / 2 - height / 2
    cx, bend = SIZE / 2, top + TIP + TIP_GAP + ARM
    width = OUTER - INNER
    # The bend: a half ring.
    draw.pieslice(box(left, bend - OUTER, left + 2 * OUTER, bend + OUTER),
                  0, 180, fill=WHITE)
    draw.pieslice(box(cx - INNER, bend - INNER, cx + INNER, bend + INNER),
                  0, 180, fill=CLEAR)
    for x in (left, cx + INNER):
        draw.rectangle(box(x, top, x + width, top + TIP), fill=WHITE)
        draw.rectangle(box(x, top + TIP + TIP_GAP, x + width, bend), fill=WHITE)
    return image


def icon():
    turned = magnet().rotate(-45, resample=Image.BICUBIC)
    image = Image.new("RGBA", turned.size, CLEAR)
    image.alpha_composite(
        turned.crop(turned.getbbox()),
        (CENTER[0] * SCALE - (turned.getbbox()[2] - turned.getbbox()[0]) // 2,
         CENTER[1] * SCALE - (turned.getbbox()[3] - turned.getbbox()[1]) // 2))
    draw = ImageDraw.Draw(image)
    for offset in (GRID_SIDE // 3, GRID_SIDE - GRID_SIDE // 3):
        at = offset - GRID_STROKE / 2
        draw.rectangle(box(GRID_LEFT + at, GRID_TOP,
                           GRID_LEFT + at + GRID_STROKE, GRID_TOP + GRID_SIDE),
                       fill=WHITE)
        draw.rectangle(box(GRID_LEFT, GRID_TOP + at,
                           GRID_LEFT + GRID_SIDE, GRID_TOP + at + GRID_STROKE),
                       fill=WHITE)
    image = image.resize((SIZE, SIZE), Image.LANCZOS)
    # Keep the colour white everywhere, so only alpha carries the shape.
    white = Image.new("RGBA", image.size, WHITE)
    white.putalpha(image.getchannel("A"))
    return white


if __name__ == "__main__":
    icon().save(ICON_DIR / "snap.png")
    print("snap.png")
