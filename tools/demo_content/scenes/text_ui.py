"""Text & UI demo: pixel and vector fonts at several sizes, wrapping,
rotation, a typewriter dialog, a 9-slice panel and a HUD with hearts and
counters. Overwrites scenes/text_ui.scene."""
import genie_scene as gs

PX = "fonts/GenieSpritePx.ttf"


def build(b: gs.SceneBuilder) -> None:
    cam = gs.demo_frame(b, "Text & UI", "Text is a TextComponent; panels and icons are emissive sprites   "
                        "Esc: hub", music="audio/music/title.wav")
    for i, x in enumerate((-512, 0, 512)):
        b.image(f"Ground{i}", "terrain", "chunk-village", x, 0, depth=gs.DEPTH_GROUND, layer="Ground")
    # HUD: hearts, gems, coins.
    for i, img in enumerate(["ui-heart", "ui-heart", "ui-heart-half", "ui-heart-empty"]):
        b.image(f"Heart{i}", "ui", img, 200 + i * 18, -146, w=16, h=16, emissive=1.0, depth=gs.DEPTH_HUD,
                parent=cam)
    b.image("GemIcon", "ui", "icon-gem", 200, -124, w=16, h=16, emissive=1.0, depth=gs.DEPTH_HUD, parent=cam)
    b.text("Gems", "x 12", 212, -132, w=60, h=14, font=PX, size=10, parent=cam)
    b.image("CoinIcon", "ui", "icon-coin", 270, -124, w=16, h=16, emissive=1.0, depth=gs.DEPTH_HUD, parent=cam)
    b.text("Coins", "x 340", 282, -132, w=60, h=14, font=PX, size=10, parent=cam)
    # Fonts and sizes.
    b.image("Board", "ui", "panel", -150, -20, w=300, h=180, emissive=0.95, depth=0.3)
    b.text("Px10", "GenieSpritePx 10: pixel-perfect", -290, -100, w=280, h=14, font=PX, size=10)
    b.text("Px20", "Pixel 20", -290, -84, w=280, h=24, font=PX, size=20, color=(1.0, 0.85, 0.4, 1.0))
    b.text("Karla", "Karla (vector), 16 units", -290, -56, w=280, h=20, font="fonts/Karla.ttf", size=16,
           color=(0.7, 1.0, 0.8, 1.0))
    b.text("Mono", "Cousine mono: 0123456789 {}[]", -290, -34, w=280, h=18, font="fonts/Cousine.ttf", size=12,
           color=(0.8, 0.85, 1.0, 1.0))
    b.text("Wrap", "Wrapping: this paragraph is longer than its box, so it wraps onto several lines at the box "
           "width, and newlines\nbreak it too.", -290, -10, w=270, h=60, font=PX, size=10,
           color=(1.0, 1.0, 1.0, 1.0))
    spin = b.text("Spin", "Rotating text!", 110, -60, w=140, h=20, font=PX, size=10, color=(1.0, 0.6, 0.6, 1.0))
    b.script(spin, ("scripts/demos/text_demo.py", {}, "Spin"))
    # Dialog box with a typewriter line.
    b.image("DialogBox", "ui", "dialog", 0, 112, w=580, h=70, emissive=0.95, depth=gs.DEPTH_HUD + 0.01, parent=cam)
    t = b.text("DialogLine", "", -270, 88, w=540, h=50, font=PX, size=10, parent=cam)
    b.script(t, ("scripts/demos/text_demo.py", {}, "Typewriter"))
    b.anim("Sage", "characters", "sage", "talk", 180, 40, frame_rate=4)
    for i, state in enumerate(["button-normal", "button-hover", "button-pressed"]):
        b.image(f"Button{i}", "ui", state, 120 + i * 60, 0, w=48, h=16, emissive=1.0, depth=0.3)


if __name__ == "__main__":
    gs.build("text_ui", build)
