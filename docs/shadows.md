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

**Place a Point light with its Floor Pivot.** Put the object where the light
glows (the flame) and set **Floor Pivot** to the offset down to the floor under
it, such as `(0, 40)`. That floor point decides which sprites the light is in
front of, and the distance is its height. The Scene view draws a stem from the
light's icon to the floor marker. A new light stands 40 units above its floor
point. An object's pose **Depth** no longer affects lights (it still sorts
sprites).

**Shadow length follows the light's height.** A Directional light's height is
its **Elevation** (low sun,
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

## Lights behind a sprite

An upright sprite shows the side facing down the screen, so a light **higher on
screen than the sprite's base** is behind it and does not light it. This holds
for every Point and Directional light, with or without Cast Shadows, and fades
in as the light moves behind. Ambient light is unaffected.

It applies to mesh sprites with **Receive Shadows** on and **Shadow Surface**
`Upright`. Turn either off for a sprite that should be lit from every side, for
example a flame. (A torch light with a Floor Pivot at the torch's base lights
its own torch.) Tilemaps, particles and
sprites with a custom material shader are not affected.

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
| `render.sprite_backlight` | `true` | Lights behind an upright sprite do not light it. |

## Debug views

**Lighting Only** shows the illumination including shadows; **Shadow Buffer**
shows the mask itself (one colour channel per shadow light). Both are in the
Scene view's render-mode dropdown.
