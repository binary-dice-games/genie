#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Draws the art the kit does not have: the controls for touch screens
(docs/ART_GUIDE.md section 7) and the dot of the particles.

    python tools/make_art.py          writes assets/textures/touch/ and effects/

All of it is drawn here from scratch, in the colors of the kit.
Needs Pillow.
"""

import os

from PIL import Image

NIGHT = "#211f30"


def rgb(color):
    return tuple(bytes.fromhex(color[1:])) + (255,)


# ── Controls for touch screens: round, the game shows through ────────────────

def disc(size, rings, inside):
    """Rings from the edge inwards, as (width, color, opacity); then the inside."""
    image = Image.new("RGBA", (size, size))
    middle = (size - 1) / 2
    for y in range(size):
        for x in range(size):
            depth = size / 2 - ((x - middle) ** 2 + (y - middle) ** 2) ** 0.5
            if depth < 0:
                continue
            color, opacity = inside
            for width, ring, alpha in rings:
                if depth < width:
                    color, opacity = ring, alpha
                    break
                depth -= width
            image.putpixel((x, y), rgb(color)[:3] + (opacity,))
    return image


def arrow_up():
    """The picture on the jump button, 17 x 17 and white like the kit's icons."""
    image = Image.new("RGBA", (17, 17))
    for y in range(3, 14):
        half = y - 3 if y < 9 else 2
        for x in range(8 - half, 9 + half):
            image.putpixel((x, y), rgb("#ffffff"))
    return image


TOUCH = {
    "base": disc(84, [(2, NIGHT, 150), (2, "#ffffff", 170), (2, NIGHT, 110)], (NIGHT, 70)),
    "knob": disc(38, [(2, NIGHT, 200), (2, "#ffffff", 230)], ("#afbbc3", 190)),
    "button": disc(64, [(2, NIGHT, 150), (2, "#ffffff", 170)], (NIGHT, 90)),
    "button-pressed": disc(64, [(2, NIGHT, 200), (2, "#ffffff", 230)], ("#2facda", 190)),
    "icon-jump": arrow_up(),
}


def main():
    textures = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "assets", "textures")
    # The dot of the particles: white, each particle has its own color.
    dots = os.path.join(textures, "effects")
    os.makedirs(dots, exist_ok=True)
    Image.new("RGBA", (4, 4), "#ffffff").save(os.path.join(dots, "dot_color.png"))
    touch = os.path.join(textures, "touch")
    os.makedirs(touch, exist_ok=True)
    for name, image in TOUCH.items():
        image.save(os.path.join(touch, name + "_color.png"))


if __name__ == "__main__":
    main()
