"""Game UI menu demo (spec/44_game_ui DESIGN.md section 14): a title screen
(Play, Options, Credits, Quit), an Options window with tabs (audio volumes,
video, language / UI scale / player name, all bound to player settings), a
scrolling credits panel, a confirmation dialog and a HUD. Everything is
data: panels, actions and bindings, no UI scripts. Text is $$KEYs from
assets/i18n (en, es, fr, ja). Overwrites scenes/ui.scene."""
import genie_scene as gs
from bison import Dynamic
from genie_scene import K

FONT = "fonts/GenieSpritePx.ttf"
ATLAS = "textures/ui.atlas"
TEXT = [1.0, 0.95, 0.8, 1.0]
DIM_TEXT = [0.75, 0.8, 0.95, 1.0]
GOLD = [1.0, 0.86, 0.4, 1.0]
RECTS = {}  # id(object) -> its UiRectComponent, for set_rect()


# ── Building blocks ──────────────────────────────────────────────────────────

def actions(*entries):
    """A UiAction list: each entry a dict of the action's fields."""
    lst = Dynamic()
    for i, fields in enumerate(entries):
        e = Dynamic()
        for k, v in fields.items():
            e[k] = v
        lst[i] = e
    return lst


def node(b, name, parent, amin=(0.5, 0.5), amax=(0.5, 0.5), omin=(0, 0), omax=(0, 0), **rect):
    """An object with a UiRectComponent (anchors, offsets and ``rect``
    fields such as pivot or size_mode_y)."""
    o = b.obj(name, parent=parent, depth=0.05)
    fields = {"anchor_min": list(amin), "anchor_max": list(amax), "offset_min": list(omin),
              "offset_max": list(omax)}
    fields.update(rect)
    RECTS[id(o)] = b.component(o, "UiRectComponent", **fields)
    return o


def fill(b, name, parent, l=0, t=0, r=0, bt=0, **rect):
    """A node stretched over its parent, inset by l/t/r/bt."""
    return node(b, name, parent, (0, 0), (1, 1), (l, t), (-r, -bt), **rect)


def sprite(b, o, image, sliced=True, color=None):
    """A MeshComponent on ``o`` showing ui atlas ``image``, tinted ``color``
    (a mesh draws only with an image: tint ``solid`` for a plain quad)."""
    fields = {"emissive": 1.0}
    if sliced:
        fields["draw_mode"] = K("Sliced")
    if color:
        fields["color"] = color
    m = b.component(o, "MeshComponent", **fields)
    b.call(m, "set_image", name=f"{ATLAS}#{image}")
    return m


def text(b, o, string, size=10.0, align="Center", color=TEXT, **fields):
    t = b.component(o, "TextComponent", text=string, font_size=float(size), align=K(align),
                    vertical_align=K("Middle"), color=color, **fields)
    b.call(t, "set_font_name", name=FONT)
    return t


def label(b, parent, string, size=10.0, align="Center", inset=0, color=TEXT, name="Label"):
    o = fill(b, name, parent, inset, 0, inset, 0)
    text(b, o, string, size, align, color)
    return o


def button(b, parent, name, string, on_click, w=150, h=20):
    """A sprite-swap button with a label (its rect is sized by a parent
    layout, or ``w`` x ``h``)."""
    o = node(b, name, parent, omin=(-w / 2, -h / 2), omax=(w / 2, h / 2))
    sprite(b, o, "button-normal")
    b.component(o, "UiButtonComponent", transition=K("SpriteSwap"), hover_image=f"{ATLAS}#button-hover",
                pressed_image=f"{ATLAS}#button-pressed", selected_image=f"{ATLAS}#button-hover",
                on_click=on_click)
    label(b, o, string)
    return o


def vstack(b, name, parent, amin, amax, omin, omax, spacing=4.0, padding=0.0, **rect):
    """A node whose vertical layout stacks its children at full width."""
    o = node(b, name, parent, amin, amax, omin, omax, **rect)
    b.component(o, "UiLayoutComponent", layout=K("Vertical"), padding=[padding] * 4, spacing=[0.0, spacing],
                control_child_width=True, expand_width=True)
    return o


def row(b, parent, name, caption, h=22):
    """An options row: a caption on the left half; returns the right half's
    holder for the control."""
    r = node(b, name, parent, omin=(0, 0), omax=(0, h))
    label(b, r, caption, align="Left", name="Caption")
    holder = node(b, "Control", r, (0.45, 0), (1, 1), (0, 2), (0, -2))
    return holder


