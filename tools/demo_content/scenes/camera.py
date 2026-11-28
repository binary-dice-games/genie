"""Camera demo: a follow camera with pixel snap, zoom levels (Tab), a
second, higher-priority overview camera (T), colour treatments (E) and a
parallax foreground: a "Canopy" layer nearer the camera (camera_distance
0.6) whose treetops slide past faster than the ground.
Overwrites scenes/camera.scene."""
import genie_scene as gs


def build(b: gs.SceneBuilder) -> None:
    cam = gs.demo_frame(b, "Camera", "Tab: zoom   T: overview camera   E: colour treatment   WASD: walk   "
                        "Esc: hub", follow="Hero", bounds=(-500, -300, 500, 300), music="audio/music/overworld.wav")
    b.text("Status", "", -310, -150, w=500, h=14, font="fonts/GenieSpritePx.ttf", size=10, parent=cam)
    b.camera("Overview", 0, 0, size=420.0, priority=-1, pixel_snap=True)
    for gx in (-1, 0, 1):
        for gy in (-1, 0, 1):
            kind = ["meadow", "forest", "village"][(gx + gy) % 3]
            b.image(f"Ground{gx}{gy}", "terrain", f"chunk-{kind}", gx * 512, gy * 512, depth=gs.DEPTH_GROUND,
                    layer="Ground")
    import random
    r = random.Random(7)
    for i in range(40):
        x, y = r.uniform(-700, 700), r.uniform(-500, 500)
        if abs(x) < 80 and abs(y) < 80:
            continue
        b.image(f"Tree{i}", "environment", r.choice(["oak", "oak-b", "pine", "bush", "rock-large"]), x, y)
    b.image("House", "environment", "house", 0, -150)
    # Parallax foreground (spec/25_camera_parallax): layer units, drawn
    # 1/0.6 times larger and moving 1/0.6 times faster than the world.
    b.layer("Canopy", camera_distance=0.6)
    for i, (x, y) in enumerate(((-175, -95), (180, 85), (-150, 110), (165, -100), (-320, 0), (330, 10))):
        b.image(f"Canopy{i}", "environment", "oak" if i % 2 else "oak-b", x, y, depth=gs.DEPTH_OVERHEAD,
                layer="Canopy")
    gs.hero(b, 0, 40)
    ctl = b.obj("CameraDemo", 0, 0, 0.5)
    b.script(ctl, "scripts/demos/camera_demo.py")


if __name__ == "__main__":
    gs.build("camera", build)
