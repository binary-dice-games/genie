# Shadows

genie draws 2D shadows for sprites: a light throws the silhouette of every
sprite that casts, the shadow is longer when the light is lower, it falls on
other sprites at their own height (up a wall, across a character), and it can
be soft. The design is in
[spec/33_2d_shadows/DESIGN.md](../spec/33_2d_shadows/DESIGN.md).

## Turn shadows on

1. On a **Light Component** (Point or Directional), tick **Cast Shadows**.
2. On each **Mesh Component** whose sprite should throw a shadow, tick **Cast
   Shadows**. Trees, characters and props usually do; the ground does not.
3. Set the ground, rugs, puddles and other floor decals to **Shadow Surface:
   Flat**. A `Flat` sprite never casts and receives shadows on the floor plane.
   Everything else is `Upright` (the default): a card standing on the floor at
   its pivot.

Nothing else changes: with no light that casts shadows the scene renders exactly
as before.

## How a sprite is treated

An `Upright` sprite is a vertical card standing on the floor at its **pivot**
(its feet). Its **height** is the part of the mesh above the pivot, or
**Shadow Height** when that is not 0. Put the pivot at the feet (the atlas
`.meta` pivot, or the mesh pivot `(0.5, 1)`) so shadows start where the sprite
stands. Shadows follow the sprite's own alpha, including the current animation
frame.

## Light properties

| Field | Meaning |
|---|---|
| Cast Shadows | The light produces shadows. Ambient lights cannot. |
| Shadow Range | Point lights: casters farther than this are ignored and shadows fade near it. 0 uses **Range**. |
| Shadow Max Length | The longest shadow, in world units (default 128). Bounds the shadows of low lights. |
| Shadow Strength | 0-1: how much of the light a shadow removes. Ambient light is never shadowed, so it sets how dark shadows get. |
| Shadow Softness | Penumbra width in world units. 0 = hard edges. |

**Shadow length follows the light's height.** A Point light's height is its
object's pose **Depth**; a Directional light's is its **Elevation** (low sun,
long shadows). A light twice as high throws half the shadow; one directly
overhead throws almost none. The shadow is always the sprite's own silhouette,
stretched away from the light in proportion to its height and to the light's
distance. Its base stays on the sprite's base and only the top is skewed. When a
light is level with a sprite on screen (directly left or right of it), the
shadow would be a flat line, so it fades out.

## Sprite properties

| Field | Meaning |
|---|---|
| Cast Shadows | The sprite throws a shadow (default off). |
| Receive Shadows | Shadows falling on the sprite darken it (default on). |
| Shadow Surface | `Upright` (a standing card) or `Flat` (a floor decal that never casts). |
| Shadow Height | Card height in world units; 0 = mesh height above the pivot. |

## Limits

- At most **4** lights per viewport cast shadows: Directional first, then the
  brightest. The others light without shadows (one warning in the Log panel).
- Shadows are computed between objects in the same layer, and are meaningful on
  layers with `camera_distance` 1.
- A sprite does not shadow itself. Tilemaps receive floor shadows but do not
  cast them; particles neither cast nor receive.
- A **Flat** sprite that sits visually in front of an upright one is treated as
  on the floor: mark only real floor decals `Flat`.

## Settings

`genie.json` (`genie::config`):

| Key | Default | Meaning |
|---|---|---|
| `render.shadow_quality` | `"soft"` | `"off"`, `"hard"` (ignores Shadow Softness) or `"soft"`. |
| `render.shadow_scale` | `0.5` | Shadow mask resolution relative to the viewport (0.125-1). |
| `render.shadow_max_casters` | `256` | Casters kept per light and layer (nearest first). |

## Debug views

**Lighting Only** shows the illumination including shadows; **Shadow Buffer**
shows the mask itself (one colour channel per shadow light). Both are in the
Scene view's render-mode dropdown.