def panel(b, name, canvas, default_focus="", modal=False, hide_below=True, open_on_start=False,
          close_on_back=True, transition="Fade"):
    p = fill(b, name, canvas)
    b.component(p, "UiPanelComponent", open_on_start=open_on_start, modal=modal, hide_below=hide_below,
                close_on_back=close_on_back, default_focus=default_focus, transition=K(transition),
                transition_time=0.12)
    return p


def window(b, parent, w, h, heading):
    """A centred dialog-skinned window with a heading."""
    win = node(b, "Window", parent, omin=(-w / 2, -h / 2), omax=(w / 2, h / 2))
    sprite(b, win, "dialog")
    head = node(b, "Heading", win, (0, 0), (1, 0), (10, 6), (-10, 26))
    text(b, head, heading, 20.0, color=GOLD)
    return win


def slider(b, parent, binding, lo=0.0, hi=1.0, fmt="percent"):
    s = fill(b, "Slider", parent, 0, 0, 34, 0)
    track = node(b, "Track", s, (0, 0.5), (1, 0.5), (0, -3), (0, 3))
    sprite(b, track, "slider-track")
    f = node(b, "Fill", track, (0, 0), (0.5, 1))
    sprite(b, f, "slider-fill")
    handle = node(b, "Handle", s, omin=(-5, -7), omax=(5, 7))
    sprite(b, handle, "slider-handle", sliced=False)
    value = node(b, "Value", parent, (1, 0), (1, 1), (-30, 0), (0, 0))
    text(b, value, "", 10.0, align="Right", color=DIM_TEXT)
    b.component(s, "UiSliderComponent", transition=K("ColorTint"), target="Handle", fill="Track/Fill",
                handle="Handle", min=float(lo), max=float(hi), value=float(lo), step=0.05,
                value_label="../Value", value_format=fmt, value_binding="{{" + binding + "}}")
    return s


def checkbox(b, parent, binding):
    c = node(b, "Toggle", parent, (0, 0.5), (0, 0.5), (0, -8), (16, 8))
    sprite(b, c, "checkbox-off")
    check = fill(b, "Check", c)
    sprite(b, check, "checkbox-on")
    b.component(c, "UiToggleComponent", transition=K("ColorTint"), checkmark="Check",
                is_on_binding="{{" + binding + "}}")
    return c


def selector(b, parent, source, binding):
    s = fill(b, "Selector", parent)
    sprite(b, s, "field")
    for name, image, amin, amax, omin, omax in (("Prev", "arrow-left", (0, 0.5), (0, 0.5), (2, -6), (14, 6)),
                                                ("Next", "arrow-right", (1, 0.5), (1, 0.5), (-14, -6), (-2, 6))):
        a = node(b, name, s, amin, amax, omin, omax)
        sprite(b, a, image, sliced=False)
        b.component(a, "UiButtonComponent", transition=K("ColorTint"), nav_mode=K("None"))
    label(b, s, "", inset=16)
    b.component(s, "UiSelectorComponent", transition=K("ColorTint"), options_source=K(source), prev_button="Prev",
                next_button="Next", label="Label", value_binding="{{" + binding + "}}")
    return s


def dropdown(b, parent, source, binding):
    d = fill(b, "Dropdown", parent)
    sprite(b, d, "field")
    cap = fill(b, "Label", d, 6, 0, 16, 0)
    text(b, cap, "", 10.0, align="Left")
    arrow = node(b, "Arrow", d, (1, 0.5), (1, 0.5), (-14, -6), (-2, 6))
    sprite(b, arrow, "arrow-down", sliced=False)
    lst = node(b, "List", d, (0, 1), (1, 1), (0, 2), (0, 84))
    sprite(b, lst, "panel")
    b.component(lst, "UiMaskComponent", padding=[3.0, 3.0, 3.0, 3.0])
    b.component(lst, "UiScrollViewComponent", movement=K("Clamped"), horizontal=False)
    b.set(lst, visible=False)
    content = node(b, "Content", lst, (0, 0), (1, 0), (0, 0), (0, 0), pivot=[0.5, 0.0], size_mode_y=K("Content"))
    b.component(content, "UiLayoutComponent", layout=K("Vertical"), padding=[3.0] * 4, spacing=[0.0, 1.0],
                control_child_width=True, expand_width=True)
    item = node(b, "Item", content, omin=(0, 0), omax=(0, 14))
    sprite(b, item, "button-normal")
    mark = node(b, "Checkmark", item, (0, 0), (0, 1), (0, 0), (3, 0))
    sprite(b, mark, "slider-fill")
    il = fill(b, "Label", item, 6, 0, 4, 0)
    text(b, il, "", 10.0, align="Left")
    b.component(item, "UiToggleComponent", transition=K("ColorTint"), checkmark="Checkmark", label="Label")
    b.component(d, "UiDropdownComponent", transition=K("ColorTint"), options_source=K(source), label="Label",
                template="List", value_binding="{{" + binding + "}}")
    return d


