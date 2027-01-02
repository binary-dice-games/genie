# 33_2d_shadows — height-aware, soft 2D shadows for sprites

Builds on [../07_rendering/DESIGN.md](../07_rendering/DESIGN.md) (passes,
lighting), [../28_unified_deferred_rendering/DESIGN.md](../28_unified_deferred_rendering/DESIGN.md)
(two-target G-buffer, no depth buffer, painter's order),
[../27_sprite_sorting/DESIGN.md](../27_sprite_sorting/DESIGN.md) (pivots, draw
order) and [../25_camera_parallax/DESIGN.md](../25_camera_parallax/DESIGN.md)
(layers as planes). Project-wide decisions are in
[../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

## 1. Purpose / Scope

Lights light but never shade: a tree and the ground behind it receive the
same light. This project lets lights **cast shadows** and sprites **cast** and
**receive** them, so a scene gains grounding and depth, with these goals:

- The author chooses **which lights cast shadows** and their reach
  (`light_component`), and **which sprites cast and receive**
  (`sprite_component`).
- **Shadow length follows the light's height**: a low light throws long
  shadows, a high one short ones; a light straight overhead throws almost
  none. Point lights use their floor pivot height (section 3.7, which
  replaced the pose `"depth"` first used here; spec/56_scene_grid removed
  `"depth"`); directional lights use `"elevation"`.
- **Shadows fall on other objects, not just the floor**, and follow the
  receiver's shape: a tree's shadow climbs a wall and bends where it meets the
  floor instead of lying flat across the wall's face (section 3.3).
- **Soft shadows** (penumbra), with a hard mode for cheap or retro looks.
- The "Lighting" debug view (illumination only) shows the shadows.

In scope: the new component field groups (lights, meshes, tilemaps), the
shadow pass, the lighting pass change, both SDL3 backends, debug views,
editor/MCP exposure through reflection, a demo scene and tests. Tilemaps cast
and stand as walls per map, not per tile (5.3).

Out of scope (section 9): per-tile shadow settings, particle shadows,
cross-layer shadows, self-shadowing, contact-hardening penumbra, polygon
occluders, baked shadows.

## 2. Reference: what Godot and Unity do

Both engines are summarized from their public documentation as known when this
was written; names are approximate and were not re-checked online.

**Godot 4.** `Light2D` has `shadow_enabled`, `shadow_color`, `shadow_filter`
(None / PCF5 / PCF13), `shadow_filter_smooth` (penumbra size) and cull masks.
Shadows come from **`LightOccluder2D`** nodes holding an authored
`OccluderPolygon2D`; a sprite casts nothing unless the author draws an
occluder for it. Occluders block rays *in the 2D plane*: the shadow is the
region behind the polygon as seen from the light, out to the light's range.
`Light2D.height` only affects normal-mapped shading, never shadow length.
Directional lights have a `max_distance` shadow range. Shadows are rendered
into a per-light shadow atlas and filtered at lookup.

**Unity (URP 2D renderer).** `Light 2D` has shadow strength, softness and
falloff and a target-sorting-layers filter. Casters are **`Shadow Caster 2D`**
components with an authored polygon (newer versions can use the renderer's
sprite silhouette, with a "self shadows" option). As in Godot, the light's
z-distance affects normal mapping only; shadows are planar occlusion, with a
softened silhouette mesh rendered into a shadow texture.

**What genie adopts.** Per-light shadow toggle, strength and softness; per-caster
toggle; a shadow pass into an offscreen mask that the lighting pass samples;
PCF/blur-style softening; the sprite's own silhouette as caster shape
(Unity's renderer silhouette), so no polygon has to be authored.

**Where genie deliberately differs.** Both engines treat shadows as flat planar
occlusion, so shadow length cannot depend on light height and a shadow cannot
climb a wall. The requirements here (height-dependent length, shadows on other
objects) need a **height model**, which section 3 defines.

## 3. Key Abstractions

### 3.1 The height model: upright cards on the floor plane

genie's scene is a plane at z = 0 (spec 28 section 3.4) and a point light sits
at its pose depth above it. Shadows extend that picture with one convention,
the oblique projection used by top-down/3-4 view art: **height is drawn as
screen-up**. A point at ground position `(x, y)` and height `z` appears at
screen `(x, y - z)` (world +y is down). Every sprite is then an **upright
card** standing on the floor:

- its **base point `B`** is its pivot (`sprite_component::pivot()`, the "feet";
  the same point that sorts it, spec 27);
- a texel at local offset `(u, z)` from the pivot (`u` along the object's
  world-space right axis, `z` along its up axis, both in world units, so
  scale and rotation apply) sits at height `z` above the floor;
- the card's **height** `H` is `"shadow_height"`, or, when 0, the part of the
  mesh above the pivot: `mesh height * pivot.y` in world units. Texels below
  the pivot (`z < 0`) are ignored by the shadow code.

A sprite whose `"ground_orientation"` is `"Flat"` is instead a decal **on** the
floor (rug, puddle, floor tile): `H = 0`, it never casts, it receives on the
floor plane.

**Screen-aligned casters.** The card is never turned toward the light: its
bottom edge is the sprite's bottom edge, so a shadow always starts where the
sprite stands, and only its upper part is skewed away from the light (the
classic fake 2D shadow). Lateral offset `u` is world x. A light shining along
the card (`a` horizontal) would flatten the shadow to a line, so shadow alpha
is multiplied by `smoothstep(0.05, 0.4, |a.y|)` and it fades out there.
*Receivers* are screen-aligned too: their card plane is `y = B_R.y`.

### 3.2 Projecting a caster texel onto a surface

A caster texel `(u, z)` is the 3D point `Q = (B + (u, 0), z)`. Its shadow is
`Q` carried along the sheared rays below onto a surface.

**Ground (z = 0), Point light `L = (Lx, Ly, Lz)`**, `Lz` = the light's
height (its floor pivot, section 3.7; clamped to at least 1). The exact perspective map `s = Lz / (Lz - z)` was
tried first and rejected: for a sprite as tall as, or taller than, a low light
near it, the rows blow up, hit the length cap together and collapse onto one
line, so the shadow no longer resembles the sprite. Instead the card is
**sheared**, like the shadow of a distant light whose elevation matches the
light's angle over the caster's base:

```
G(u, z)  = B + (u, 0) + z * (d / Lz) * a        // d = |B - L.xy|, drawn at screen G
```

The shadow of the texel's base is itself; the farther up the texel, the farther
the shadow lands beyond the base, along `a`. **A light twice as high gives half
the shadow length**, a light farther from the caster gives a longer one, and a
light directly above the caster (`d = 0`) throws no displacement. The shadow is
always the sprite's own silhouette, stretched. The lateral widening of true
perspective is dropped on purpose.

**Ground, Directional light** with horizontal travel `a` and elevation `e`
(the existing `"elevation"`: 0 horizontal, 90 vertical):

```
G(u, z) = B + (u, 0) + z * cot(e) * a           // clamp e to [1 deg, 90 deg]
```

**Receiver card plane `y = R.y`.** The same sheared ray, with `cot` the
horizontal travel per unit height (`d / Lz`, or `cot(e)`), stopped at that
plane instead of at `z = 0`:

```
travel = (R.y - B.y) / a.y
x'     = B.x + u + a.x * travel
z'     = z - travel / cot                      // drawn at screen (x', R.y - z')
```

Valid only for `travel > 0` (the plane is ahead of the caster) and `a.y` not
near 0. A receiver at a different `y` sees the same caster's shadow at a
different place and height: **the shadow is a property of the receiver's
surface, not a flat decal**. It joins the floor shadow because both use the
same rays.

A caster quad is cut into a few **strips** along `z` (4-16) and projected
strip corner by strip corner, which follows the soft length cap below. One
strip is exact, and used, where the projection moves points by an amount linear
in their height and opacity is the same along it: always on a receiver, on the
ground up to `M/2`, unless the shadow fades there or a part of the caster is
behind the receiver.

**Length cap and fade.** Ground shadow travel from the base is limited to the
light's `"shadow_max_length"` M by a soft cap: identity up to `M/2`, then a
smooth strictly increasing approach to `M`, so the rows of a tall card keep
their order instead of collapsing. Shadow alpha fades to 0 over the last 25% of
`M` and over the last 20% of `"shadow_range"` (the cut is never visible). The
cap is what keeps grazing lights (elevation near 0) finite.

### 3.3 Shadows on other objects: the draw-order shadow pass

The shadow mask must say, per screen pixel, how shadowed *the surface visible at
that pixel* is. That surface is the **topmost** one in painter's order, so the
shadow pass replays the geometry draw list (spec 28 section 3.1):

1. **Ground stamps (first).** For every shadow light and every caster in reach,
   stamp the caster's ground projection (3.2) into the light's mask channel.
   Stamps are unclipped and use `max` blending, so overlapping shadows of one
   light never darken twice.
2. **Upright cells in draw order.** For each upright cell `R` whose screen
   rect overlaps any stamp:
   a. **Erase**: draw `R`'s quad with its albedo alpha as coverage so the mask
      becomes `mask * (1 - coverage)` in every channel. `R` hides the floor
      behind it, so a floor shadow that lies behind a wall must not tint the
      wall.
   b. **Receive** (only if `"receive_shadows"`): for every caster `C` whose
      projection onto `R`'s card plane (3.2) overlaps `R`, stamp that
      projection, clipped by `R`'s own albedo alpha, with `max` blending.
      The clip is one extra texture in the stamp shader: `R`'s UV is an
      affine function of screen position (sprites are affine quads), so it is
      one extra vertex attribute pair, exact under interpolation.

Painter's order does the occlusion work: later objects erase what is behind
them, and a receiver's own shadows are written after its erase. A character
standing at the foot of a tree's shadow is shadowed exactly at the texels whose
ray to the light crosses the tree card; a wall behind it carries the shadow
at the wall's own height; floor behind the wall gets none.

The order only matters between cells that overlap on screen. The pass gives each
cell a level, one above the highest level of the earlier cells it overlaps, and
draws level by level: all erases, then all receiver stamps
(`spec/66_performance_and_cleanup_review/` LGT-2,
`spec/72_block_shapes_performance/` SHD-6). The number of draws follows the
longest chain of overlapping cells, not their count.
Within the stamps the order is free (`max` blending). One draw holds up to 16
textures (`render.batch_textures`): each quad names the slots of its caster and
receiver, as sprites do (`src/imgui/shaders/texture_slots.glsl`).

Cells that do not erase: floor-class cells (`"Flat"` sprites and tilemaps),
particles, text. A `Flat` tilemap receives floor stamps (its tiles are the
floor) and casts nothing. Every tile of an `Upright` tilemap is an upright
cell of its own (5.3), recorded in the tilemap's draw order. (Since
spec/56_scene_grid section 3.5 a tilemap is always floor; upright tiles are a
`TileSpriteComponent`, which casts and receives as described here for
`Upright` maps.)

### 3.4 The shadow mask and the lighting pass

- **Shadow mask** — one `RGBA8` target at **half** screen resolution
  (`render.shadow_scale`, default 0.5), cleared to 0 (lit). **One channel per
  shadow light**, so up to **4 shadow lights per viewport**
  (`kMaxShadowLights`); light `i` writes only channel `shadow_channel(i)` because
  its stamps output `vec4` with zeros elsewhere and `max` blending leaves
  other channels alone (no colour write mask needed, which GLES 3.0 supports
  but this avoids per backend plumbing). Erase uses blend factors
  `(ZERO, ONE_MINUS_SRC_ALPHA)`, which scale all four channels at once.
- **Selection.** Lights with `"cast_shadows"` in visible layers are ranked:
  Directional first, then by `intensity * luma(color)` descending, ties by
  object id (deterministic); the first 4 get a channel. The rest light without
  shadows and the Log panel warns once per session.
- **Lighting pass.** `gpu_light_uniform` already has two spare floats
  (`pos.w`, `dir.w`): they carry `shadow_channel` (-1 = none) and
  `shadow_strength`. The shader samples the mask once and scales each shadow
  light's whole contribution:
  `lit += color * intensity * ndotl * attenuation * (1 - strength * mask[ch])`.
  Ambient light is never shadowed, so shadow darkness is bounded by the
  ambient level — the artist's control over how black shadows get. Because
  the factor sits inside the light loop, the **"Lighting" debug view**
  (white albedo, illumination only) shows shadows with no extra code, and the
  composite stays one pass.
- With no shadow light the mask is a cached 1x1 zero texture and no extra
  pass runs: a scene without shadows renders exactly as before.

### 3.5 Soft shadows

Penumbra is a separable blur of the mask, done at half resolution:

- `"shadow_softness"` (world units, 0 = hard) is converted to mask pixels with
  the camera zoom and the mask scale. Light `i`'s blur radius is its own: each
  tap samples the four channels at four per-channel offsets, so lights with
  different softness need no extra passes.
- Two fullscreen passes (horizontal, vertical, 9 taps, Gaussian weights) run
  only when some selected light has softness > 0. Cost at 1080p: two
  960x540 passes of 36 fetches, well under the geometry pass in the demo
  scenes; it is measured in PLAN step 8.
- **Hard** shadows (softness 0) skip the blur and sample the mask bilinearly,
  so edges are anti-aliased by the half-resolution upscale; pixel-art projects
  that want crisp edges set `render.shadow_scale` to 1 and `"filter": "nearest"`
  stays honored by the stamp pass.
- Global switch `render.shadow_quality` (`"off"`, `"hard"`, `"soft"`, default
  `"soft"`; `genie::config`): `"hard"` forces softness 0, `"off"` disables the
  pass. Quality is a runtime setting, not a scene one, so low-end targets
  (wasm) can lower it without touching content.

*Not done here:* a physically right penumbra that grows with caster height
(contact hardening). Section 9 describes how to add it later.

### 3.6 Lights behind an upright sprite

An upright card shows the side facing down the screen, so a light whose floor
position is above the card's base `y` (or a Directional light travelling down
the screen) only reaches the hidden side. The geometry pass writes a third
`RGBA8` target, **facing**: `r` = height above the base in reference-plane
units, stored as `(h + 64) / 512` split over `r` (coarse, whole 1/255 steps)
and `b` (the remainder, so ~16 bits: a single 8-bit channel stepped every
~2 units and banded the lighting near lights); `g` = upright flag; `a` = coverage, the blend
weight (the other targets' alphas serve the same purpose for their own blend, so
none was free). The lighting pass rebuilds the base `y` and, for every
non-ambient light, multiplies visibility by
`1 - upright * (1 - b) * smoothstep(0, 0.4, t.y)`, `t` being the unit floor
direction in which the light travels to the base.

`b` is `render.backlight_strength` (default 0.15) for sprites and 0 for walls and
blocks. A figure lit only from behind would be a black shape, which reads as an
error; a wall must stay dark, or light would seem to pass through it. Sprites
therefore have codes of their own in `g`: 251, or 254 when judged at their own
occluder, next to 255 for walls.

The flag is set for mesh sprites and tiles of tilemaps that are `Upright` with
`"receive_shadows"` on (a tile's base is its card's, 5.3), while
`render.sprite_backlight` is true. Other tiles and particles write 0. Sprite
shaders write only albedo and normal, so their pipelines mask the third target
(`gpu_pipeline_desc::written_color_targets`); their pixels keep what is below.
No separate rule is needed for cast shadows: a backlit surface already gets
nothing from that light. *Rejected:* reusing the shadow mask (only 4 lights, and
the blur fringes it) and a second sprite pass (redraws, can drift out of step).

### 3.7 Where a Point light is

A light glows above the floor, so its screen position is not where it stands.
`light_component` `"floor_pivot"` (object-local offset, default `{0, 40}`) names
the floor point under it. `placement()` yields that point and the height (its
screen distance below the light, at least 1), and lighting, shadows and the
front/behind test (3.6) all use those. Pose depth no longer affects lights
(it still sorts sprites); scenes saved with only a depth get the default pivot.
Elsewhere in this document, a Point light's "depth" means this height.
Directional lights keep `"elevation"`: they have no position, and one 2D offset
cannot express both their azimuth (the object's rotation) and their angle. The Scene view draws a stem from the light icon to the
floor point.

## 4. Data Flow

```
render_viewport_deferred()
  collect lights                       + shadow_channel/strength per selected light
  build draw list + quad records       records keep (cell, vertices, albedo tex, class)
  geometry pass     2 targets          unchanged
  shadow pass       half-res, 1 target (only if a shadow light was selected)
      ground stamps -> [erase, receive stamps] per upright cell, in draw order
  blur H, blur V    half-res           (only if some softness > 0)
  lighting pass     1 target           + mask as sampler 2
  composite, overlays                  unchanged
```

## 5. Public API Contract

### 5.1 `light_component` (`"LightComponent"`, category "Shadows")

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"cast_shadows"` | bool | false | This light produces shadows. |
| `"shadow_range"` | float | 0 | Point only: casters farther than this from the light are skipped and shadows fade out over its last 20%. 0 = use `"range"`. Ignored for Directional (the view bounds it). |
| `"shadow_max_length"` | float | 128 | Cap on shadow travel (world units), bounds grazing lights. |
| `"shadow_strength"` | float 0-1 | 1 | How much of the light a shadow removes. |
| `"shadow_softness"` | float | 0 | Penumbra width in world units; 0 = hard. |

Height comes from existing data, not a new field: pose `"depth"` for Point
lights (replaced by the floor pivot in section 3.7; `"depth"` was removed by
spec/56_scene_grid), `"elevation"` for Directional ones. Accessors follow the cached-field
pattern of `light_component.hpp`: `casts_shadows()`, `shadow_range()`,
`shadow_max_length()`, `shadow_strength()`, `shadow_softness()`. Ambient lights
ignore all five.

### 5.2 `sprite_component` (`"SpriteComponent"`, category "Shadows")

It lives on `sprite_component`, not on an animation component,
because every drawn thing (sprite, animated sprite, video) has one, and the
pivot and height the model needs are already its data.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"cast_shadows"` | bool | false | The object projects a shadow (its albedo alpha silhouette). |
| `"receive_shadows"` | bool | true | The object is darkened by shadows that fall on it. |
| `"ground_orientation"` | enum `Upright`/`Flat` | `Upright` | `Upright` = standing card (3.1); `Flat` = decal on the floor, never casts. |
| `"shadow_height"` | float | 0 | Card height in world units; 0 = auto (mesh height above the pivot). |

Defaults keep existing scenes unchanged (casting is off); `receive_shadows`
defaults on so that enabling a light's shadows shades the whole scene
without per-object edits. The silhouette is the *drawn* image's alpha: the
current animation frame, video frame, or atlas image. A sprite
shader does not alter it.

### 5.3 `tilemap_component` (`"TilemapComponent"`, category "Shadows")

(Since spec/56_scene_grid section 3.5 `"ground_orientation"` is gone from
tilemaps: a `TilemapComponent` is floor, and what this section says of
`Upright` maps applies to `TileSpriteComponent`.)

The same four fields as 5.2, set once for the whole map: either every tile
is a wall or every tile is floor. Walls and floor go on separate tilemaps.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"cast_shadows"` | bool | false | Every tile of an `Upright` map projects a shadow (its image's alpha silhouette, current animation frame). |
| `"receive_shadows"` | bool | true | Shadows falling on the tiles darken them. |
| `"ground_orientation"` | enum `Upright`/`Flat` | `Flat` | `Flat` = floor (the previous behaviour); `Upright` = every tile is a standing card. Removed by spec/56_scene_grid 3.5: tilemaps are floor and `TileSpriteComponent` holds upright tiles. |
| `"shadow_height"` | float | 0 | Card height of every tile in world units; 0 = the tile image's height. |

**Tile cards.** A drawn tile of an `Upright` map is the card of 3.1 with its
base `B` at the **bottom-centre of the tile's image rect** (spec 30 6.5: the
bottom edge of its cell),
lateral extent the image width and height the image height. A wall drawn as
a row of tiles is a row of adjacent cards, so its shadow is continuous; a
wall running up the screen is a stack of cards at different `y`, and the
cards in front receive the shadows of those behind (3.3). Each tile has its
own identity (`shadow_caster::part`, `tile_shadow_part()`), so tiles of one
map shadow each other but a tile never shadows itself. Casters come from the
same quad-tree reach query as sprites, expanded to the tiles of the chunks
found; receivers are the drawn tiles. A `Flat` map adds no receiver
records unless it opts out of receiving (then its tiles erase the floor
shadow, like a non-receiving sprite).

**Buildings** (`spec/75_buildings/DESIGN.md` section 4.7) cast their picture as a
card that turns with the light (`shadow_caster::picture`).

### 5.4 Rendering interfaces

| Surface | Change |
|---|---|
| `gpu_pipeline_desc` | `blend_mode` enum `{None, Over, Max, Erase}` (`Over` is spec 28 3.3's). |
| `gpu_pass_desc` | New `slot` (default 0): passes of one shape with different slots get separate targets (mask = 1, blur = 2 and 3). |
| `gpu_light_uniform` | `pos.w` = shadow channel, `dir.w` = shadow strength (no size change). |
| lighting shader | Third sampler (set 2 binding 2): the shadow mask. |
| New shaders | `shadow_stamp.vert.glsl` with `shadow_stamp_ground.frag.glsl`, `shadow_stamp_receive.frag.glsl` and `shadow_erase.frag.glsl` (one shared vertex format), `shadow_blur.frag.glsl` (uniform block `ShaderUniforms`), each with a hand-ported `sdl3_gl` copy (spec 07 "Shaders"). |
| `viewport_debug_view` | New `shadow_buffer` (the mask as RGB). `lighting` unchanged but now shows shadows. |
| `src/render/shadow_projection.hpp` | Pure functions of section 3.2, no GPU dependency (testable). |
| Config | `render.shadow_quality`, `render.shadow_scale`, `render.shadow_max_casters`. |

## 6. Design Decisions

### 6.1 Cards with heights instead of occluder polygons

Godot and Unity's planar occluders cannot make shadow length depend on light
height and give no meaningful shadow on a wall, which are this project's two
headline requirements. A height model needs only data genie already has
(pivot, mesh size, light pose depth) plus one override field, and reads the
sprite's own alpha as the shape, so nothing has to be authored for a sprite to
cast a good shadow.

*Rejected: authored `OccluderPolygon2D`-style polygons.* Right for top-down
level geometry, but an authoring cost per sprite with no height. Kept as
section 9 future work for non-sprite casters.

*Rejected: a per-pixel height target and screen-space ray marching.* Spec 28
removed per-pixel depth on purpose, both G-buffer targets are full, and a
zero-thickness card is easily stepped over by a marcher (light leaks), which
would need thickness hacks. The card-projection model is analytic.

*Rejected: a drop-shadow ellipse under each sprite.* Cheap, but ignores the
light entirely. A "blob" style could still be offered later as a cheaper
`"shadow_style"`.

### 6.2 Screen-aligned, skewed casters

Rotating the card to face the light (a Y-axis billboard) and true perspective
projection were both built first and rejected on sight: the rotated base no
longer matched the sprite's feet, and perspective smeared tall sprites near low
lights. The skew keeps the base attached and the silhouette readable; its one
degenerate case (light parallel to the sprite) is handled by fading.

### 6.3 Shadows per receiver surface, drawn in painter's order

Computing one flat floor shadow and drawing it over everything was the
rejected "flat look". Computing per surface, in draw order, means the shadow
mask has the same occlusion rules as the picture. The costs are one erase quad
per upright cell touched by a shadow and one stamp per `(caster, receiver)`
pair, batched into draws as above. Both are bounded by culling (section 7)
and the pair count by `render.shadow_max_casters`.

Most pairs cast nothing, so they are rejected before the caster is projected
strip by strip. A grid per light holds, for each caster, the ground its
shadow can cross a card's feet line on, whichever way the caster faces; a
receiver looks only at the casters of the cells its own line, which can also run
in any direction, passes. For each of those, the direction and the four
corners of the card (or block face) shadow decide: behind the card, faded out,
or outside the card. These tests are exact, so the mask is the same as without them.

### 6.4 Mask per channel, half resolution

One RGBA8 target serves four lights with no per-light render pass and no
`colour write mask` plumbing. Half resolution is the standard trade for
shadow masks (the edge is blurred or smoothed anyway) and quarters the
fill/blur cost. Four lights is a design limit, not a technical one:
a second mask would raise it to eight (section 9).

### 6.5 Soft by blur, hard by skipping it

A uniform blur is not physically exact (real penumbrae widen with distance
from the caster) but reads as soft light in 2D, costs two cheap passes and
needs no shadow-map machinery, so "support both if soft is costly" does not
arise: soft is cheap enough to be the default and hard is its zero setting.

### 6.6 Tile casters per map, as screen-aligned cards

Tiles reuse the sprite card instead of the long-wall caster (a base segment
extruded to a height) once proposed in section 9. The card needs no new
projection or shader, and adjacent cards already read as one wall. Its error
is a wall running up the screen, whose top face a long-wall caster would
shadow as one block; a stack of cards gets close enough at the cost of one
caster per tile, bounded by `render.shadow_max_casters`.

The setting is per map, not per tile in the `.tileset`: maps are already
split by purpose (floor, walls, decoration), so one switch on the component
covers them without a tileset format change or rebake. A per-tile height
property stays future work (section 9).

## 7. Constraints and Invariants

- The geometry pass is unchanged: two targets, no depth. Shadows add passes,
  not attachments.
- A viewport with no selected shadow light runs the exact previous frame
  (no extra pass, no extra draw).
- Casters and receivers interact only **within one layer** (a layer is a
  parallax plane, spec 25); the light's position is converted into the
  caster's layer space with the same mapping spec 25 section 6.6 uses for
  lighting.
- Per frame, per shadow light, only casters whose shadow can reach the view
  are processed: a bounding test of `B +/- (width, H, max length)` against the
  light's reach (`shadow_range` or the view rect) and the visible rect, using
  the layer quad tree; at most `render.shadow_max_casters` (default 256) per
  light, with one warning on overflow. A lamp keeps the nearest ones, a sun
  those nearest the middle of the view (where its object stands means nothing).
  Faces of blocks have their own limit, 16 times as high, and a block is kept
  whole or not at all.
- No self-shadowing: a caster never shadows its own card (3.3b skips `C == R`).
- Shadow output is deterministic: lights and casters are processed in a
  fixed order (score then object id; draw order).
- Both backends produce the same mask; each step lands on both
  (`sdl3_gpu`, `sdl3_gl`).

## 8. Testing strategy

- **Pure math** (`shadow_projection`, no GPU): ground length equals
  `d * H / (Lz - H)` for a point light and `H / tan(e)` for a directional one;
  doubling `Lz` roughly halves a point shadow; a light overhead gives zero
  displacement; length cap and fade; receiver-plane projection drops rows with
  `lambda <= 0`; the shadow direction is stable at `d == 0`.
- **Component tests** (`src/scene/tests`): defaults, round trip, clone, field
  attributes, accessors (mesh and tilemap fields).
- **Tile cards** (`test_shadow_pass_gl.cpp`, no GPU): base at the image's
  bottom-centre, height and `"shadow_height"`, `Flat`/off never cast, distinct
  parts per tile.
- **Recording-renderer tests** (`src/imgui/tests`): no shadow light means no
  shadow pass; one light means a half-size single-target pass with the stamp,
  erase and blend modes in the expected order; the fifth shadow light is
  unshadowed with one warning; blur passes appear only when softness > 0;
  `quality = off` removes the pass. Tilemaps (`test_tilemap_render.cpp`): a
  `Flat` map never casts; an `Upright` casting map adds the pass with ground,
  erase and tile-on-tile receive stamps and writes the upright facing flag; a
  single tile never receives its own shadow.
- **Screenshot tests** (`tests/test_demo_lighting.cpp`, both backends, via the
  automation readback; `GENIE_DEMO_SCREENSHOT_DIR` keeps PNGs): lit versus
  shadowed pixel behind a caster; shadow shorter under a higher light;
  shadow on a wall at the wall's height and **absent** from the floor behind
  the wall; `receive_shadows = false` pixel unchanged; `cast_shadows = false`
  casts nothing; soft edge has a monotonic ramp wider than the hard one; the
  Lighting debug view is darker in the shadow.
- Existing lighting tests (`tests/test_demo_lighting.cpp`) must pass
  unchanged: no component sets a shadow field there.

## 9. Future work

- **Per-tile shadow settings**: a per-tile `"shadow_height"` (or
  floor/wall) property in `.tileset`, so one tilemap mixes floor and wall
  tiles (spec 30); today the setting is per map (5.3, 6.6). A long-wall
  caster (a base segment extruded to a height) would shadow walls running up
  the screen as one block instead of a stack of cards.
- **Particle shadows** (a blob under particles) and **cast-only** sprites.
- **More than 4 shadow lights** with a second mask target.
- **Contact-hardening penumbra**: the atlas toolchain bakes pre-blurred
  silhouette levels (alpha in RGBA channels of a `.shadow` page); the stamp
  shader picks the blur level by texel height `z`, so a shadow is sharp where
  it touches the caster and soft farther away, without a screen blur.
- **Polygon occluders** (Godot/Unity style) for non-sprite casters: done as light occlusion, [spec/50_light_occlusion/DESIGN.md](../50_light_occlusion/DESIGN.md) (it blocks light on the ground; these height-based shadows are unchanged).
- **Cross-layer shadows** and **self shadows** (a tall sprite shading its own
  lower half).
- **Blob/drop shadow style** as a cheaper alternative to projected shadows.
