# Light occlusion

A wall can stop light. Occluders are shapes on the ground; a light does not
reach ground points whose line to the light crosses one. Occlusion is separate
from the height-based [shadows](shadows.md): they multiply. The darkening where
a tilemap's floors and walls meet is
[ambient occlusion](tilemaps.md#ambient-occlusion), which no light affects. Design:
[spec/50_light_occlusion/DESIGN.md](../spec/50_light_occlusion/DESIGN.md).

## Blocking a light

1. On a **Light Component** (Point or Directional), tick **Occlusion**.
2. Add an **Occluder Component** to the object that should block light, or mark
   tilemap tiles (below).

Ambient light is never occluded. The inside of an occluder is lit, and a light
inside an occluder ignores that occluder.

## Light fields

| Field | Meaning |
|---|---|
| Occlusion | The light is blocked by occluders. Default off. |
| Occlusion Mask | Bit mask: only occluders sharing a bit block this light (default 1). |
| Occlusion Strength | 0-1: how much light an occluder removes. |
| Occlusion Softness | Source size: wider soft edges farther behind the occluder. 0 = hard. |
| Occlusion Max Distance | Directional lights: how far upstream occluders count (default 1024). |

## Occluder Component

`Source` picks the shape: `Footprint` (a box under the sprite's pivot: width from
the sprite or `Footprint Width`, depth `Footprint Depth`), `Image` (the box or
circle drawn on the atlas image), or `Auto` (Image when the shown image has
one, else Footprint). `Light Mask` selects the lights it blocks.

**Drawing an image occluder.** Select the image in the Asset window. In the
Inspector's sprite section set **Light Occluder** to Box or Circle, then drag
its yellow handles on the sprite preview (box corners; circle centre and rim),
exactly like the green collider. **Fit Occluder To Opaque Pixels** sets a box
around the visible pixels. The shape is the footprint on the ground, seen from
above: for a wall or a barrel draw the strip at its feet. It is stored in the
atlas `.meta` `"occluders"` array like `"colliders"` (`box_px`, `circle_px`,
`none`).

## Tilemaps

A tile's **occluder** property is `None`, `Full` (the whole cell) or
`Collision` (its collision shapes). Adjacent `Full` cells merge into one
outline. The Tilemap Component's `Occlusion` and `Light Mask` fields switch the
layer on and off. Colored [blocks](tilemaps.md#blocks) block light too, as do blocks
with an occluding tile on a side.

## Levels

On a map with [levels](tilemaps.md), a Point light belongs to the floor, block or ramp
under it, found by its `position.z`. Only what stands on that same level blocks it:

- A torch on a platform lights the platform's top, and the ground around it over
  the walls of the lower level. A wall that must stop it has to be one level taller.
- A torch on the ground is blocked by the platform. It lights the top of the
  platform's blocks, as it lights the inside of any occluder.

An Occluder Component is on the level its own object stands on. Directional lights
are blocked by level 0 only.

## Settings

| Key | Default | Meaning |
|---|---|---|
| `render.occlusion_quality` | `soft` | `off`, `hard` (1 tap), `soft` (5), `high` (13). |
| `render.occlusion_resolution` | 1024 | Angular samples per light. |
| `render.occlusion_bias` | 1 | World units a point may exceed an occluder's far edge. |
| `render.occlusion_max_edges` | 4096 | Edges kept per light (nearest first). |

At most 16 lights are occluded per viewport, one map row each. Rows are
rebuilt only when the occluders, the light or its mask change.

## In the editor

- **Create > Lighting > Light Occluder** adds a footprint occluder object; a
  sprite's context menu has **Add Occluder**.
- Debug window / View menu **Collision & Occluders** outlines every occluder
  (yellow, tile outlines merged); a red cross marks a light standing inside one
  (it ignores that occluder).
- The **Occlusion** render view shows where the lights are blocked.
- The `occlusion` demo scene (after the wall shadows scene, **Tab**) has a torch,
  tree footprints, image occluders on a crate and barrel, and a door.

## Cost

A row for 256 edges and 1024 samples builds in about 0.1 ms (optimised build);
rows are cached until something they depend on moves, and the 64 KB map is
uploaded only when a row changed.
