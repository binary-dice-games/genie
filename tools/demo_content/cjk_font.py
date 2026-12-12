"""Subset Noto Sans CJK JP to the demo's Japanese text
(spec/44_game_ui DESIGN.md sections 7.6 and 14).

Writes projects/demo/assets/fonts/NotoSansJP-Demo.ttf (TrueType outlines,
which stb_truetype reads) with its .meta and the font's SIL Open Font
License, and assets/i18n/ja.fonts, which swaps the demo's pixel font for it
while Japanese is active. Keeps ASCII, kana, CJK punctuation and fullwidth
forms, plus every character of the ja*.lang sources: rerun after adding
Japanese text with new kanji.

    python3 tools/demo_content/cjk_font.py [NotoSansCJK-Regular.ttc] [OFL.txt]

The .ttc comes with the fonts-noto-cjk package
(/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc); the license is
in that package's copyright file. Needs fontTools.
"""
import glob
import os
import sys

from fontTools import subset
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTCollection, newTable

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
ASSETS = os.path.join(REPO, "projects", "demo", "assets")
OUT = os.path.join(ASSETS, "fonts", "NotoSansJP-Demo.ttf")
PIXEL_FONT = "fonts/GenieSpritePx.ttf"
DEFAULT_TTC = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"
BLOCKS = [(0x20, 0x7E), (0x3000, 0x303F), (0x3040, 0x309F), (0x30A0, 0x30FF), (0xFF00, 0xFFEF)]


def wanted_codepoints():
    cps = set()
    for lo, hi in BLOCKS:
        cps.update(range(lo, hi + 1))
    for path in sorted(glob.glob(os.path.join(ASSETS, "i18n", "**", "ja*.lang"), recursive=True)):
        with open(path, encoding="utf-8") as f:
            cps.update(ord(ch) for ch in f.read() if ord(ch) >= 0x20)
    return cps


def jp_face(ttc_path):
    """The "Noto Sans CJK JP" face of the collection."""
    for font in TTCollection(ttc_path).fonts:
        if font["name"].getDebugName(1) == "Noto Sans CJK JP":
            return font
    raise SystemExit(f"{ttc_path} has no Noto Sans CJK JP face")


def to_truetype(font):
    """Converts CFF outlines to quadratic glyf outlines."""
    glyph_set = font.getGlyphSet()
    glyf = newTable("glyf")
    glyf.glyphOrder = font.getGlyphOrder()
    glyf.glyphs = {}
    for name in glyf.glyphOrder:
        pen = TTGlyphPen(glyph_set)
        glyph_set[name].draw(Cu2QuPen(pen, max_err=1.0, reverse_direction=True))
        glyf.glyphs[name] = pen.glyph()
    font["glyf"] = glyf
    font["loca"] = newTable("loca")
    del font["CFF "]
    if "VORG" in font:
        del font["VORG"]
    maxp = font["maxp"]
    maxp.tableVersion = 0x00010000
    for attr in ("maxZones", "maxTwilightPoints", "maxStorage", "maxFunctionDefs", "maxInstructionDefs",
                 "maxStackElements", "maxSizeOfInstructions", "maxComponentElements"):
        setattr(maxp, attr, 0)
    maxp.maxZones = 1
    font["head"].indexToLocFormat = 0
    font["head"].glyphDataFormat = 0
    font["post"].formatType = 3.0
    font.sfntVersion = "\x00\x01\x00\x00"


def main():
    ttc = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_TTC
    font = jp_face(ttc)
    copyright_line = font["name"].getDebugName(0)
    options = subset.Options()
    options.layout_features = ["*"]
    options.name_IDs = ["*"]
    options.notdef_outline = True
    options.hinting = False
    sub = subset.Subsetter(options)
    sub.populate(unicodes=sorted(wanted_codepoints()))
    sub.subset(font)
    to_truetype(font)
    font.save(OUT)
    with open(os.path.join(ASSETS, "fonts", "NotoSansJP-Demo.meta"), "w") as f:
        f.write('{"toolchain": "font", "sources": [{"role": "font", "path": "NotoSansJP-Demo.ttf"}]}\n')
    if len(sys.argv) > 2:
        with open(sys.argv[2], encoding="utf-8") as src, \
                open(os.path.join(ASSETS, "fonts", "NotoSansJP-Demo-OFL.txt"), "w", encoding="utf-8") as dst:
            dst.write(copyright_line + "\n\n" + src.read())
    with open(os.path.join(ASSETS, "i18n", "ja.fonts"), "w", encoding="utf-8") as f:
        f.write("# While Japanese is active, the pixel font's text uses the CJK font (cjk_font.py).\n")
        f.write(f"{PIXEL_FONT} = fonts/NotoSansJP-Demo.ttf\n")
    print(f"{OUT}: {len(font.getGlyphOrder())} glyphs, {os.path.getsize(OUT)} bytes")


if __name__ == "__main__":
    main()
