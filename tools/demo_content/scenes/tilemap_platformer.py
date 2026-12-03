"""Tilemap ramps demo (spec/30_tilemaps): a side-view tile layer with
ground blocks, 45-degree ramps and two-tile gentle slopes, whose
RampLeft/RampRight collision lets balls roll down without catching on the
seams between tiles. Overwrites scenes/tilemap_platformer.scene."""
import genie_scene as gs
from genie_scene import K

GROUND_GROUP = 1
TILESET = "tilesets/ramps.tileset"


def build(b: gs.SceneBuilder) -> None:
    cam = gs.demo_frame(b, "Tilemap ramps", "Balls roll down 45-degree and gentle tile ramps   Tab: next map   Esc: hub")
    tm = b.tilemap("Ramps", TILESET, layer="World", depth=0.5)
    GROUND, DEEP, RAMP_LEFT, RIGHT_LOW, RIGHT_HIGH = (
        b.tile_id(TILESET, name)
        for name in ("ground", "ground-deep", "ramp-left", "ramp-right-low", "ramp-right-high"))
    floor = [(x, 4) for x in range(-12, 12)]
    b.paint(tm, GROUND_GROUP, floor)
    b.tiles(tm, [(x, 5) for x in range(-12, 12)], [DEEP] * 24)
    # Left hill: a 45-degree slope down to the right (RampLeft is high on the left).
    b.tiles(tm, [(x, 1) for x in range(-12, -8)], [GROUND] * 4)
    b.tiles(tm, [(x, y) for x in range(-12, -8) for y in (2, 3)], [DEEP] * 8)
    b.tiles(tm, [(-8, 1), (-7, 2), (-6, 3)], [RAMP_LEFT] * 3)
    b.tiles(tm, [(-8, 2), (-8, 3), (-7, 3)], [DEEP] * 3)
    # Right hill: a gentle two-tile slope rising to the right.
    b.tiles(tm, [(x, 2) for x in range(9, 12)], [GROUND] * 3)
    b.tiles(tm, [(x, 3) for x in range(9, 12)], [DEEP] * 3)
    b.tiles(tm, [(5, 3), (6, 3), (7, 2), (8, 2)], [RIGHT_LOW, RIGHT_HIGH, RIGHT_LOW, RIGHT_HIGH])
    b.tiles(tm, [(7, 3), (8, 3)], [DEEP, DEEP])
    for i, (x, y) in enumerate(((-236, -20), (-190, -60), (250, -40))):
        o = b.image(f"Ball{i}", "environment", "barrel", x, y)
        # The barrel's origin is its image pivot (feet); the collider is
        # centred on the sprite, so offset it by (sprite centre - origin).
        w, h = gs.SIZES[("environment", "barrel")]
        px, py = gs.image_pivot("environment", "barrel") or (0.5, 0.5)
        b.component(o, "RigidbodyComponent", body_type=K("Dynamic"), shape=K("Circle"), radius=12.0,
                    offset=[w * (0.5 - px), h * (0.5 - py)], gravity_scale=30.0, friction=0.4, density=1.0)

    tour = b.obj("TileTour", 0, 0, 0.5, parent=cam)
    b.script(tour, ("scripts/demos/tile_tour.py", {"next_scene": "scenes/tilemap_iso.scene"}))


if __name__ == "__main__":
    gs.build("tilemap_platformer", build)
