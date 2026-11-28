"""UI atlas: 9-slice panels, buttons, hearts, icons, cursor and the title
logo (spec/25_genie_app_and_demos DESIGN.md 5.4). UI art is flat (flat
normals, zero depth) and meant for emissive materials."""

from pixelkit import Canvas, atlas_dir, clear_dir, frame_name, write_atlas_meta
import items

ATLAS = "ui"


def panel(w, h, ramp="ui", fill=0.15, border=0.55, corner=3):
    c = Canvas(w, h)
    c.box(0, 0, w, h, ramp, border, bevel=corner, height=2, emit=True)
    c.rect(corner, corner, w - corner, h - corner, ramp, fill, emit=True)
    c.rect(corner, corner, w - corner, corner + 1, ramp, fill + 0.15, emit=True)
    return c


def button(state):
    shade = {"normal": 0.35, "hover": 0.5, "pressed": 0.22}[state]
    c = panel(48, 16, "blue", fill=shade, border=0.7 if state != "pressed" else 0.5, corner=2)
    return c


def cursor(frame):
    c = Canvas(16, 16)
    c.polygon([(1, 1), (1, 13), (4, 10), (7, 15), (9, 14), (6, 9), (11, 9)], "ui", 0.95 if frame == 0 else 0.7,
              bulge=False, emit=True)
    return c


def logo():
    """'GENIE' in chunky block letters over a glowing lamp swirl."""
    glyphs = {
        "G": ["01110", "10000", "10011", "10001", "01110"],
        "E": ["11111", "10000", "11110", "10000", "11111"],
        "N": ["10001", "11001", "10101", "10011", "10001"],
        "I": ["11111", "00100", "00100", "00100", "11111"],
    }
    cell = 6
    word = "GENIE"
    w = len(word) * 6 * cell + 16
    c = Canvas(w, 5 * cell + 24)
    c.dome(w / 2, c.h / 2, w / 2 - 2, c.h / 2 - 2, "purple", 0.25, emit=True)
    for i, ch in enumerate(word):
        for row, bits in enumerate(glyphs[ch]):
            for col, b in enumerate(bits):
                if b == "1":
                    x = 8 + i * 6 * cell + col * cell
                    y = 12 + row * cell
                    c.box(x, y, x + cell, y + cell, "gold", 0.75, bevel=1.5, height=2, emit=True)
    return c


def build():
    out = atlas_dir(ATLAS)
    clear_dir(out)

    def save(c, name):
        c.emit[c.ramp >= 0] = True
        c.save(out, name, outline=True, depth_mode="flat", depth_budget=0)

    save(panel(48, 48), "panel")
    save(panel(96, 48, "wood", fill=0.6, border=0.35, corner=4), "dialog")
    save(panel(48, 48, "steel", fill=0.2, border=0.6), "minimap-frame")
    for state in ("normal", "hover", "pressed"):
        save(button(state), f"button-{state}")
    for name, fn in (("heart", lambda: items.heart(1.0)), ("heart-half", lambda: items.heart(0.5)),
                     ("heart-empty", lambda: items.heart(0.0))):
        save(fn(), f"ui-{name}")
    for name in ("sword", "shield", "bomb", "key", "coin"):
        save(getattr(items, name)() if name != "coin" else items.coin(0), f"icon-{name}")
    save(items.gem("crystal"), "icon-gem")
    for f in (0, 1):
        save(cursor(f), frame_name("cursor", "blink", f + 1))
    save(cursor(0), "cursor")
    save(logo(), "logo")
    write_atlas_meta(ATLAS, page_size=1024)
