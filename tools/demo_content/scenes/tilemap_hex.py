"""Hexagonal tilemap demo (spec/30_tilemaps): pointy-top hexagons painted
by terrain group, grass with lakes whose six-corner transitions are chosen
automatically. Overwrites scenes/tilemap_hex.scene."""
import math

import genie_scene as gs

GRASS, WATER = 1, 2


def build(b: gs.SceneBuilder) -> None:
    cam = gs.demo_frame(b, "Hex tilemap", "Pointy-top hexagons with automatic transitions   Tab: next map   Esc: hub")
    tm = b.tilemap("Hex Tiles", "tilesets/hex.tileset", x=-312, y=-150, depth=gs.DEPTH_GROUND)
    cells = [(x, y) for y in range(0, 15) for x in range(0, 19)]
    b.paint(tm, GRASS, cells)
    for cx, cy, r in ((5, 5, 2.6), (13, 9, 3.0), (6, 12, 1.5)):
        b.paint(tm, WATER, [(x, y) for (x, y) in cells if math.hypot(x - cx, (y - cy) * 0.85) < r])

    tour = b.obj("TileTour", 0, 0, 0.5, parent=cam)
    b.script(tour, ("scripts/demos/tile_tour.py", {"next_scene": "scenes/tilemap_shadows.scene"}))


if __name__ == "__main__":
    gs.build("tilemap_hex", build)
