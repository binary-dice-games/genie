"""Isometric tilemap demo (spec/29_tilemaps): diamond tiles painted by
terrain group, grass with sand islands joined by automatic corner
transitions, drawn back to front. Overwrites scenes/tilemap_iso.scene."""
import math

import genie_scene as gs

GRASS, SAND = 1, 2


def build(b: gs.SceneBuilder) -> None:
    cam = gs.demo_frame(b, "Isometric tilemap", "Diamond tiles with automatic transitions   Tab: next map   Esc: hub")
    tm = b.tilemap("Iso Tiles", "tilesets/iso.tileset", y=-150, depth=gs.DEPTH_GROUND)
    cells = [(x, y) for y in range(0, 10) for x in range(0, 10)]
    b.paint(tm, GRASS, cells)
    for cx, cy, r in ((2, 2, 1.8), (7, 6, 2.2), (2, 7, 1.2)):
        b.paint(tm, SAND, [(x, y) for (x, y) in cells if math.hypot(x - cx, y - cy) < r])

    tour = b.obj("TileTour", 0, 0, 0.5, parent=cam)
    b.script(tour, ("scripts/demos/tile_tour.py", {"next_scene": "scenes/tilemap_hex.scene"}))


if __name__ == "__main__":
    gs.build("tilemap_iso", build)
