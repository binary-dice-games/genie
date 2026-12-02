"""Physics demo: push crates and barrels (dynamic bodies), a moving log
(kinematic), walls (static), bombs with radial impulses (Space), collision
sounds. Overwrites scenes/physics.scene."""
import genie_scene as gs
from genie_scene import K


def build(b: gs.SceneBuilder) -> None:
    gs.demo_frame(b, "Physics", "WASD: walk and push   Space: bomb   H: help   Esc: hub",
                  music="audio/music/dungeon.wav", size=120.0, follow="Hero", bounds=(-40, -136, 40, 136))
    b.image("Ground", "terrain", "chunk-dungeon", 0, 0, depth=gs.DEPTH_GROUND, layer="Ground")
    for name, x, y, w, h in [("WallN", 0, -240, 512, 32), ("WallS", 0, 240, 512, 32), ("WallW", -240, 0, 32, 512),
                             ("WallE", 240, 0, 32, 512)]:
        gs.wall(b, name, x, y, w, h)
    b.mat("items", "bomb")
    thud = ("scripts/demos/bomb.py", {}, "Thud")
    for i, (x, y) in enumerate([(-90, -60), (-60, -60), (-75, -88), (90, 40), (120, 40)]):
        o = b.image(f"Crate{i}", "environment", "crate", x, y)
        b.component(o, "RigidbodyComponent", body_type=K("Dynamic"), shape=K("Box"), width=26.0, height=24.0,
                    gravity_scale=0.0, linear_damping=4.0, angular_damping=6.0, density=1.0)
        b.component(o, "AudioSourceComponent", sound_name="audio/sfx/hit.wav", volume=0.6, loop=False, autoplay=False)
        b.script(o, thud)
    for i, (x, y) in enumerate([(-140, 90), (40, -140), (150, -100)]):
        o = b.image(f"Barrel{i}", "environment", "barrel", x, y)
        b.component(o, "RigidbodyComponent", body_type=K("Dynamic"), shape=K("Circle"), radius=12.0,
                    gravity_scale=0.0, linear_damping=2.0, restitution=0.5, density=0.6)
    for i, (x, y) in enumerate([(-180, -180), (180, -180), (-180, 170), (180, 170)]):
        o = b.image(f"Pot{i}", "environment", "pot", x, y)
        b.component(o, "RigidbodyComponent", body_type=K("Dynamic"), shape=K("Circle"), radius=9.0,
                    gravity_scale=0.0, linear_damping=3.0, density=0.3)
    log = b.image("Log", "environment", "campfire", 0, 120)
    b.component(log, "RigidbodyComponent", body_type=K("Kinematic"), shape=K("Box"), width=44.0, height=20.0,
                gravity_scale=0.0)
    b.script(log, ("scripts/demos/bomb.py", {"speed": 50.0, "span": 120.0}, "Shuttle"))
    for i, (x, y) in enumerate([(-200, -190), (200, -190), (-200, 190), (200, 190)]):
        b.anim(f"Flame{i}", "environment", "flame", "burn", x, y, frame_rate=10, emissive=1.0)
        b.light(f"Light{i}", x, y - 50, height=50, color=(1.0, 0.7, 0.4), intensity=0.9, range=220)
    gs.hero(b, 0, 0)
    ctl = b.obj("BombController", 0, 0, 0.5)
    b.script(ctl, ("scripts/demos/bomb.py", {}, "Bombs"))


if __name__ == "__main__":
    gs.build("physics", build)
