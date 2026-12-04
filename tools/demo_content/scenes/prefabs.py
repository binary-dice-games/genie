"""Prefabs demo: slime and coin prefabs instantiated by a spawner, and a
nested house prefab (house > torch prefab) placed three times, one with an
override. Writes prefabs/*.prefab and scenes/prefabs.scene."""
import genie_scene as gs
from genie_scene import K


def build(b: gs.SceneBuilder) -> None:
    cam = gs.demo_frame(b, "Prefabs", "Slimes spawn from a prefab   Space: coins   T: clear   H: help   Esc: hub",
                        music="audio/music/overworld.wav")
    b.text("Status", "", -310, -150, w=500, h=14, font="fonts/GenieSpritePx.ttf", size=10, parent=cam)
    for i, x in enumerate((-512, 0, 512)):
        b.image(f"Ground{i}", "terrain", "chunk-meadow", x, 0, depth=gs.DEPTH_GROUND, layer="Ground")
    b.register()
    prefabs = b.s.find_manager("prefab_manager")
    import os
    os.makedirs(os.path.join(b.s.resource_dir, "prefabs"), exist_ok=True)

    def make(obj, path):
        b.call(prefabs, "create_from_object", object=obj, prefab=path, overwrite=True)
        b.save_prefab(path)

    slime = b.anim("SlimeTemplate", "enemies", "slime", "move", -1000, -1000, frame_rate=8)
    make(slime, "prefabs/slime.prefab")
    coin = b.anim("CoinTemplate", "items", "coin", "spin", -1000, -1000, frame_rate=8, w=16, h=16, emissive=0.3)
    make(coin, "prefabs/coin.prefab")
    torch = b.obj("Torch", -1000, -1000, 0.5)
    b.component(torch, "MeshComponent", width=16.0, height=32.0)
    b.component(torch, "AnimatedMeshComponent", image="textures/environment.atlas#flame", animation="burn",
                frame_rate=10.0, emissive=1.0)
    b.component(torch, "LightComponent", light_type=K("Point"), color=[1.0, 0.7, 0.35], intensity=1.0,
                range=120.0, floor_pivot=[0.0, 24.0])
    make(torch, "prefabs/torch.prefab")
    # The nested prefab: a house with a torch prefab instance as a child.
    # The house's origin is its feet (atlas pivot, spec/27_sprite_sorting):
    # positions below are its centre plus feet_dy.
    feet_dy = gs.feet_y("environment", "house", 0.0)
    house = b.image("HouseTemplate", "environment", "house", -1000, -1000)
    b.call(prefabs, "instantiate", prefab="prefabs/torch.prefab", scene=K(b.name), parent=house, name="Torch",
           position=[-70.0, 70.0 - feet_dy])
    make(house, "prefabs/house.prefab")
    for i, (x, y) in enumerate([(-220, -90), (0, -110), (220, -90)]):
        r = b.call(prefabs, "instantiate", prefab="prefabs/house.prefab", scene=K(b.name), layer=K("World"),
                   name=f"House{i}", position=[float(x), float(y) + feet_dy])
    # Hide the templates (they stay as linked instances, off screen).
    spawner = b.obj("Spawner", 0, 0, 0.5)
    b.script(spawner, "scripts/demos/spawner.py")
    gs.hero(b, 0, 120)


if __name__ == "__main__":
    gs.build("prefabs", build)
