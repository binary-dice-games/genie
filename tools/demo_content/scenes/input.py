"""Input demo: live values of every action of the active map, gestures,
and switching action maps (T). Overwrites scenes/input.scene."""
import genie_scene as gs


def build(b: gs.SceneBuilder) -> None:
    cam = gs.demo_frame(b, "Input", "Keyboard, mouse, gamepad and touch all drive the same actions   "
                        "T: switch map   H: help   Esc: hub", music="audio/music/village.wav")
    for i, x in enumerate((-512, 0, 512)):
        b.image(f"Ground{i}", "terrain", "chunk-meadow", x, 0, depth=gs.DEPTH_GROUND, layer="Ground")
    b.image("Panel", "ui", "dialog", -170, 0, w=290, h=230, emissive=0.9, depth=gs.DEPTH_HUD + 0.01, parent=cam)
    b.text("Readout", "", -305, -105, w=270, h=210, font="fonts/GenieSpritePx.ttf", size=10, parent=cam)
    v = b.obj("InputView", 0, 0, 0.5)
    b.script(v, "scripts/demos/input_view.py")
    gs.hero(b, 140, 40)


if __name__ == "__main__":
    gs.build("input", build)
