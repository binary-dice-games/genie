"""Game UI demo (spec/44_game_ui): nine-slice panels at several sizes,
tiled and framed panels, and fill bars (horizontal and radial).
Overwrites scenes/ui.scene."""
import genie_scene as gs
from genie_scene import K

def panel(b, name, image, x, y, w, h, **mesh):
    """A sprite of ui atlas image ``image`` centred at (x, y), with the
    MeshComponent fields ``mesh`` (draw_mode Sliced unless given)."""
    o = b.obj(name, x, y, 0.3)
    fields = {"draw_mode": K("Sliced"), "emissive": 1.0}
    fields.update(mesh)
    m = b.component(o, "MeshComponent", width=float(w), height=float(h), **fields)
    b.call(m, "set_image", name=f"textures/ui.atlas#{image}")
    return o


def build(b: gs.SceneBuilder) -> None:
    gs.demo_frame(b, "Game UI", "Nine-slice panels, tiling and fills   Esc: hub")
    # The same 48 x 48 panel image at three sizes: corners stay crisp.
    panel(b, "SmallPanel", "panel", -250, -90, 60, 40)
    panel(b, "WidePanel", "panel", -120, -90, 160, 60)
    panel(b, "TallPanel", "panel", 40, -70, 90, 140)
    # A frame (hidden centre) and a tiled dialog.
    panel(b, "Frame", "minimap-frame", 170, -90, 100, 70, center=K("Hidden"))
    panel(b, "TiledDialog", "dialog", -170, 40, 220, 70, center=K("Tile"), edges=K("Tile"))
    # Fill bars: horizontal and three radial fills.
    panel(b, "HealthBar", "button-normal", 40, 70, 120, 14, fill_method=K("Horizontal"), fill_amount=0.6)
    for i, amount in enumerate((0.25, 0.5, 0.9)):
        panel(b, f"Radial{i}", "icon-coin", 140 + i * 40, 110, 32, 32, draw_mode=K("Simple"),
              fill_method=K("Radial360"), fill_origin=K("Top"), fill_amount=amount)


if __name__ == "__main__":
    gs.build("ui", build)
