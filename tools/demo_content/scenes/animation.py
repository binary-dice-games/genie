"""Animation demo: every character and enemy animation in a gallery. Tab:
next action, T: turn; enemies report their on_animation_end events.
Overwrites scenes/animation.scene."""
import genie_scene as gs

ROW1 = ["hero", "knight", "villager", "merchant", "sage"]
ROW2 = ["slime", "bat", "plant", "wisp"]


def build(b: gs.SceneBuilder) -> None:
    cam = gs.demo_frame(b, "Animation", "Tab: next action   T: turn   H: help   Esc: hub",
                        music="audio/music/village.wav")
    b.text("Status", "", -310, -150, w=300, h=14, font="fonts/GenieSpritePx.ttf", size=10, parent=cam)
    b.text("Event", "", 0, -150, w=310, h=14, font="fonts/GenieSpritePx.ttf", size=10,
           color=(0.6, 1.0, 0.7, 1.0), parent=cam)
    for i, x in enumerate((-512, 0, 512)):
        b.image(f"Ground{i}", "terrain", "chunk-meadow", x, 0,
                depth=gs.DEPTH_GROUND, layer="Ground")
    for i, base in enumerate(ROW1):
        x = -220 + i * 110
        b.anim(f"Anim-{base}", "characters" if base != "knight" else "enemies", base, "idle-down", x, -70,
               frame_rate=8)
        b.text(f"Label-{base}", base, x - 40, -30, w=80, h=12, font="fonts/GenieSpritePx.ttf", size=10)
    for i, base in enumerate(ROW2):
        x = -230 + i * 110
        o = b.anim(f"Anim-{base}", "enemies", base, "idle", x, 60, frame_rate=8)
        b.script(o, ("scripts/demos/gallery.py", {}, "EndAnnouncer"))
        b.text(f"Label-{base}", base, x - 40, 95, w=80, h=12, font="fonts/GenieSpritePx.ttf", size=10)
    golem = b.anim("Anim-golem", "enemies", "golem", "idle", 230, 40, frame_rate=7)
    b.script(golem, ("scripts/demos/gallery.py", {}, "EndAnnouncer"))
    b.text("Label-golem", "golem", 190, 110, w=80, h=12, font="fonts/GenieSpritePx.ttf", size=10)
    for i, (x, y) in enumerate([(-300, -150), (300, -150)]):
        b.anim(f"Torch{i}", "environment", "flame", "burn", x, y, frame_rate=10, emissive=1.0)
    ctl = b.obj("Gallery", 0, 0, 0.5)
    b.script(ctl, ("scripts/demos/gallery.py", {}, "Gallery"))


if __name__ == "__main__":
    gs.build("animation", build)
