"""Sprites & depth demo: a village of ground chunks, houses, trees and props;
walk in front of and behind them. Shows materials, atlases (nearest
sampling), draw-call batching, depth-texture occlusion and pixel snap.
Overwrites projects/demo/assets/scenes/sprites.scene -- see genie_scene.py."""
import genie_scene as gs


def build(b: gs.SceneBuilder) -> None:
    gs.demo_frame(b, "Sprites & depth",
                  "WASD/arrows/stick: walk   Shift: run   Walk behind and in front of the trees and houses   "
                  "H: help   Esc: hub", music="audio/music/village.wav", follow="Hero", bounds=(-420, -300, 420, 300))
    for i, (kind, x, y) in enumerate([("village", 0, 0), ("meadow", -512, 0), ("meadow", 512, 0),
                                      ("forest", 0, -512), ("forest", 0, 512), ("meadow", -512, -512),
                                      ("meadow", 512, 512), ("forest", -512, 512), ("forest", 512, -512)]):
        b.image(f"Ground{i}", "terrain", f"chunk-{kind}", x, y, depth=gs.DEPTH_GROUND, layer="Ground")
    for i, (x, y) in enumerate([(-200, -160), (200, -160)]):
        b.image(f"House{i}", "environment", "house", x, y)
        gs.wall(b, f"HouseWall{i}", x, y + 50, 150, 70)
    b.image("Well", "environment", "well", 0, -40)
    gs.wall(b, "WellWall", 0, -20, 44, 26)
    b.image("Statue", "environment", "statue", 0, 140)
    gs.wall(b, "StatueBase", 0, 180, 34, 18)
    trees = [("oak", -380, -40), ("oak-b", 380, -60), ("pine", -330, 200), ("pine", 330, 210), ("oak", -120, 250),
             ("oak-b", 140, 260), ("pine", -420, -250), ("pine", 420, -250), ("oak", 0, -330)]
    for i, (img, x, y) in enumerate(trees):
        gs.place_tree(b, f"Tree{i}", img, x, y)
    props = [("barrel", -110, -70), ("barrel", -92, -64), ("crate", 110, -64), ("crate", 128, -70),
             ("pot", -60, 40), ("pot", 60, 40), ("sign", -60, 90), ("bush", -250, 110), ("bush-berries", 250, 120),
             ("rock-large", 280, -260), ("rock-small", -270, -230), ("fence", -170, 40), ("fence", 170, 40)]
    for i, (img, x, y) in enumerate(props):
        b.image(f"Prop{i}", "environment", img, x, y)
    for i, (x, y) in enumerate([(-30, 70), (30, 70), (-300, 60), (300, 70)]):
        b.anim(f"Flowers{i}", "environment", "flowers", "sway", x, y, frame_rate=2)
    b.anim("Villager", "characters", "villager", "idle-down", 160, 80, frame_rate=6)
    gs.hero(b, 0, 40)


if __name__ == "__main__":
    gs.build("sprites", build)
