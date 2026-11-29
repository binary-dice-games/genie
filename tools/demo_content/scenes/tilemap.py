"""Tilemap demo (spec/29_tilemaps): a ground tilemap painted by terrain
group -- grass with random variants, a pond, a beach and a dirt path, the
transitions chosen automatically (sand meets water through a grass ring:
the art has no sand<->water tiles) -- and a village tile layer on the
y-sorted World layer: house stamps sliced from one image, rocks, bushes and
oversized pines. The hero sorts against every house piece. Space digs or
fills a pond next to the hero at run time. Overwrites scenes/tilemap.scene."""
import math

import genie_scene as gs

GRASS, DIRT, SAND, WATER = 1, 2, 3, 4
HOUSE, ROCK, BUSH, PINE = 1, 2, 3, 4


def build(b: gs.SceneBuilder) -> None:
    cam = gs.demo_frame(b, "Tilemaps", "WASD: walk   Space: dig/fill a pond   H: help   Tab: next map   Esc: hub",
                        follow="Hero", bounds=(-320, -200, 320, 200))
    b.text("Status", "", -310, -150, w=620, h=14, font="fonts/GenieSpritePx.ttf", size=10,
           color=(1.0, 1.0, 1.0, 1.0), parent=cam)
    ground = b.tilemap("Ground Tiles", "tilesets/terrain.tileset", depth=gs.DEPTH_GROUND)
    cells = [(x, y) for y in range(-12, 12) for x in range(-20, 20)]
    b.paint(ground, GRASS, cells)
    # A pond with a beach on its west side.
    pond = [(x, y) for (x, y) in cells if math.hypot((x - 8) / 5.0, (y - 3) / 3.5) < 1.0]
    beach = [(x, y) for (x, y) in cells if math.hypot((x - 5) / 6.0, (y - 4) / 4.0) < 1.0 and (x, y) not in pond]
    b.paint(ground, SAND, beach)
    b.paint(ground, WATER, pond)
    # A winding dirt path through the village.
    path = [(x, int(round(2 * math.sin(x / 4.0))) - 4 + dy) for x in range(-20, 4) for dy in (0, 1)]
    b.paint(ground, DIRT, path)

    village = b.tilemap("Village Tiles", "tilesets/village.tileset", layer="World")
    for x, y in ((-14, -6), (-8, -7), (-13, 3)):
        b.stamp(village, HOUSE, x, y)
    for i, (x, y) in enumerate(((-3, 6), (2, -9), (14, -7), (-18, 9), (17, 9), (-1, -10))):
        b.stamp(village, ROCK if i % 2 else BUSH, x, y)
    for x, y in ((-18, -9), (-17, -2), (12, -9), (16, -4), (-6, 8), (3, 9)):
        b.stamp(village, PINE, x, y)
    gs.hero(b, -300, -100)
    ctl = b.obj("TilesController", 0, 0, 0.5)
    b.script(ctl, "scripts/demos/tiles_demo.py")

    tour = b.obj("TileTour", 0, 0, 0.5, parent=cam)
    b.script(tour, ("scripts/demos/tile_tour.py", {"next_scene": "scenes/tilemap_platformer.scene"}))


if __name__ == "__main__":
    gs.build("tilemap", build)
