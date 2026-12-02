"""Loading screen (spec/35_async_loading): a progress bar and an animated
flame, shown while another scene loads. Overwrites scenes/loading.scene."""
import genie_scene as gs


def build(b: gs.SceneBuilder) -> None:
    b.layer("World", sort_mode="YSort")
    b.layer("UI")
    b.camera(size=120.0, background=(0.03, 0.03, 0.06, 1.0))
    b.anim("Flame", "environment", "flame", "burn", 0, -30, frame_rate=10, emissive=1.0)
    b.light("Ambient", 0, 0, kind="Ambient", intensity=1.0)
    b.text("Title", "Loading...", -60, 10, w=120, h=16, font="fonts/GenieSpritePx.ttf", size=10)
    bar = b.text("Bar", "[....................]  0%", -100, 34, w=200, h=14, font="fonts/GenieSpritePx.ttf", size=10,
                 color=(1.0, 0.86, 0.4, 1.0))
    b.script(bar, "scripts/common/loading.py")


if __name__ == "__main__":
    gs.build("loading", build)