def text_input(b, parent, binding, hint):
    t = fill(b, "NameInput", parent)
    sprite(b, t, "field")
    lbl = fill(b, "Text", t, 5, 0, 5, 0)
    text(b, lbl, "", 10.0, align="Left")
    b.component(t, "UiTextInputComponent", transition=K("ColorTint"), label="Text", placeholder=hint,
                max_length=16, text_binding="{{" + binding + "}}")
    return t


def prompt(b, parent, name, action, caption, x):
    """An input prompt glyph (keyboard or gamepad, the last device used)
    with a caption to its right, at ``x`` from the parent's left."""
    p = node(b, name, parent, (0, 0.5), (0, 0.5), (x, -8), (x + 20, 8))
    sprite(b, p, "keyboard-enter", sliced=False)
    b.component(p, "UiInputPromptComponent", action=action, glyphs=ATLAS)
    c = node(b, name + "Caption", parent, (0, 0.5), (0, 0.5), (x + 24, -8), (x + 120, 8))
    text(b, c, caption, 10.0, align="Left", color=DIM_TEXT)


# ── Panels ───────────────────────────────────────────────────────────────────

def title_panel(b, canvas):
    p = panel(b, "Title", canvas, default_focus="Menu/Play", open_on_start=True, close_on_back=False)
    logo = node(b, "Logo", p, (0.5, 0), (0.5, 0), (-98, 30), (98, 84))
    sprite(b, logo, "logo", sliced=False)
    sub = node(b, "Subtitle", p, (0.5, 0), (0.5, 0), (-200, 88), (200, 104))
    text(b, sub, "$$UI_TITLE", 10.0, color=DIM_TEXT)
    menu = vstack(b, "Menu", p, (0.5, 0.5), (0.5, 0.5), (-80, -30), (80, -30), padding=6.0, pivot=[0.5, 0.0],
                  size_mode_y=K("Content"))
    sprite(b, menu, "panel")
    for name, key, target in (("Play", "$$UI_PLAY", "HUD"), ("Options", "$$UI_OPTIONS", "Options"),
                              ("Credits", "$$UI_CREDITS", "Credits"), ("Quit", "$$UI_QUIT", "Confirm")):
        button(b, menu, name, key, actions({"kind": "OpenPanel", "target": "../../../" + target}))
    hints = node(b, "Hints", p, (0, 1), (1, 1), (16, -26), (-16, -6))
    prompt(b, hints, "Select", "UI/ui_submit", "$$UI_SELECT", 0)
    prompt(b, hints, "Back", "UI/ui_cancel", "$$UI_BACK", 130)


