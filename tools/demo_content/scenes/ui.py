"""Game UI demo (spec/44_game_ui): nine-slice panels at several sizes,
tiled and framed panels, fill bars (horizontal and radial), and a
screen canvas whose anchored, laid-out panel follows the window.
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
    hud_canvas(b)


def hud_canvas(b: gs.SceneBuilder) -> None:
    """A Screen canvas (spec/44_game_ui section 5): a panel anchored to the
    top-right corner whose vertical layout stacks two content-sized
    buttons."""
    hud = b.layer("HUD", sort_mode="Index")
    b.set(hud, screen_space=True)
    canvas = b.obj("Canvas", layer="HUD", depth=0.05)
    b.component(canvas, "UiCanvasComponent", reference_resolution=[640.0, 360.0], match=0.5)
    menu = b.obj("Menu", parent=canvas, depth=0.05)
    b.component(menu, "UiRectComponent", anchor_min=[1.0, 0.0], anchor_max=[1.0, 0.0],
                offset_min=[-150.0, 10.0], offset_max=[-10.0, 10.0], pivot=[1.0, 0.0],
                size_mode_y=K("Content"))
    b.component(menu, "UiLayoutComponent", layout=K("Vertical"), padding=[8.0, 8.0, 8.0, 8.0],
                spacing=[0.0, 4.0], control_child_height=True, expand_width=True)
    m = b.component(menu, "MeshComponent", draw_mode=K("Sliced"), emissive=1.0)
    b.call(m, "set_image", name="textures/ui.atlas#panel")
    for label in ("Play", "Options"):
        btn = b.obj(f"{label}Button", parent=menu, depth=0.05)
        b.component(btn, "UiRectComponent", size_mode_y=K("Content"))
        b.component(btn, "UiLayoutComponent", layout=K("Horizontal"), padding=[6.0, 4.0, 6.0, 4.0],
                    control_child_height=True, expand_width=True, child_alignment=K("Center"))
        bm = b.component(btn, "MeshComponent", draw_mode=K("Sliced"), emissive=1.0)
        b.call(bm, "set_image", name="textures/ui.atlas#button-normal")
        text = b.obj(f"{label}Label", parent=btn, depth=0.05)
        b.component(text, "UiRectComponent", size_mode_y=K("Content"))
        t = b.component(text, "TextComponent", text=label, font_size=12.0, align=K("Center"),
                        color=[1.0, 0.95, 0.8, 1.0])
        b.call(t, "set_font_name", name="fonts/GenieSpritePx.ttf")


if __name__ == "__main__":
    gs.build("ui", build)
