"""UI atlas: 9-slice panels, buttons, hearts, icons, cursor and the title
logo (spec/26_genie_app_and_demos DESIGN.md 5.4), plus the game UI skin
(checkbox, slider, tabs, text field, scrollbar, arrows) and input prompt
glyphs named <family>-<control> (spec/44_game_ui DESIGN.md 6.12). UI art is
flat (flat normals) and meant for emissive materials."""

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


# 3 x 5 pixel letters for key caps and gamepad buttons.
GLYPHS = {
    "A": ["010", "101", "111", "101", "101"], "B": ["110", "101", "110", "101", "110"],
    "C": ["011", "100", "100", "100", "011"], "E": ["111", "100", "110", "100", "111"],
    "L": ["100", "100", "100", "100", "111"], "N": ["101", "111", "111", "111", "101"],
    "Q": ["010", "101", "101", "011", "001"], "R": ["110", "101", "110", "101", "101"],
    "S": ["011", "100", "010", "001", "110"], "T": ["111", "010", "010", "010", "010"],
    "X": ["101", "101", "010", "101", "101"], "Y": ["101", "101", "010", "010", "010"],
    "1": ["010", "110", "010", "010", "111"], "2": ["110", "001", "010", "100", "111"],
    "O": ["010", "101", "101", "101", "010"], "P": ["110", "101", "110", "100", "100"],
}


def letters(c, text, x, y, ramp="ui", shade=0.95):
    """Draws ``text`` in GLYPHS with its top-left at (x, y)."""
    for i, ch in enumerate(text):
        for row, bits in enumerate(GLYPHS[ch]):
            for col, b in enumerate(bits):
                if b == "1":
                    c.pixel(x + i * 4 + col, y + row, ramp, shade, emit=True)


def key_cap(text, ramp="steel"):
    """A keyboard key with ``text``: 16 high, wide enough for the label."""
    w = max(16, len(text) * 4 + 7)
    c = Canvas(w, 16)
    c.box(0, 0, w, 15, ramp, 0.7, bevel=2, height=2, emit=True)
    c.rect(2, 2, w - 2, 12, ramp, 0.35, emit=True)
    letters(c, text, (w - (len(text) * 4 - 1)) // 2, 5)
    return c


def pad_button(text, ramp):
    """A round gamepad face button (or a shoulder pill when ``text`` is
    two letters) with ``text``."""
    w = 16 if len(text) == 1 else 20
    c = Canvas(w, 16)
    if len(text) == 1:
        c.dome(8, 8, 7.5, 7.5, ramp, 0.55, emit=True)
    else:
        c.capsule(3, 8, w - 3, 8, 6, ramp, 0.55, emit=True)
    letters(c, text, (w - (len(text) * 4 - 1)) // 2, 6)
    return c


def checkbox(on):
    c = panel(16, 16, "steel", fill=0.25, border=0.65, corner=2)
    if on:
        c.line(4, 8, 7, 11, "gold", 0.85, width=2, emit=True)
        c.line(7, 11, 12, 4, "gold", 0.85, width=2, emit=True)
    return c


def arrow(direction):
    c = Canvas(12, 12)
    pts = {"left": [(9, 1), (9, 11), (2, 6)], "right": [(3, 1), (3, 11), (10, 6)],
           "down": [(1, 3), (11, 3), (6, 10)]}[direction]
    c.polygon(pts, "gold", 0.8, bulge=False, emit=True)
    return c


def skin(save):
    """The game UI skin used by scenes/ui.scene."""
    save(checkbox(False), "checkbox-off")
    save(checkbox(True), "checkbox-on")
    save(panel(32, 8, "steel", fill=0.15, border=0.45, corner=2), "slider-track")
    save(panel(32, 8, "gold", fill=0.6, border=0.8, corner=2), "slider-fill")
    handle = Canvas(12, 16)
    handle.box(0, 0, 12, 16, "gold", 0.75, bevel=2, height=2, emit=True)
    save(handle, "slider-handle")
    save(panel(40, 16, "blue", fill=0.22, border=0.45, corner=2), "tab-normal")
    save(panel(40, 16, "blue", fill=0.45, border=0.8, corner=2), "tab-active")
    save(panel(48, 16, "steel", fill=0.08, border=0.5, corner=2), "field")
    save(panel(8, 32, "steel", fill=0.12, border=0.4, corner=2), "scroll-track")
    save(panel(8, 16, "steel", fill=0.55, border=0.8, corner=2), "scroll-thumb")
    for d in ("left", "right", "down"):
        save(arrow(d), f"arrow-{d}")
    # A flat opaque square for tinted quads (backdrops, dims).
    solid = Canvas(4, 4)
    solid.box(0, 0, 4, 4, "steel", 1.0, bevel=0.0, height=0.0)
    save(solid, "solid")
    # Prompt glyphs for the built-in UI map's controls.
    for control, label in (("enter", "ENT"), ("escape", "ESC"), ("space", "SPC"), ("q", "Q"), ("e", "E"),
                           ("tab", "TAB")):
        save(key_cap(label), f"keyboard-{control}")
    faces = {
        "xbox": {"button_south": ("A", "grass"), "button_east": ("B", "red")},
        "playstation": {"button_south": ("X", "blue"), "button_east": ("O", "red")},
        "nintendo": {"button_south": ("B", "gold"), "button_east": ("A", "red")},
        "generic": {"button_south": ("1", "steel"), "button_east": ("2", "steel")},
    }
    for family, buttons in faces.items():
        for control, (label, ramp) in buttons.items():
            save(pad_button(label, ramp), f"{family}-{control}")
        shoulders = ("L1", "R1") if family == "playstation" else ("LB", "RB")
        save(pad_button(shoulders[0], "steel"), f"{family}-left_shoulder")
        save(pad_button(shoulders[1], "steel"), f"{family}-right_shoulder")


# Nine-slice borders (spec/44_game_ui DESIGN.md 3.3).
BORDERS = {
    "panel": [6, 6, 6, 6], "dialog": [6, 6, 6, 6], "button-normal": [4, 4, 4, 4], "button-hover": [4, 4, 4, 4],
    "button-pressed": [4, 4, 4, 4], "minimap-frame": [6, 6, 6, 6], "checkbox-off": [3, 3, 3, 3],
    "checkbox-on": [3, 3, 3, 3], "slider-track": [3, 3, 3, 3], "slider-fill": [3, 3, 3, 3],
    "tab-normal": [3, 3, 3, 3], "tab-active": [3, 3, 3, 3], "field": [3, 3, 3, 3], "scroll-track": [3, 3, 3, 3],
    "scroll-thumb": [3, 3, 3, 3],
}


def build():
    out = atlas_dir(ATLAS)
    clear_dir(out)

    def save(c, name):
        c.emit[c.ramp >= 0] = True
        c.save(out, name, outline=True)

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
    skin(save)
    write_atlas_meta(ATLAS, page_size=1024, borders=BORDERS, mipmaps=0)
