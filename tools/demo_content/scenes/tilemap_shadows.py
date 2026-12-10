"""Wall shadows demo (spec/33_2d_shadows section 5.3, spec/30_tilemaps): a
courtyard of stone-wall tiles on an Upright tilemap that casts shadows over
a Flat grass-and-dirt floor tilemap. The walls hide floor shadows behind
them, the west wall (running up the screen) shades itself tile by tile,
and the hero and trees cast too. The sun circles the sky; T switches to a
torch circling the courtyard. Overwrites scenes/tilemap_shadows.scene."""
import genie_scene as gs
from genie_scene import K

GRASS, DIRT = 1, 2
WALLS = "tilesets/walls.tileset"


def find_component(b: gs.SceneBuilder, obj, klass: str):
    """``obj``'s attached ``klass`` component (a live handle)."""
    return b.s.ref(b.call(obj, "find_component", **{"class": K(klass)}), "component")


def cast_shadows(b: gs.SceneBuilder, obj) -> None:
    """Turn on "cast_shadows" for ``obj``'s MeshComponent."""
    b.set(find_component(b, obj, "MeshComponent"), cast_shadows=True)


def build(b: gs.SceneBuilder) -> None:
    cam = gs.demo_frame(b, "Wall shadows", "WASD: walk   T: sun / torch   H: help   Tab: next map   Esc: hub",
                        daylight=False, follow="Hero", bounds=(-320, -220, 320, 220))
    b.text("Status", "", -310, -150, w=620, h=14, font="fonts/GenieSpritePx.ttf", size=10,
           color=(1.0, 1.0, 1.0, 1.0), parent=cam)

    # Floor: a Flat tilemap (the default) -- shadows lie on it.
    floor = b.tilemap("Floor Tiles", "tilesets/terrain.tileset", depth=gs.DEPTH_GROUND)
    b.paint(floor, GRASS, [(x, y) for y in range(-12, 12) for x in range(-18, 18)])
    b.paint(floor, DIRT, [(x, y) for y in range(-3, 4) for x in range(-5, 6)])

    # Walls: an Upright tilemap that casts. Every tile is a card standing
    # on its cell's bottom edge.
    walls = b.tilemap("Wall Tiles", WALLS, layer="World", depth=0.5)
    b.set(walls, shadow_surface=K("Upright"), cast_shadows=True)
    wall = b.tile_id(WALLS, "stone-wall")
    cells = [(x, -4) for x in range(-6, 7) if x not in (0, 1)]       # north wall with a gate
    cells += [(x, 4) for x in range(-6, 7) if x not in (-1, 0, 1)]   # south wall with a gate
    cells += [(-6, y) for y in range(-3, 4)]                        # west wall, up the screen
    cells += [(6, y) for y in (-3, -2, 2, 3)]                       # east wall with a gap
    cells += [(2, 0), (3, 0)]                                       # a free-standing wall
    cells += [(-11, -2), (-11, 2), (11, 0)]                         # lone pillars outside
    b.tiles(walls, cells, [wall] * len(cells))

    b.light("Ambient", 0, 0, kind="Ambient", color=(0.7, 0.75, 0.9), intensity=0.45)
    sun = b.light("Sun", 0, 0, kind="Directional", color=(1.0, 0.95, 0.85), intensity=0.9, elevation=35,
                  rotation=-0.6)
    torch = b.light("Torch", 0, -20, height=48, color=(1.0, 0.7, 0.35), intensity=0.0, range=320)
    for light in (sun, torch):
        b.set(find_component(b, light, "LightComponent"), cast_shadows=True, shadow_softness=2.0, shadow_max_length=160.0)

    for i, (img, x, y) in enumerate((("pine", -300, -150), ("oak", 330, 140), ("oak-b", -320, 170))):
        cast_shadows(b, gs.place_tree(b, f"Tree{i}", img, x, y))
    cast_shadows(b, gs.hero(b, -40, 40))

    ctl = b.obj("ShadowController", 0, 0, 0.5)
    b.script(ctl, "scripts/demos/wall_shadows.py")
    tour = b.obj("TileTour", 0, 0, 0.5, parent=cam)
    b.script(tour, ("scripts/demos/tile_tour.py", {"next_scene": "scenes/tilemap.scene"}))


if __name__ == "__main__":
    gs.build("tilemap_shadows", build)