def options_panel(b, canvas):
    p = panel(b, "Options", canvas, default_focus="Window/Tabs/Bar/Audio")
    win = window(b, p, 360, 240, "$$UI_OPTIONS")
    tabs = node(b, "Tabs", win, (0, 0), (1, 1), (10, 30), (-10, -34))
    b.component(tabs, "UiToggleGroupComponent", pages=True)
    bar = node(b, "Bar", tabs, (0, 0), (1, 0), (0, 0), (0, 18))
    b.component(bar, "UiLayoutComponent", layout=K("Horizontal"), spacing=[3.0, 0.0], control_child_height=True,
                expand_width=True)
    pages = fill(b, "Pages", tabs, 0, 22, 0, 0)
    page = {}
    for i, (name, key) in enumerate((("Audio", "$$UI_AUDIO"), ("Video", "$$UI_VIDEO"), ("Game", "$$UI_GAME"))):
        tab = node(b, name, bar, omin=(0, 0), omax=(90, 18), flexible=[1.0, 0.0])
        sprite(b, tab, "tab-normal")
        active = fill(b, "Active", tab)
        sprite(b, active, "tab-active")
        label(b, tab, key)
        b.component(tab, "UiToggleComponent", transition=K("ColorTint"), group="../..", checkmark="Active",
                    page="../../Pages/" + name, label="Label", is_on=i == 0)
        page[name] = vstack(b, name, pages, (0, 0), (1, 1), (4, 4), (-4, -4), spacing=4.0)
    audio = page["Audio"]
    for name, key, setting in (("Master", "$$UI_MASTER", "audio.master_volume"),
                               ("Music", "$$UI_MUSIC", "audio.music_volume"),
                               ("Sfx", "$$UI_SFX", "audio.sfx_volume")):
        slider(b, row(b, audio, name, key), "settings:" + setting)
    video = page["Video"]
    checkbox(b, row(b, video, "Fullscreen", "$$UI_FULLSCREEN"), "settings:video.fullscreen")
    dropdown(b, row(b, video, "Resolution", "$$UI_RESOLUTION"), "Resolutions", "settings:video.resolution")
    game = page["Game"]
    selector(b, row(b, game, "Language", "$$UI_LANGUAGE"), "Languages", "settings:locale.language")
    slider(b, row(b, game, "TextSize", "$$UI_TEXT_SIZE"), "settings:ui.text_scale", 0.75, 1.5, "{0}x")
    text_input(b, row(b, game, "Name", "$$UI_NAME"), "settings:player.name", "$$UI_NAME_HINT")
    back = button(b, win, "Back", "$$UI_BACK", actions({"kind": "ClosePanel"}), w=100)
    set_rect(b, back, (0.5, 1), (0.5, 1), (-50, -28), (50, -8))


def credits_panel(b, canvas):
    p = panel(b, "Credits", canvas, default_focus="Window/Back")
    win = window(b, p, 300, 240, "$$UI_CREDITS")
    view = node(b, "View", win, (0, 0), (1, 1), (10, 30), (-10, -34))
    sprite(b, view, "panel")
    b.component(view, "UiMaskComponent", padding=[3.0, 3.0, 3.0, 3.0])
    b.component(view, "UiScrollViewComponent", horizontal=False, vertical_scrollbar="Scrollbar")
    content = node(b, "Content", view, (0, 0), (1, 0), (0, 0), (-10, 0), pivot=[0.5, 0.0], size_mode_y=K("Content"))
    b.component(content, "UiLayoutComponent", layout=K("Vertical"), padding=[6.0] * 4, spacing=[0.0, 2.0],
                control_child_width=True, expand_width=True)
    lines = [("$$UI_CREDITS_ENGINE", GOLD), ("genie", TEXT), ("", TEXT), ("$$UI_CREDITS_ART", GOLD),
             ("tools/demo_content", TEXT), ("", TEXT), ("$$UI_CREDITS_FONTS", GOLD), ("GenieSpritePx", TEXT),
             ("Noto Sans CJK (SIL OFL 1.1)", TEXT), ("", TEXT), ("$$UI_CREDITS_LIBRARIES", GOLD),
             ("SDL3, Dear ImGui, Box2D", TEXT), ("PocketPy, stb, miniz", TEXT), ("", TEXT),
             ("$$UI_CREDITS_THANKS", GOLD), ("$$UI_CREDITS_PLAYER", TEXT)]
    for i, (s, color) in enumerate(lines):
        line = node(b, f"Line{i}", content, omin=(0, 0), omax=(0, 13))
        text(b, line, s, 10.0, color=color)
    bar = node(b, "Scrollbar", view, (1, 0), (1, 1), (-8, 0), (0, 0))
    sprite(b, bar, "scroll-track")
    handle = fill(b, "Handle", bar, 1, 0, 1, 0)
    sprite(b, handle, "scroll-thumb")
    b.component(bar, "UiScrollbarComponent", transition=K("ColorTint"), target="Handle", handle="Handle",
                direction=K("BottomToTop"), value=1.0)
    back = button(b, win, "Back", "$$UI_BACK", actions({"kind": "ClosePanel"}), w=100)
    set_rect(b, back, (0.5, 1), (0.5, 1), (-50, -28), (50, -8))


