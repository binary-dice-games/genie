"""Triggers demo: pressure plates open doors; gems are picked up on contact
(TriggerComponent on_enter/on_exit). Overwrites scenes/triggers.scene."""
import genie_scene as gs
from genie_scene import K


def build(b: gs.SceneBuilder) -> None:
    cam = gs.demo_frame(b, "Triggers", "WASD: walk onto the plates and the gems   H: help   Esc: hub",
                        music="audio/music/dungeon.wav", size=120.0,
                        follow="Hero", bounds=(-40, -136, 40, 136))
    b.text("Score", "Gems: 0", 110, -110, w=90, h=14, font="fonts/GenieSpritePx.ttf", size=10,
           color=(0.6, 1.0, 1.0, 1.0), parent=cam)
    b.text("Status", "", -205, -100, w=300, h=10, font="fonts/GenieSpritePx.ttf", size=6.667, parent=cam)
    snd = b.obj("PickupSound", 0, 0, 0.5)
    b.component(snd, "AudioSourceComponent", sound_name="audio/sfx/pickup-gem.wav", volume=0.7, loop=False, autoplay=False)
    b.image("Ground", "terrain", "chunk-dungeon", 0, 0, depth=gs.DEPTH_GROUND, layer="Ground")
    for name, x, y, w, h in [("WallN", 0, -240, 512, 32), ("WallS", 0, 240, 512, 32), ("WallW", -240, 0, 32, 512),
                             ("WallE", 240, 0, 32, 512)]:
        gs.wall(b, name, x, y, w, h)
    # A wall splits the room; a plate opens its door. A vault in the
    # east half has its own door and plate.
    gs.wall(b, "DividerN", 0, -130, 24, 190)
    gs.wall(b, "DividerS", 0, 150, 24, 150)
    gs.wall(b, "VaultWall", 120, -60, 220, 20)
    for i, (name, x, y, plate_x, plate_y) in enumerate([("Door", 0, 45, -70, 70), ("Vault", 130, -60, 150, 20)]):
        d = b.anim(name, "environment", "door", "open", x, y, frame_rate=8, loop=False, playing=False)
        b.component(d, "RigidbodyComponent", body_type=K("Static"), shape=K("Box"),
                    width=40.0 if name == "Door" else 64.0, height=56.0 if name == "Door" else 20.0)
        p = b.anim(f"Plate{i}", "environment", "plate", "press", plate_x, plate_y, depth=0.9, loop=False,
                   playing=False)
        b.component(p, "TriggerComponent", shape=K("Box"), width=24.0, height=24.0)
        b.component(p, "AudioSourceComponent", sound_name="audio/sfx/door-open.wav", volume=0.8, loop=False,
                    autoplay=False)
        b.script(p, ("scripts/demos/plates.py", {"door": name}, "Plate"))
    for i, (x, y) in enumerate([(70, 140), (140, 100), (190, 170), (90, -160), (150, -120), (200, -180)]):
        g = b.anim(f"Gem{i}", "items", ["gem-green", "gem-blue", "gem-red"][i % 3], "glint", x, y, frame_rate=6,
                   w=16, h=16, emissive=0.4)
        b.component(g, "TriggerComponent", shape=K("Circle"), radius=8.0)
        b.script(g, ("scripts/demos/plates.py", {"value": 1}, "Pickup"))
    b.image("ChestDeco", "environment", "chest", 190, -200)
    for i, (x, y) in enumerate([(-200, -190), (200, 190), (-200, 190)]):
        b.anim(f"Flame{i}", "environment", "flame", "burn", x, y, frame_rate=10, emissive=1.0)
        b.light(f"Light{i}", x, y - 50, height=50, color=(1.0, 0.7, 0.4), intensity=0.9, range=240)
    gs.hero(b, -150, 60)


if __name__ == "__main__":
    gs.build("triggers", build)
