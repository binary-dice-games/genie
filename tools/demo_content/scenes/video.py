"""Video demo: the magic portal clip (packed colour/mask/normal/depth) on a
mesh, lit by a light circling it, its hum spatialized. Overwrites
scenes/video.scene."""
import genie_scene as gs
from genie_scene import K


def build(b: gs.SceneBuilder) -> None:
    gs.demo_frame(b, "Video", "A Grid2x2 video: colour, mask, normal and depth   WASD: walk   Esc: hub",
                  music="", daylight=False)
    for i, x in enumerate((-512, 0, 512)):
        b.image(f"Ground{i}", "terrain", "chunk-dungeon" if i == 1 else "chunk-forest", x, 0,
                depth=gs.DEPTH_GROUND, layer="Ground")
    b.light("Ambient", 0, 0, kind="Ambient", color=(0.5, 0.5, 0.7), intensity=0.35)
    portal = b.obj("Portal", 0, -20, gs.world_depth(60))
    b.component(portal, "MeshComponent", width=160.0, height=160.0)
    b.component(portal, "VideoComponent", video_name="video/portal.mp4", loop=True, autoplay=True,
                channel_layout=K("Grid2x2"), volume=0.8, min_distance=40.0, max_distance=320.0)
    light = b.light("OrbitLight", 0, -20, depth=60, color=(0.9, 0.7, 1.0), intensity=1.6, range=260)
    b.script(light, "scripts/demos/orbit.py")
    for i, (x, y) in enumerate([(-130, 60), (130, 60), (-150, -90), (150, -90)]):
        b.image(f"Pillar{i}", "environment", "pillar", x, y)
    gs.hero(b, 0, 120, listener=True)


if __name__ == "__main__":
    gs.build("video", build)
