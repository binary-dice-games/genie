#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Make genie's application icon from docs/images/genie_logo.png.

Cuts out the genie-and-lamp mark (the wordmark is unreadable at icon sizes),
makes the white background transparent and writes:
  resources/embedded/app/genie_icon.png  the window icon, embedded at build time
  app/genie.ico                          the Windows executable's icon
Both are committed, so a normal build needs neither this script nor Pillow.

Usage: tools/icons/make_app_icon.py
"""
import pathlib

from PIL import Image

ROOT = pathlib.Path(__file__).resolve().parents[2]
LOGO = ROOT / "docs" / "images" / "genie_logo.png"
PNG = ROOT / "resources" / "embedded" / "app" / "genie_icon.png"
ICO = ROOT / "app" / "genie.ico"

MARK_BOX = (945, 35, 1375, 600)  # the genie and the lamp in the logo
WHITE_AT = 242   # darkest channel at or above this: background
OPAQUE_AT = 200  # darkest channel at or below this: artwork
MIN_PIXELS = 5000  # smaller blobs are the sparkles around the genie


def cut_out(mark):
    """White to transparent, keeping only the large connected shapes."""
    width, height = mark.size
    pixels = mark.load()
    for y in range(height):
        for x in range(width):
            r, g, b, _ = pixels[x, y]
            alpha = (WHITE_AT - min(r, g, b)) / (WHITE_AT - OPAQUE_AT)
            pixels[x, y] = (r, g, b, round(255 * max(0.0, min(1.0, alpha))))

    seen = set()
    for start in ((x, y) for y in range(height) for x in range(width)):
        if start in seen or pixels[start][3] == 0:
            continue
        seen.add(start)
        blob = [start]
        for x, y in blob:  # grows while iterating: breadth first
            for n in ((x - 1, y), (x + 1, y), (x, y - 1), (x, y + 1)):
                if (0 <= n[0] < width and 0 <= n[1] < height
                        and n not in seen and pixels[n][3] > 0):
                    seen.add(n)
                    blob.append(n)
        if len(blob) < MIN_PIXELS:
            for p in blob:
                pixels[p] = pixels[p][:3] + (0,)
    return mark


def main():
    mark = cut_out(Image.open(LOGO).convert("RGBA").crop(MARK_BOX))
    mark = mark.crop(mark.getchannel("A").getbbox())
    side = max(mark.size)
    square = Image.new("RGBA", (side, side), (0, 0, 0, 0))
    square.paste(mark, ((side - mark.width) // 2, (side - mark.height) // 2))
    icon = square.resize((256, 256), Image.LANCZOS)
    PNG.parent.mkdir(parents=True, exist_ok=True)
    icon.save(PNG)
    icon.save(ICO, sizes=[(s, s) for s in (16, 24, 32, 48, 64, 128, 256)])


if __name__ == "__main__":
    main()
