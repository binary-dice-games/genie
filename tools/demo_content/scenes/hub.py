"""Bootstrap the demo hub (spec/26_genie_app_and_demos DESIGN.md 6.2): the
title, a menu of every demo (keyboard, gamepad, mouse), title music.

Overwrites projects/demo/assets/scenes/hub.scene -- see genie_scene.py.
"""
import genie_scene as gs

ENTRIES = ["Sprites & depth", "Lighting", "Particles", "Animation", "Physics", "Triggers", "Audio", "Input",
           "Navigation", "Scripting", "Prefabs", "Camera", "Text & UI", "Video"]


def build(b: gs.SceneBuilder) -> None:
    b.layer("Ground")
    b.layer("World")
    cam = b.camera(size=180.0)
    for i, x in enumerate((-512, 0, 512)):
        b.image(f"Meadow{i}", "terrain", "chunk-meadow", x, 0, depth=gs.DEPTH_GROUND, layer="Ground")
    # Scenery around the menu.
    for name, img, x, y in (("Oak", "oak", -250, -40), ("OakB", "oak-b", 262, -30), ("Pine", "pine", -290, 90),
                            ("Pine2", "pine", 300, 110), ("Bush", "bush", -200, 140), ("Bush2", "bush-berries", 220, 150)):
        b.image(name, "environment", img, x, y, depth=gs.world_depth(y))
    b.anim("Hero", "characters", "hero", "idle-down", -200, 60, depth=gs.world_depth(60), frame_rate=6)
    b.anim("Sage", "characters", "sage", "talk", 200, 60, depth=gs.world_depth(60), frame_rate=4)
    for i, x in enumerate((-110, 110)):
        b.image(f"Torch{i}", "environment", "torch", x, 150, depth=gs.world_depth(150))
        b.anim(f"Flame{i}", "environment", "flame", "burn", x, 118, depth=gs.world_depth(150) - 0.01,
               frame_rate=10, emissive=1.0)
        b.light(f"TorchLight{i}", x, 110, depth=50, color=(1.0, 0.7, 0.35), intensity=1.2, range=160)
    b.light("Ambient", 0, 0, kind="Ambient", color=(0.7, 0.75, 0.9), intensity=0.65)
    b.light("Sun", 0, 0, kind="Directional", color=(1.0, 0.95, 0.85), intensity=0.55, elevation=55, rotation=-0.6)

    # HUD: logo and menu, children of the camera (always on screen).
    b.image("Logo", "ui", "logo", 0, -140, emissive=1.0, depth=gs.DEPTH_HUD, parent=cam)
    b.image("MenuPanel", "ui", "panel", 0, 16, w=200, h=236, emissive=1.0, depth=gs.DEPTH_HUD + 0.01, parent=cam)
    menu = b.obj("Menu", 0, 0, gs.DEPTH_HUD, parent=cam)
    b.script(menu, "scripts/common/menu.py")
    for i, label in enumerate(ENTRIES):
        y = -92 + i * 16
        item = b.image(f"ItemBack{i}", "ui", "button-normal", 0, y, w=180, h=14, emissive=0.85,
                       depth=gs.DEPTH_HUD + 0.005, parent=cam)
        b.script(item, ("scripts/common/menu_item.py", {"index": i}))
        b.text(f"Item{i}", "  " + label, -84, y - 6, w=170, h=12, font="fonts/GenieSpritePx.ttf", size=10,
               color=(0.75, 0.78, 0.9, 1.0), parent=cam)
    b.text("Hint", "Up/Down or mouse: choose    Enter/click: open    Esc: quit",
           -310, 158, w=620, h=14, font="fonts/GenieSpritePx.ttf", size=10, color=(0.85, 0.9, 1.0, 1.0),
           parent=cam)


if __name__ == "__main__":
    gs.build("hub", build)
