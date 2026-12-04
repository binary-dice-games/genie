"""Multiplayer demo (spec/39_networking/PLAN.md step 12): every player is an
Owner-authority avatar the host spawns from prefabs/avatar.prefab; a key
picked up by any player opens a host-authority door on every app. Writes
prefabs/avatar.prefab and scenes/multiplayer.scene."""
import os

import genie_scene as gs
from genie_scene import K

SCRIPT = "scripts/demos/multiplayer.py"


def make_avatar_prefab(b: gs.SceneBuilder) -> None:
    """The avatar template lives in a scratch scene of the same session, so
    multiplayer.scene holds no avatar of its own."""
    tmp = gs.SceneBuilder(b.s, "multiplayer_templates")
    tmp.layer("World", sort_mode="YSort")
    tmp.register()
    o = tmp.anim("AvatarTemplate", "characters", "hero", "idle-down", 0, 0, frame_rate=9)
    tmp.component(o, "RigidbodyComponent", body_type=K("Dynamic"), shape=K("Circle"), radius=9.0,
                  gravity_scale=0.0, fixed_rotation=True, linear_damping=8.0, friction=0.0)
    tmp.component(o, "NetworkComponent", authority=K("Owner"))
    tmp.set_tags(o, "player")
    tmp.script(o, (SCRIPT, None, "Avatar"))
    prefabs = b.s.find_manager("prefab_manager")
    os.makedirs(os.path.join(b.s.resource_dir, "prefabs"), exist_ok=True)
    b.call(prefabs, "create_from_object", object=o, prefab="prefabs/avatar.prefab", overwrite=True)
    b.save_prefab("prefabs/avatar.prefab")


def build(b: gs.SceneBuilder) -> None:
    cam = gs.demo_frame(b, "Multiplayer", "WASD: walk to the key   H: help   Esc: hub", size=180.0)
    b.text("NetInfo", "", -300, -140, w=420, h=12, font="fonts/GenieSpritePx.ttf", size=10,
           color=(0.6, 1.0, 1.0, 1.0), parent=cam)
    b.text("Status", "Touch the gem to open the door.", -300, -125, w=420, h=10,
           font="fonts/GenieSpritePx.ttf", size=6.667, parent=cam)
    b.image("Ground", "terrain", "chunk-dungeon", 0, 0, depth=gs.DEPTH_GROUND, layer="Ground")
    for name, x, y, w, h in [("WallN", 0, -175, 512, 20), ("WallS", 0, 175, 512, 20), ("WallW", -240, 0, 32, 512),
                             ("WallE", 240, 0, 32, 512)]:
        gs.wall(b, name, x, y, w, h)
    # A pillar row splits the room; the door in it opens for everybody.
    gs.wall(b, "DividerN", 100, -100, 24, 120)
    gs.wall(b, "DividerS", 100, 110, 24, 110)
    for i, y in enumerate((-150, -110, -70, 70, 110, 150)):
        b.image(f"Pillar{i}", "environment", "pillar", 100, y)
    door = b.anim("Door", "environment", "door", "open", 100, 10, frame_rate=8, loop=False, playing=False)
    b.component(door, "RigidbodyComponent", body_type=K("Static"), shape=K("Box"), width=40.0, height=56.0)
    b.component(door, "NetworkComponent", authority=K("Server"))
    b.script(door, (SCRIPT, None, "Door"))
    key = b.anim("Key", "items", "gem-blue", "glint", -60, -90, frame_rate=6, w=16, h=16, emissive=0.4)
    b.component(key, "TriggerComponent", shape=K("Circle"), radius=8.0)
    b.component(key, "NetworkComponent", authority=K("Server"))
    b.script(key, (SCRIPT, {"door": "Door"}, "Key"))
    b.image("Chest", "environment", "chest", 200, 0)
    game = b.obj("Game", 0, 0, 0.5)
    b.script(game, (SCRIPT, None, "Game"), (SCRIPT, None, "Hud"))
    make_avatar_prefab(b)


if __name__ == "__main__":
    gs.build("multiplayer", build)
