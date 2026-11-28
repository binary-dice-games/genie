"""Review helper: tile every ``*_color*.png`` of an atlas source directory
into one magnified contact sheet (not part of the asset pack)."""

import argparse
import math
import os

from PIL import Image

from pixelkit import atlas_dir


def sheet(atlas: str, out: str, scale: int = 2, channel: str = "color", max_width: int = 1600) -> None:
    d = atlas_dir(atlas)
    files = sorted(f for f in os.listdir(d) if f"_{channel}" in f and f.endswith(".png"))
    imgs = [Image.open(os.path.join(d, f)).convert("RGBA") for f in files]
    if not imgs:
        raise SystemExit(f"no images in {d}")
    cell_w = max(i.width for i in imgs) + 4
    cell_h = max(i.height for i in imgs) + 4
    cols = max(1, (max_width // scale) // cell_w)
    rows = math.ceil(len(imgs) / cols)
    bg = (40, 44, 52, 255) if channel == "color" else (0, 0, 0, 255)
    canvas = Image.new("RGBA", (cols * cell_w, rows * cell_h), bg)
    for n, img in enumerate(imgs):
        canvas.alpha_composite(img, ((n % cols) * cell_w + 2, (n // cols) * cell_h + 2))
    canvas.resize((canvas.width * scale, canvas.height * scale), Image.NEAREST).save(out)
    print(f"{out}: {len(imgs)} images")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("atlas")
    ap.add_argument("out")
    ap.add_argument("--scale", type=int, default=2)
    ap.add_argument("--channel", default="color")
    ap.add_argument("--filter", default="")
    a = ap.parse_args()
    sheet(a.atlas, a.out, a.scale, a.channel)
