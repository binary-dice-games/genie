"""GenieSpritePx: the demo pack's pixel font (spec/26_genie_app_and_demos
DESIGN.md 5.4), built to TrueType from the glyph grids below with fontTools.

Glyphs are 5 px wide on a 7 px cap height, with 2 rows of descender for
g j p q y and a 1 px gap; every lit pixel becomes one square contour.
Original glyph designs, released with the repository.
"""

import os
import unicodedata

from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen

from pixelkit import ASSETS

PX = 100            # font units per pixel
ADVANCE = 6         # pixels per character cell (5 + 1 gap)
CAP = 7             # cap height in pixels
DESC = 2            # descender rows

# Rows top to bottom, '#' lit. 7 rows (cap height) plus up to 2 descender rows.
G = {
    " ": [".....", ".....", ".....", ".....", ".....", ".....", "....."],
    "!": ["..#..", "..#..", "..#..", "..#..", "..#..", ".....", "..#.."],
    '"': [".#.#.", ".#.#.", ".....", ".....", ".....", ".....", "....."],
    "#": [".#.#.", "#####", ".#.#.", ".#.#.", "#####", ".#.#.", "....."],
    "$": ["..#..", ".####", "#.#..", ".###.", "..#.#", "####.", "..#.."],
    "%": ["##..#", "##.#.", "..#..", "..#..", ".#...", "#..##", "...##"],
    "&": [".##..", "#..#.", ".##..", "#.#.#", "#..#.", "#..#.", ".##.#"],
    "'": ["..#..", "..#..", ".....", ".....", ".....", ".....", "....."],
    "(": ["...#.", "..#..", ".#...", ".#...", ".#...", "..#..", "...#."],
    ")": [".#...", "..#..", "...#.", "...#.", "...#.", "..#..", ".#..."],
    "*": [".....", "#.#.#", ".###.", "#####", ".###.", "#.#.#", "....."],
    "+": [".....", "..#..", "..#..", "#####", "..#..", "..#..", "....."],
    ",": [".....", ".....", ".....", ".....", ".....", "..#..", "..#..", ".#..."],
    "-": [".....", ".....", ".....", "#####", ".....", ".....", "....."],
    ".": [".....", ".....", ".....", ".....", ".....", ".....", "..#.."],
    "/": ["....#", "...#.", "...#.", "..#..", ".#...", ".#...", "#...."],
    "0": [".###.", "#...#", "#..##", "#.#.#", "##..#", "#...#", ".###."],
    "1": ["..#..", ".##..", "..#..", "..#..", "..#..", "..#..", ".###."],
    "2": [".###.", "#...#", "....#", "...#.", "..#..", ".#...", "#####"],
    "3": ["####.", "....#", "....#", ".###.", "....#", "....#", "####."],
    "4": ["...#.", "..##.", ".#.#.", "#..#.", "#####", "...#.", "...#."],
    "5": ["#####", "#....", "####.", "....#", "....#", "#...#", ".###."],
    "6": [".###.", "#....", "#....", "####.", "#...#", "#...#", ".###."],
    "7": ["#####", "....#", "...#.", "..#..", ".#...", ".#...", ".#..."],
    "8": [".###.", "#...#", "#...#", ".###.", "#...#", "#...#", ".###."],
    "9": [".###.", "#...#", "#...#", ".####", "....#", "....#", ".###."],
    ":": [".....", "..#..", ".....", ".....", ".....", "..#..", "....."],
    ";": [".....", "..#..", ".....", ".....", ".....", "..#..", "..#..", ".#..."],
    "<": ["....#", "...#.", "..#..", ".#...", "..#..", "...#.", "....#"],
    "=": [".....", ".....", "#####", ".....", "#####", ".....", "....."],
    ">": ["#....", ".#...", "..#..", "...#.", "..#..", ".#...", "#...."],
    "?": [".###.", "#...#", "....#", "...#.", "..#..", ".....", "..#.."],
    "@": [".###.", "#...#", "#.###", "#.#.#", "#.###", "#....", ".###."],
    "A": [".###.", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"],
    "B": ["####.", "#...#", "#...#", "####.", "#...#", "#...#", "####."],
    "C": [".###.", "#...#", "#....", "#....", "#....", "#...#", ".###."],
    "D": ["###..", "#..#.", "#...#", "#...#", "#...#", "#..#.", "###.."],
    "E": ["#####", "#....", "#....", "####.", "#....", "#....", "#####"],
    "F": ["#####", "#....", "#....", "####.", "#....", "#....", "#...."],
    "G": [".###.", "#...#", "#....", "#.###", "#...#", "#...#", ".####"],
    "H": ["#...#", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"],
    "I": [".###.", "..#..", "..#..", "..#..", "..#..", "..#..", ".###."],
    "J": ["..###", "...#.", "...#.", "...#.", "...#.", "#..#.", ".##.."],
    "K": ["#...#", "#..#.", "#.#..", "##...", "#.#..", "#..#.", "#...#"],
    "L": ["#....", "#....", "#....", "#....", "#....", "#....", "#####"],
    "M": ["#...#", "##.##", "#.#.#", "#.#.#", "#...#", "#...#", "#...#"],
    "N": ["#...#", "##..#", "#.#.#", "#..##", "#...#", "#...#", "#...#"],
    "O": [".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."],
    "P": ["####.", "#...#", "#...#", "####.", "#....", "#....", "#...."],
    "Q": [".###.", "#...#", "#...#", "#...#", "#.#.#", "#..#.", ".##.#"],
    "R": ["####.", "#...#", "#...#", "####.", "#.#..", "#..#.", "#...#"],
    "S": [".####", "#....", "#....", ".###.", "....#", "....#", "####."],
    "T": ["#####", "..#..", "..#..", "..#..", "..#..", "..#..", "..#.."],
    "U": ["#...#", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."],
    "V": ["#...#", "#...#", "#...#", "#...#", ".#.#.", ".#.#.", "..#.."],
    "W": ["#...#", "#...#", "#...#", "#.#.#", "#.#.#", "##.##", "#...#"],
    "X": ["#...#", "#...#", ".#.#.", "..#..", ".#.#.", "#...#", "#...#"],
    "Y": ["#...#", "#...#", ".#.#.", "..#..", "..#..", "..#..", "..#.."],
    "Z": ["#####", "....#", "...#.", "..#..", ".#...", "#....", "#####"],
    "[": [".###.", ".#...", ".#...", ".#...", ".#...", ".#...", ".###."],
    "\\": ["#....", ".#...", ".#...", "..#..", "...#.", "...#.", "....#"],
    "]": [".###.", "...#.", "...#.", "...#.", "...#.", "...#.", ".###."],
    "^": ["..#..", ".#.#.", "#...#", ".....", ".....", ".....", "....."],
    "_": [".....", ".....", ".....", ".....", ".....", ".....", "#####"],
    "`": [".#...", "..#..", ".....", ".....", ".....", ".....", "....."],
    "a": [".....", ".....", ".###.", "....#", ".####", "#...#", ".####"],
    "b": ["#....", "#....", "####.", "#...#", "#...#", "#...#", "####."],
    "c": [".....", ".....", ".####", "#....", "#....", "#....", ".####"],
    "d": ["....#", "....#", ".####", "#...#", "#...#", "#...#", ".####"],
    "e": [".....", ".....", ".###.", "#...#", "#####", "#....", ".####"],
    "f": ["..##.", ".#...", "####.", ".#...", ".#...", ".#...", ".#..."],
    "g": [".....", ".....", ".####", "#...#", "#...#", ".####", "....#", "....#", ".###."],
    "h": ["#....", "#....", "####.", "#...#", "#...#", "#...#", "#...#"],
    "i": ["..#..", ".....", ".##..", "..#..", "..#..", "..#..", ".###."],
    "j": ["...#.", ".....", "..##.", "...#.", "...#.", "...#.", "...#.", "#..#.", ".##.."],
    "k": ["#....", "#....", "#..#.", "#.#..", "##...", "#.#..", "#..#."],
    "l": [".##..", "..#..", "..#..", "..#..", "..#..", "..#..", ".###."],
    "m": [".....", ".....", "##.#.", "#.#.#", "#.#.#", "#.#.#", "#...#"],
    "n": [".....", ".....", "####.", "#...#", "#...#", "#...#", "#...#"],
    "o": [".....", ".....", ".###.", "#...#", "#...#", "#...#", ".###."],
    "p": [".....", ".....", "####.", "#...#", "#...#", "####.", "#....", "#....", "#...."],
    "q": [".....", ".....", ".####", "#...#", "#...#", ".####", "....#", "....#", "....#"],
    "r": [".....", ".....", "#.##.", "##..#", "#....", "#....", "#...."],
    "s": [".....", ".....", ".####", "#....", ".###.", "....#", "####."],
    "t": [".#...", ".#...", "####.", ".#...", ".#...", ".#...", "..##."],
    "u": [".....", ".....", "#...#", "#...#", "#...#", "#...#", ".####"],
    "v": [".....", ".....", "#...#", "#...#", ".#.#.", ".#.#.", "..#.."],
    "w": [".....", ".....", "#...#", "#.#.#", "#.#.#", "#.#.#", ".#.#."],
    "x": [".....", ".....", "#...#", ".#.#.", "..#..", ".#.#.", "#...#"],
    "y": [".....", ".....", "#...#", "#...#", "#...#", ".####", "....#", "....#", ".###."],
    "z": [".....", ".....", "#####", "...#.", "..#..", ".#...", "#####"],
    "{": ["...##", "..#..", "..#..", ".#...", "..#..", "..#..", "...##"],
    "|": ["..#..", "..#..", "..#..", "..#..", "..#..", "..#..", "..#.."],
    "}": ["##...", "..#..", "..#..", "...#.", "..#..", "..#..", "##..."],
    "~": [".....", ".....", ".#...", "#.#.#", "...#.", ".....", "....."],
}


# ── Accented letters ─────────────────────────────────────────────────────────
#
# Composed from a base glyph and marks, for the demo's es/fr strings and the
# letters pseudo-localization (qps) substitutes. Marks above take rows 0-1 of
# a lower-case x-height letter (its i/j dot cleared); a capital is squashed
# to 6 rows and its mark drawn in rows -1..0 (inside the ascent).

ABOVE = {
    "acute": ["...#.", "..#.."], "grave": [".#...", "..#.."], "circumflex": ["..#..", ".#.#."],
    "tilde": [".##.#", "#..#."], "diaeresis": [".....", ".#.#."], "dot": [".....", "..#.."],
    "macron": [".....", ".###."], "caron": [".#.#.", "..#.."], "breve": ["#...#", ".###."],
    "ring": [".###.", ".#.#."], "double_acute": ["..#.#", ".#.#."], "macron_acute": ["...#.", ".###."],
}
BELOW = {"cedilla": ["..#..", ".##.."], "circumflex_below": ["..#..", ".#.#."]}
SLASH = ["....#", "...#.", "..#..", ".#...", "#...."]

# code point -> (base, ops); ops: ("above", mark), ("below", mark),
# ("or", row, pattern) ORs a row in, ("slash",) crosses the body.
_C = {}


def _add(chars, base, *ops):
    """Compose each of @p chars from @p base (None: its NFD base letter)."""
    for ch in chars:
        _C[ord(ch)] = (base or unicodedata.normalize("NFD", ch)[0], ops)


for _mark, _chars in {
        "grave": "àèìòùÀÈÌÒÙ", "acute": "áéíóúýÁÉÍÓÚÝśźŚŹḿḾ", "circumflex": "âêîôûÂÊÎÔÛĵĴẑẐ",
        "tilde": "ãñõÃÑÕṽṼ", "diaeresis": "äëïöüÿÄËÏÖÜŸ", "ring": "åÅ", "macron": "āēīōūĀĒĪŌŪ",
        "breve": "ăŭĂŬ", "dot": "ȧżėẇẋẏȦŻĖẆẊẎ", "caron": "čšžřČŠŽŘ", "double_acute": "őűŐŰ",
        "macron_acute": "ḗḖ"}.items():
    _add(_chars, None, ("above", _mark))
_add("çÇşŞķĶ", None, ("below", "cedilla"))
_add("ḓḒ", None, ("below", "circumflex_below"))
_add("ø", "o", ("slash",))
_add("Ø", "O", ("slash",))
_add("ǿ", "o", ("slash",), ("above", "acute"))
_add("Ǿ", "O", ("slash",), ("above", "acute"))
# Strokes, middle dots and hooks (pseudo-localization).
_add("ħ", "h", ("or", 1, "###.."))
_add("Ħ", "H", ("or", 1, "#####"))
_add("ƀ", "b", ("or", 1, "###.."))
_add("Ɓ", "B", ("or", 0, "#...."))
_add("ŧ", "t", ("or", 4, "###.."))
_add("Ŧ", "T", ("or", 3, ".###."))
_add("ŀ", "l", ("or", 4, "....#"))
_add("Ŀ", "L", ("or", 3, "...#."))
_add("ƈ", "c", ("or", 1, "....#"))
_add("Ƈ", "C", ("or", 0, "....#"))
_add("ɠ", "g", ("or", 1, "....#"))
_add("Ɠ", "G", ("or", 0, "....#"))
_add("ƥ", "p", ("or", 1, "##..."))
_add("Ƥ", "P", ("or", 0, "#...."))
_add("ƞ", "n", ("or", 7, "....#"), ("or", 8, "....#"))
_add("Ƞ", "N", ("or", 7, "....#"))
_add("ɋ", "q", ("or", 8, "...##"))
_add("Ɋ", "Q", ("or", 7, "....#"))
_add("ƒ", "f", ("or", 7, ".#..."), ("or", 8, "#...."))
_add("Ƒ", "F", ("or", 7, "#...."))


def _rows_of(ch):
    """{row: pattern} of an ASCII glyph (row 0 = top of the cap height)."""
    return {r: row for r, row in enumerate(G[ch])}


def _or(a, b):
    return "".join("#" if x == "#" or y == "#" else "." for x, y in zip(a.ljust(5, "."), b.ljust(5, ".")))


def _squash(rows):
    """Moves a capital into rows 1..6, dropping a row equal to a neighbour
    (else row 1), to make room for a mark above."""
    body = [rows.pop(r) for r in range(CAP)]
    drop = next((i for i in (1, 5, 2, 4, 3) if body[i] in (body[i - 1], body[i + 1])), 1)
    del body[drop]
    for i, row in enumerate(body):
        rows[i + 1] = _or(rows.get(i + 1, "....."), row)


def _compose(base, ops):
    rows = _rows_of(base)
    capital = base.isupper()
    for op in ops:
        if op[0] == "above":
            if capital:
                _squash(rows)
            elif base in "ij":
                rows[0] = "....."  # the mark replaces the dot
            top = -1 if capital else 0
            for i, row in enumerate(ABOVE[op[1]]):
                rows[top + i] = _or(rows.get(top + i, "....."), row)
        elif op[0] == "below":
            for i, row in enumerate(BELOW[op[1]]):
                rows[CAP + i] = _or(rows.get(CAP + i, "....."), row)
        elif op[0] == "or":
            rows[op[1]] = _or(rows.get(op[1], "....."), op[2])
        elif op[0] == "slash":
            slash = ["....#"] + SLASH + ["#...."] if capital else SLASH
            top = 0 if capital else 2
            for i, row in enumerate(slash):
                rows[top + i] = _or(rows.get(top + i, "....."), row)
    return rows


def _inverted(ch, mirror):
    rows = list(reversed(G[ch]))
    if mirror:
        rows = [row[::-1] for row in rows]
    return {r: row for r, row in enumerate(rows)}


EXTRA = {cp: _compose(base, ops) for cp, (base, ops) in sorted(_C.items())}
EXTRA[ord("¡")] = _inverted("!", False)
EXTRA[ord("¿")] = _inverted("?", True)
EXTRA[ord("«")] = {1: ".....", 2: "..#.#", 3: ".#.#.", 4: "#.#..", 5: ".#.#.", 6: "..#.#"}
EXTRA[ord("»")] = {2: "#.#..", 3: ".#.#.", 4: "..#.#", 5: ".#.#.", 6: "#.#.."}
EXTRA[ord("°")] = {0: ".##..", 1: "#..#.", 2: ".##.."}


def _glyph(rows):
    """A glyph from its rows: a list (row 0 first) or {row: pattern}, rows
    -1 (above the cap height) to 8 (the last descender row)."""
    pen = TTGlyphPen(None)
    items = rows.items() if isinstance(rows, dict) else enumerate(rows)
    for r, row in items:
        # Row 0 is the top of the cap height; the baseline is under row 6.
        y0 = (CAP - 1 - r) * PX
        for col, ch in enumerate(row):
            if ch == "#":
                x0 = col * PX
                pen.moveTo((x0, y0))
                pen.lineTo((x0, y0 + PX))
                pen.lineTo((x0 + PX, y0 + PX))
                pen.lineTo((x0 + PX, y0))
                pen.closePath()
    return pen.glyph()


def build(out_dir: str = None) -> str:
    out_dir = out_dir or os.path.join(ASSETS, "fonts")
    cps = [ord(ch) for ch in G] + sorted(EXTRA)
    names = [".notdef"] + [f"uni{cp:04X}" for cp in cps]
    fb = FontBuilder(unitsPerEm=1000, isTTF=True)
    fb.setupGlyphOrder(names)
    fb.setupCharacterMap({cp: f"uni{cp:04X}" for cp in cps})
    glyphs = {".notdef": _glyph(["#####", "#...#", "#...#", "#...#", "#...#", "#...#", "#####"])}
    glyphs.update({f"uni{ord(ch):04X}": _glyph(rows) for ch, rows in G.items()})
    glyphs.update({f"uni{cp:04X}": _glyph(rows) for cp, rows in EXTRA.items()})
    fb.setupGlyf(glyphs)
    fb.setupHorizontalMetrics({n: (ADVANCE * PX, 0) for n in names})
    fb.setupHorizontalHeader(ascent=(CAP + 1) * PX, descent=-(DESC + 1) * PX)
    fb.setupNameTable({"familyName": "GenieSpritePx", "styleName": "Regular",
                       "copyright": "Original pixel font of the genie demo pack (MIT)"})
    fb.setupOS2(sTypoAscender=(CAP + 1) * PX, sTypoDescender=-(DESC + 1) * PX, usWinAscent=(CAP + 1) * PX,
                usWinDescent=(DESC + 1) * PX)
    fb.setupPost()
    fb.setupHead(created=0, modified=0)  # fixed timestamps: deterministic bytes
    os.makedirs(out_dir, exist_ok=True)
    path = os.path.join(out_dir, "GenieSpritePx.ttf")
    fb.save(path)
    with open(os.path.join(out_dir, "GenieSpritePx.meta"), "w") as f:
        f.write('{"toolchain": "font", "sources": [{"role": "font", "path": "GenieSpritePx.ttf"}]}\n')
    print(f"[font] {path}")
    return path