def confirm_panel(b, canvas):
    p = panel(b, "Confirm", canvas, default_focus="Window/No", modal=True, hide_below=False)
    sprite(b, p, "solid", sliced=False, color=[0.0, 0.0, 0.05, 0.6])
    win = window(b, p, 240, 100, "$$UI_QUIT")
    msg = node(b, "Message", win, (0, 0), (1, 0), (10, 30), (-10, 52))
    text(b, msg, "$$UI_LEAVE_DEMO", 10.0)
    for name, key, acts, x in (("Yes", "$$UI_YES", actions({"kind": "LoadScene", "scene": "scenes/hub.scene"}), -100),
                               ("No", "$$UI_NO", actions({"kind": "ClosePanel"}), 10)):
        btn = button(b, win, name, key, acts, w=90)
        set_rect(b, btn, (0.5, 1), (0.5, 1), (x, -28), (x + 90, -8))


def hud_panel(b, canvas):
    p = panel(b, "HUD", canvas, transition="SlideDown")
    top = node(b, "TopBar", p, (0, 0), (1, 0), (8, 8), (-8, 30))
    sprite(b, top, "panel")
    heart = node(b, "Heart", top, (0, 0.5), (0, 0.5), (6, -7), (20, 7))
    sprite(b, heart, "ui-heart", sliced=False)
    health = node(b, "Health", top, (0, 0.5), (0, 0.5), (24, -4), (144, 4))
    sprite(b, health, "slider-track")
    trail = fill(b, "Trail", health)
    sprite(b, trail, "slider-fill", color=[1.0, 0.35, 0.3, 1.0])
    hfill = fill(b, "Fill", health)
    sprite(b, hfill, "slider-fill")
    b.component(health, "UiProgressBarComponent", fill="Fill", delayed_fill="Trail", value=0.7)
    coin = node(b, "Coin", top, (0.5, 0.5), (0.5, 0.5), (-50, -7), (-36, 7))
    sprite(b, coin, "icon-coin", sliced=False)
    coins = node(b, "Coins", top, (0.5, 0.5), (0.5, 0.5), (-32, -8), (60, 8))
    text(b, coins, "$$UI_COINS", 10.0, align="Left", text_args="3", plural_count=3)
    score = node(b, "Score", top, (1, 0.5), (1, 0.5), (-150, -8), (-8, 8))
    text(b, score, "$$UI_SCORE", 10.0, align="Right", text_args="12500")
    hints = node(b, "Hints", p, (0, 1), (1, 1), (16, -26), (-16, -6))
    prompt(b, hints, "Menu", "UI/ui_cancel", "$$UI_MENU", 0)


# ── Scene ────────────────────────────────────────────────────────────────────

def set_rect(b, obj, amin, amax, omin, omax):
    """Moves ``obj``'s rect (made by node())."""
    rc = RECTS[id(obj)]
    b.set(rc, anchor_min=list(amin), anchor_max=list(amax), offset_min=list(omin), offset_max=list(omax))


def build(b: gs.SceneBuilder) -> None:
    # A small world behind the menu.
    b.layer("Ground")
    b.layer("World", sort_mode="YSort")
    b.camera(size=180.0)
    for i, x in enumerate((-512, 0, 512)):
        b.image(f"Meadow{i}", "terrain", "chunk-meadow", x, 0, depth=gs.DEPTH_GROUND, layer="Ground")
    for name, img, x, y in (("Oak", "oak", -250, -40), ("Pine", "pine", 270, 60), ("Bush", "bush", -180, 130)):
        b.image(name, "environment", img, x, y)
    b.anim("Hero", "characters", "hero", "idle-down", 0, 90, frame_rate=6)
    b.light("Ambient", 0, 0, kind="Ambient", color=(0.7, 0.75, 0.9), intensity=0.65)
    b.light("Sun", 0, 0, kind="Directional", color=(1.0, 0.95, 0.85), intensity=0.55, elevation=55, rotation=-0.6)

    ui = b.layer("UI", sort_mode="Index")
    b.set(ui, screen_space=True)
    canvas = b.obj("Canvas", layer="UI", depth=0.05)
    b.component(canvas, "UiCanvasComponent", reference_resolution=[640.0, 360.0], match=0.5)
    title_panel(b, canvas)
    options_panel(b, canvas)
    credits_panel(b, canvas)
    confirm_panel(b, canvas)
    hud_panel(b, canvas)


if __name__ == "__main__":
    gs.build("ui", build)
