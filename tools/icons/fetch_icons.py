#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Regenerate genie's editor icons from Google Material Symbols.

Reads resources/embedded/icons/icons.json (genie file stem -> Material
Symbols name), downloads each symbol's Outlined 48px SVG, recolors it white
and rasterizes it to a 64x64 transparent PNG -- the same style as wish's own
built-in icons (extern/wish/resources/README.md), so wish tints both alike.

Run by hand when the set changes (needs network + `pip install cairosvg`, or `pymupdf`);
the PNGs are committed, so a normal build needs neither.

Usage: tools/icons/fetch_icons.py [--only name ...]
"""
import argparse
import json
import pathlib
import sys
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[2]
ICON_DIR = ROOT / "resources" / "embedded" / "icons"
URL = ("https://fonts.gstatic.com/s/i/short-term/release/"
       "materialsymbolsoutlined/{name}/default/48px.svg")
SIZE = 64


def fetch_svg(symbol: str) -> str:
    with urllib.request.urlopen(URL.format(name=symbol), timeout=30) as r:
        return r.read().decode("utf-8")


def to_white(svg: str) -> str:
    # The source SVG has no fill (black default); force white on the root.
    return svg.replace("<svg ", '<svg fill="#FFFFFF" ', 1)


def rasterize(svg: str, out: pathlib.Path) -> None:
    """SVG -> 64x64 transparent PNG: cairosvg, else PyMuPDF (no cairo DLL)."""
    try:
        import cairosvg
        cairosvg.svg2png(bytestring=svg.encode(), write_to=str(out),
                         output_width=SIZE, output_height=SIZE)
    except OSError:
        import fitz  # pip install pymupdf
        page = fitz.open(stream=svg.encode(), filetype="svg")[0]
        zoom = SIZE / page.rect.width
        page.get_pixmap(matrix=fitz.Matrix(zoom, zoom), alpha=True).save(str(out))


def main() -> int:

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--only", nargs="*", help="only these file stems")
    args = parser.parse_args()
    mapping = json.loads((ICON_DIR / "icons.json").read_text())
    for stem, symbol in sorted(mapping.items()):
        if args.only and stem not in args.only:
            continue
        svg = to_white(fetch_svg(symbol))
        out = ICON_DIR / f"{stem}.png"
        rasterize(svg, out)
        print(f"{stem}.png <- {symbol}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
