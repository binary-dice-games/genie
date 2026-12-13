#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Draw the icons of the built-in game UI widgets (the editor's Create > UI).

genie's own drawings in the style of the rest of the set: white outlines on a
transparent 64x64 background. Writes resources/embedded/icons/ui_*.png; the
PNGs are committed, so a normal build needs neither this script nor Pillow.

Usage: tools/icons/draw_ui_icons.py
"""
import pathlib

from PIL import Image, ImageDraw

ICON_DIR = (pathlib.Path(__file__).resolve().parents[2]
            / "resources" / "embedded" / "icons")
SIZE = 64
SCALE = 8  # supersampling factor, for antialiased edges
WHITE = (255, 255, 255, 255)
CLEAR = (255, 255, 255, 0)
STROKE = 5


class Pen:
    """Drawing primitives in 64x64 icon coordinates."""

    def __init__(self):
        self.image = Image.new("RGBA", (SIZE * SCALE, SIZE * SCALE), CLEAR)
        self.draw = ImageDraw.Draw(self.image)

    def box(self, x0, y0, x1, y1, r=4, fill=False, width=STROKE):
        self.draw.rounded_rectangle(
            [x0 * SCALE, y0 * SCALE, x1 * SCALE, y1 * SCALE], radius=r * SCALE,
            fill=WHITE if fill else None, outline=WHITE, width=width * SCALE)

    def circle(self, cx, cy, r, fill=False, color=WHITE, width=STROKE):
        self.draw.ellipse(
            [(cx - r) * SCALE, (cy - r) * SCALE, (cx + r) * SCALE,
             (cy + r) * SCALE],
            fill=color if fill else None, outline=color, width=width * SCALE)

    def line(self, *points, width=STROKE):
        scaled = [(x * SCALE, y * SCALE) for x, y in points]
        self.draw.line(scaled, fill=WHITE, width=width * SCALE, joint="curve")
        for x, y in (points[0], points[-1]):  # round caps
            self.circle(x, y, width / 2, fill=True, width=1)

    def polygon(self, *points):
        self.draw.polygon([(x * SCALE, y * SCALE) for x, y in points],
                          fill=WHITE)


def canvas(p):
    for x, dx in ((8, 1), (56, -1)):
        for y, dy in ((10, 1), (54, -1)):
            p.line((x + 10 * dx, y), (x, y), (x, y + 10 * dy))
    p.box(22, 24, 42, 40, r=2)


def panel(p):
    p.box(8, 10, 56, 54)
    p.line((10, 22), (54, 22))


def button(p):
    p.box(6, 18, 58, 46, r=8)
    p.line((20, 32), (44, 32))


def toggle(p):
    p.box(12, 12, 52, 52, r=6)
    p.line((21, 33), (29, 41), (44, 24))


def switch(p):
    p.box(6, 18, 58, 46, r=14)
    p.circle(44, 32, 8, fill=True)


def radio_group(p):
    for cy in (19, 45):
        p.circle(17, cy, 9, width=4)
        p.line((34, cy), (54, cy))
    p.circle(17, 19, 4, fill=True, width=1)


def tabs(p):
    p.box(8, 24, 56, 54)
    p.box(8, 10, 28, 28, r=3, fill=True)
    p.box(32, 12, 52, 28, r=3, width=4)


def selector(p):
    p.line((18, 20), (7, 32), (18, 44))
    p.line((46, 20), (57, 32), (46, 44))
    p.line((27, 32), (37, 32))


def dropdown(p):
    p.box(6, 16, 58, 48)
    p.polygon((36, 28), (50, 28), (43, 37))
    p.line((15, 32), (27, 32))


def slider(p):
    p.line((8, 32), (56, 32))
    p.circle(38, 32, 9, fill=True)


def scrollbar(p):
    p.box(23, 6, 41, 58, r=9, width=4)
    p.box(28, 13, 36, 33, r=4, fill=True, width=1)


def scroll_view(p):
    p.box(8, 10, 56, 54)
    for y in (22, 32, 42):
        p.line((17, y), (34, y))
    p.line((46, 20), (46, 32))


def scroll_view_horizontal(p):
    p.box(8, 10, 56, 54)
    for x in (19, 32, 45):
        p.line((x, 21), (x, 33))
    p.line((18, 44), (34, 44))


def progress_bar(p):
    p.box(6, 22, 58, 42, r=10)
    p.box(13, 28, 36, 36, r=4, fill=True, width=1)


def text_input(p):
    p.box(6, 16, 58, 48)
    p.line((18, 25), (18, 39), width=4)
    for y in (24, 40):
        p.line((14, y), (22, y), width=3)


def input_prompt(p):
    p.circle(32, 32, 24)
    p.line((23, 43), (32, 21), (41, 43))
    p.line((27, 36), (37, 36), width=4)


def tooltip(p):
    p.box(8, 10, 56, 42)
    p.polygon((24, 40), (40, 40), (32, 54))
    p.line((19, 26), (45, 26))


def modal_dialog(p):
    p.box(8, 10, 56, 54)
    p.line((10, 22), (54, 22))
    p.box(16, 36, 30, 45, r=2, width=3)
    p.box(35, 36, 49, 45, r=2, fill=True, width=3)


ICONS = [canvas, panel, button, toggle, switch, radio_group, tabs, selector,
         dropdown, slider, scrollbar, scroll_view, scroll_view_horizontal,
         progress_bar, text_input, input_prompt, tooltip, modal_dialog]


def main():
    for draw in ICONS:
        pen = Pen()
        draw(pen)
        out = ICON_DIR / f"ui_{draw.__name__}.png"
        pen.image.resize((SIZE, SIZE), Image.LANCZOS).save(out)
        print(out.name)


if __name__ == "__main__":
    main()
