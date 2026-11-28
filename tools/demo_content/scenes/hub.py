"""Bootstrap the demo hub scene (spec/25_genie_app_and_demos/DESIGN.md 6.2).

Overwrites projects/demo/assets/scenes/hub.scene -- see genie_scene.py.
"""
import genie_scene as gs


def build(b: gs.SceneBuilder) -> None:
    b.layer("World")
    b.layer("UI")
    b.camera(size=180.0)
    b.light("Ambient", 0, 0, kind="Ambient", intensity=1.0)
    b.text("Title", "Genie Demos", -300, -150, w=600, h=40, size=32)


if __name__ == "__main__":
    gs.build("hub", build)
