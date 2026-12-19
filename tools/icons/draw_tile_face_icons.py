#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Draw the face selector icons of the Tiles panel: a dashed cube with the
faces a choice paints filled.

White on a transparent 64x64 background, like the rest of the set. Writes
resources/embedded/icons/tile_face_*.png; the PNGs are committed, so a normal
build needs neither this script nor Pillow.

Usage: tools/icons/draw_tile_face_icons.py
"""
import pathlib

from PIL import Image, ImageDraw

ICON_DIR = (pathlib.Path(__file__).resolve().parents[2]
            / "resources" / "embedded" / "icons")
SIZE = 64
SCALE = 8  # supersampling factor, for antialiased edges
STROKE = 3
DASH, GAP = 6.0, 4.0

# Oblique cube: the near face is a square, the depth goes up and to the right.
# Corners are (x, y, z): right, up, away.
EDGE, DEPTH = 36, 18


def corner(x, y, z):
    return (5 + x * EDGE + z * DEPTH, 59 - y * EDGE - z * DEPTH)


def face(axis, value):
    """The four corners of the face where coordinate `axis` is `value`."""
    out = []
    for a, b in ((0, 0), (1, 0), (1, 1), (0, 1)):
        c = [a, b]
        c.insert(axis, value)
        out.append(corner(*c))
    return out


BOTTOM, TOP = face(1, 0), face(1, 1)
FRONT, BACK = face(2, 0), face(2, 1)
LEFT, RIGHT = face(0, 0), face(0, 1)

# (face, alpha), far to near: alphas tell overlapping faces apart.
ICONS = {
    "tile_face_floor": [(BOTTOM, 255)],
    "tile_face_wall": [(FRONT, 255)],
    # The walls around an open top (the two seen from outside), in two shades
    # so the corner between them shows.
    "tile_face_sides": [(RIGHT, 140), (FRONT, 255)],
    "tile_face_top": [(TOP, 255)],
    # A slope from the near bottom edge to the far top edge.
    "tile_face_ramp": [([corner(0, 0, 0), corner(1, 0, 0), corner(1, 1, 1),
                         corner(0, 1, 1)], 255)],
}


def scaled(points):
    return [(x * SCALE, y * SCALE) for x, y in points]


def dashed(draw, p, q):
    length = ((q[0] - p[0]) ** 2 + (q[1] - p[1]) ** 2) ** 0.5
    # A whole number of dashes, one on each end so corners stay closed.
    n = max(1, round((length + GAP) / (DASH + GAP)))
    dash = (length - (n - 1) * GAP) / n
    for i in range(n):
        ends = [i * (dash + GAP) / length, (i * (dash + GAP) + dash) / length]
        draw.line(scaled([(p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t)
                          for t in ends]),
                  fill=(255, 255, 255, 255), width=STROKE * SCALE)


def icon(faces):
    size = (SIZE * SCALE, SIZE * SCALE)
    image = Image.new("RGBA", size, (255, 255, 255, 0))
    for points, alpha in faces:
        layer = Image.new("RGBA", size, (255, 255, 255, 0))
        ImageDraw.Draw(layer).polygon(scaled(points),
                                      fill=(255, 255, 255, alpha))
        image = Image.alpha_composite(image, layer)
    draw = ImageDraw.Draw(image)
    corners = [(x, y, z) for x in (0, 1) for y in (0, 1) for z in (0, 1)]
    for i, a in enumerate(corners):
        for b in corners[i + 1:]:
            if sum(u != v for u, v in zip(a, b)) == 1:
                dashed(draw, corner(*a), corner(*b))
    return image.resize((SIZE, SIZE), Image.LANCZOS)


def main():
    for name, faces in ICONS.items():
        icon(faces).save(ICON_DIR / f"{name}.png")


if __name__ == "__main__":
    main()
