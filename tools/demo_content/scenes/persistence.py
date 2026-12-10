"""Saving & loading demo (spec/43_persistence): gems to pick up under a
"Dynamic" object, a global Purse (prefabs/purse.prefab) counting them, and
quick save / quick load keys. Writes prefabs/purse.prefab and
scenes/persistence.scene."""
import os

import genie_scene as gs

GEMS = [(-200, -60, "gem-blue"), (-120, 40, "gem-green"), (-40, -90, "gem-blue"), (60, 70, "gem-green"),
        (150, -40, "gem-blue"), (230, 50, "gem-green"), (-250, 110, "gem-blue"), (260, -110, "gem-green")]


def build(b: gs.SceneBuilder) -> None:
    cam = gs.demo_frame(b, "Saving & loading",
                        "WASD: collect gems   F5/K: quick save   F9/L: quick load   T: new game   Esc: hub",
                        music="audio/music/village.wav")
    b.text("PurseText", "", -310, -150, w=400, h=14, font="fonts/GenieSpritePx.ttf", size=10,
           color=(0.7, 1.0, 0.8, 1.0), parent=cam)
    b.text("SaveStatus", "", -310, -134, w=600, h=14, font="fonts/GenieSpritePx.ttf", size=10,
           color=(1.0, 1.0, 0.6, 1.0), parent=cam)
    b.script(cam, ("scripts/demos/persistence.py", {}, "SaveDemo"))
    for i, x in enumerate((-512, 0, 512)):
        b.image(f"Ground{i}", "terrain", "chunk-meadow", x, 0, depth=gs.DEPTH_GROUND, layer="Ground")

    b.register()
    prefabs = b.s.find_manager("prefab_manager")
    os.makedirs(os.path.join(b.s.resource_dir, "prefabs"), exist_ok=True)
    purse = b.obj("PurseTemplate", -1000, -1000, 0.5)
    b.script(purse, ("scripts/demos/persistence.py", {}, "Purse"))
    b.call(prefabs, "create_from_object", object=purse, prefab="prefabs/purse.prefab", overwrite=True)
    b.save_prefab("prefabs/purse.prefab")

    # Everything the hero can change lives under "Dynamic": the saved subtree.
    dynamic = b.obj("Dynamic", 0, 0, 0.5)
    for i, (x, y, image) in enumerate(GEMS):
        gem = b.anim(f"Gem{i}", "items", image, "glint", x, y, frame_rate=6, w=16, h=16, emissive=0.6,
                     parent=dynamic)
        b.script(gem, ("scripts/demos/persistence.py", {}, "Gem"))
    b.image("Well", "environment", "well", 0, -20)
    gs.hero(b, 0, 120)


if __name__ == "__main__":
    gs.build("persistence", build)
