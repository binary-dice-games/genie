# 50_light_occlusion — occluders that block light

Builds on [../33_2d_shadows/DESIGN.md](../33_2d_shadows/DESIGN.md) (shadow
lights, the mask, the lighting-pass hook), [../28_unified_deferred_rendering/DESIGN.md](../28_unified_deferred_rendering/DESIGN.md)
(the lighting pass), [../49_fake_perspective/DESIGN.md](../49_fake_perspective/DESIGN.md)
(the ground plane and the lighting pass's ground reconstruction),
[../30_tilemaps/DESIGN.md](../30_tilemaps/DESIGN.md) (tile properties, collision
chunks), [../27_sprite_sorting/DESIGN.md](../27_sprite_sorting/DESIGN.md) (image
pivots, atlas `.meta`) and [../25_camera_parallax/DESIGN.md](../25_camera_parallax/DESIGN.md)
(layers as planes). Project-wide decisions:
[../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

## 1. Purpose / Scope

Spec 33 shadows answer "what does a *tall thing* throw on the ground": length
follows the light's height, and a wall's shadow is as long as the wall is
tall. They cannot answer "**light must not cross this wall**": a torch in one
room must not light the next room, whatever the wall's height. That is what
Godot's `LightOccluder2D` does, and what this project adds:

- **Occluders** are shapes lying in the ground plane. A light does not reach
  any ground point whose straight line to the light crosses an occluder.
- **Sprites** become occluders (a footprint under their feet, the outline of
  their image, or a hand-drawn polygon) and **tilemaps** become occluders
  per tile (a tile property, like `collision`), so a wall painted on a tilemap
  blocks light with no per-wall authoring.
- Occlusion is **independent of spec 33**: a light may use either, both, or
  neither. With no occlusion light the frame is exactly the previous one.
- Works in the editor and game, on both SDL3 backends, under fake perspective
  (spec 49) and on every tilemap orientation.

In scope: `OccluderComponent`, tile and map occluder settings, the light
fields, the per-light visibility map, the lighting-pass change, editor
overlays and gizmo, tests, docs. Out of scope (section 9): occluder height
(finite shadow length), partial transparency, cross-layer occlusion, a
line-of-sight query API, baked light maps.

## 2. Reference: Godot

Summarized from the Godot 4 documentation for `LightOccluder2D`,
`OccluderPolygon2D` and "2D lights and shadows" (read for this project).

- `LightOccluder2D` (a `Node2D`) holds an **`occluder`** (`OccluderPolygon2D`,
  required), an **`occluder_light_mask`** (default 1: it casts shadows only for
  lights whose *Shadow > Item Cull Mask* shares a bit) and `sdf_collision` (the
  occluder joins a signed distance field for custom shaders; not adopted).
- `OccluderPolygon2D`: **`polygon`** (points), **`closed`** (default true: a
  closed polygon occludes light from any direction; an open one "only at its
  outline's direction", i.e. a zero-thickness wall) and **`cull_mode`**
  (`Disabled`, `Clockwise`, `CounterClockwise`: which side of the outline
  casts).
- `Light2D`: shadows are opt-in (`Shadow > Enabled`), have a `Color` (default
  black; alpha = strength), a `Filter` (None, PCF5, PCF13) and `Filter Smooth`.
  Shadows are computed from the light's centre, at viewport pixel resolution,
  and appear only inside the light's area. A directional light's shadows are
  infinitely long; `Max Distance` bounds which casters count.
- Occluders "can be part of a `TileMapLayer`" (a per-tile occlusion layer with
  its own light mask).
- The docs do not state the algorithm. Godot renders occluders into a
  per-light shadow map and filters it in the light shader.

**What genie adopts:** opt-in per light, occluder shapes in the ground plane,
`closed` / `cull_mode` / light masks, filtered per-light shadow lookup,
tile occluders, directional `Max Distance` as a bound.
**What differs:** shapes are authored, traced *or derived* (footprint, tile
cell, collision shape) so the common wall needs no polygon; the lookup is by
ground position, which is what makes fake perspective and upright sprites work
(3.4); soft edges widen with distance from the occluder (contact hardening,
3.5).

## 3. Key Abstractions

### 3.1 The occlusion model: rays in the ground plane

Everything is in **ground-plane world units**, the space spec 33 and spec 49
already use for light positions (`light_component::placement()`) and the
lighting pass's reconstructed position. For a Point light `L` (its floor
point) and a ground point `P`, `P` is **occluded** if the segment `L->P`
crosses an occluder *and* `P` lies beyond that occluder's far side. Height does
not enter: an occluder is infinitely tall (a wall); a short crate that should
leave long, finite shadows is spec 33's job (section 3.8).

An occluder is a list of **edges** (segments) in world space, each with its
polygon id and orientation. Per polygon:

- **Closed**: normalized to one winding at build time (clockwise on screen,
  +y down), so an edge's outward side is known. A ray crosses an edge
  entering the polygon (travelling against the outward normal) or leaving it.
- **Open**: a polyline of zero thickness; a crossing both enters and leaves
  at once.
- **`cull_mode`** applies to **open outlines only** (a one-way screen): it drops,
  per light, the segments whose outward side faces away from (`Clockwise`) or
  toward (`CounterClockwise`) the light, the outward side being the right-hand
  normal `(e.y, -e.x)` of the segment `a -> b`. Closed polygons ignore it:
  dropping one face of a solid would unpair its enters and exits (the
  Inspector says so). `Disabled` is the default.

**Interior is lit.** Per ray the visibility map stores the first **enter** and
the first **exit** of the first solid interval (3.3). A ground point nearer than the exit is
*not* occluded, so a wall tile, a crate or a footprint is lit on its own
surface and the lit side of a wall looks right; only what lies beyond the exit
is dark. (Sprite art over an occluder is a ground point inside it; shrinking
the polygon to hide the art is not needed.) A small bias (`render.occlusion_bias`,
default 1 world unit) keeps points exactly on the exit edge lit, which is where
an upright wall's base sits (3.4).

**A light inside an occluder ignores it.** Polygons whose area, grown by the
bias, contains the light's floor point are skipped for that light. A torch
hanging on a wall, a lantern carried by a character with an occluder, or a
light standing in a doorway frame still lights outward. Open polylines have
no inside.

### 3.2 Occluder sources

#### `OccluderComponent` (sprites, any object)

A component on any object; its shapes are transformed by the object's world
transform (scale and rotation apply). `source` selects the shape:

| `source` | Shape (ground plane) | Use |
|---|---|---|
| `Footprint` | A rectangle `"footprint_width"` x `"footprint_depth"` **centred on the object's floor point** (the pose's `"sort_offset"`, spec 49 3.9). Width 0 = the sibling sprite's drawn width. | `Upright` sprites: trees, statues, characters, doors. The sprite stands in the middle of its footprint, so it lights normally. |
| `Image` | The shown image's **occluder** (3.2.1): a box or circle drawn on the image in the atlas sprite preview, in image pixels, mapped through the image's pivot and read as a *top view* of the ground. A circle becomes a 24-gon, so a stretched sprite stretches it. | Anything whose blocking shape is not a plain footprint: the foot of a wall, a round well, a crate seen from above. Animated sprites follow their frames. |
| `Auto` (default) | `Image` when the shown image has an occluder, else `Footprint`. | Drop the component on a sprite and it works. |

There is no free-form polygon or line source: nobody types coordinates.
Other shapes are tile occluders (3.3) or several child objects.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"enabled"` | bool | true | Switch (scripts toggle a door). |
| `"source"` | enum `Auto`/`Footprint`/`Image` | `Auto` | See above. |
| `"light_mask"` | int (bit mask) | 1 | Godot's `occluder_light_mask`: casts only for lights sharing a bit with their `"occlusion_mask"`. |
| `"footprint_width"` | float | 0 | `Footprint` width, world units; 0 = sprite width. |
| `"footprint_depth"` | float | 8 | `Footprint` thickness along the ground's y axis. |

One component holds one shape. An object with several shapes uses child
objects (an object holds one component of each type). An object with neither
a footprint width nor a sprite occludes nothing.

##### 3.2.1 Image occluders (atlas `.meta`)

An atlas image may carry one **occluder** in image pixels, stored exactly
like a collider (spec 27 3.7): a `"occluders"` array in the atlas `.meta`
with the entries of `"colliders"` (`{"image": "name", "box_px": [x, y, w, h]}`,
`"circle_px": [cx, cy, r]` or `"none": true`, matched most specific first),
baked as the same record as the collider (`occluder` of `atlas_image_entry`).
It is edited like the collider: the Inspector's sprite section has a **Light
Occluder** dropdown (None / Box / Circle) and the sprite preview shows the
shape in yellow with draggable corner or centre/rim handles, one drag = one
undoable `.meta` edit. A **Fit Occluder To Opaque Pixels** button sets the box
to the bounds of the image's opaque pixels (editor-side alpha tracing, 0.5
threshold; the runtime never reads pixels). The shape is the object's
footprint on the ground, so a wall's foot is the lower strip of its image.
Rejected: free-form polygons and open lines (they need typed coordinates or a
point-by-point editor), and tracing alpha at load (keeps CPU copies of images
and hides what the author gets).

#### Tilemaps: the tile property `occluder`

A tile gets the property `occluder` (beside `collision`, spec 30 5.3):

| Value | Shape |
|---|---|
| `None` (default) | Nothing. Existing tilesets are unchanged. |
| `Full` | The whole cell, in the ground plane. |
| `Collision` | The tile's collision polygons (`tilemap_chunk_collision()`: `Full`, ramps, the `Sprite` collider). Walls authored for physics block light with no extra work; a tile can also collide without blocking (a fence) or block without colliding (a window pane). |

`TilemapComponent` (category "Occlusion"):

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"occlusion"` | bool | true | The map's occluder tiles are active. Tiles default to `None`, so a map is inert until a tileset opts in. |
| `"light_mask"` | int | 1 | As on `OccluderComponent`. |

**Geometry** is built per chunk, like collision and cached with it
(dirty on tile edits, animation-page switches and mirroring, spec 45):

1. Collect the occluding cells of the chunk. (The "light inside" test needs
   closed loops, so a chunk's outline is closed on its own; neighbouring
   chunks' outlines touch at the seam and the row sweep merges them, 3.3.)
2. `Full` cells merge into rectangles by the greedy row-run rule of
   `tilemap_chunk_collision()`.
3. **Shared edges cancel** within the chunk: edges are keyed by their integer
   endpoints in cell coordinates; an edge present with both orientations (two
   adjacent occluding cells) is removed. Collinear neighbours then merge. The result is
   the outline of each connected blob: a long wall is four edges, not four per
   tile, and there is no seam a ray could slip through.
4. Polygons are in the tilemap's local space; the map's transform applies at
   query time (so a moving tilemap, e.g. a ship, works with no rebuild).

Under fake perspective the cell grid lies in the ground plane, so the
footprint of a wall tile is its cell; the drawn wall may reach up the screen
into the cell above, which is how collision already treats it (spec 30, 49
3.4). A wall two tiles tall that must block both cells paints the occluder on
the lower one and uses `None` on the upper.

### 3.3 The visibility map (per light, CPU-built)

Each occlusion light gets one row of a **visibility map**: a texture `N x R`
(`N` = `render.occlusion_resolution`, default 1024 angular samples; `R` = 16 =
`kMaxLights`, so every light in the frame can have a row). Rows are built on the
CPU by a pure function (`src/render/occlusion_map.hpp`, no GPU dependency, so it
is unit-testable like `shadow_projection.hpp`) and uploaded with
`update_dynamic_texture()` as RGBA8. Why the CPU and not a GPU pass: both
backends need the same result, the geometry is already CPU-side (spec 28), no
new shader pipeline or render target is added, and the cost is small (below).

**Point light.** For sample `k` (angle `a_k = 2 pi (k + 0.5) / N`), shoot the ray
from `L`. Over the edges in reach (3.6) that cover the ray's angle:
`enter_k` = the first entry into solid and `exit_k` = where that solid ends
(equal to it for open polylines), or "none". Every crossing is recorded with
its distance and kind (enter, leave, open), the crossings of a sample are
sorted, and a depth counter over them finds the first solid interval, so
**overlapping and touching shapes union** (a gap under 0.01 units between a
leave and an enter counts as touching, which hides tile-chunk seams); a leave
at depth 0 is ignored. Each edge is intersected analytically only for the angular
samples it spans (computed once per edge from its end angles), so the cost is
`sum(span of edge in samples)`, not `N x E`. A wall 100 units away spanning
50 units costs ~100 samples. A 256-edge scene is about 10^4-10^5 operations
per light, and a **static scene costs nothing**: a row is rebuilt only when
its cache key changes (light pose and range, `"occlusion_mask"`, and the hash
of its edges, 3.6); only the rows that changed are uploaded. A row
belongs to its light (`occlusion_light::id`): it keeps it while other lights
come, go or are reordered, so their rows are not rebuilt (spec/66 LGT-4).

**Directional light.** Rays are parallel. Row `k` is indexed by the
perpendicular offset `s_k` across the view's ground-plane bounds (spec 49
`visible_rect()`, bounding box of the trapezoid under tilt), and distances are
measured along the light's travel direction from a start line placed
`"occlusion_max_distance"` (Godot's `Max Distance`, default 1024 world units;
a field on the light) upstream of the view. Occluders farther upstream are
ignored.

**Encoding.** Distances are normalised by the light's reach `R` (Point: its
`range`, floor-distance included; Directional: view extent plus max distance)
and stored as 16-bit fixed point in RGBA8: `rg` = enter, `ba` = exit, where
`0xFFFF` means "none". A light whose reach is 1000 units resolves 0.015 units.
RGBA8 is used because `update_dynamic_texture()` already exists on both
backends; no float-texture or filtering requirement (and GLES 3.0 has none to
meet).

**Layers.** A light sees only occluders of its own layer, like spec 33
(constraint 7); the light is converted to the occluder layer's space with the
same mapping.

### 3.4 The lighting pass

The lighting shader already reconstructs, for every pixel, a **ground world
position**: for a flat pixel from the homography inverse (spec 49 3.6), for an
upright pixel the **ground point of its base** ("an upright pixel's ground base
is found in closed form", 49 3.6, and spec 33 3.6). Occlusion samples the
visibility map **at that ground point**, so:

- a character behind a wall is dark from head to feet (its base is behind the
  wall) and a tree trunk's whole card is lit or dark as one;
- the same code is right in orthographic, tilted and isometric views, with no screen-space stamping, no draw-order replay and no erase pass
  (spec 33 3.3 needs those because the mask is in screen space);
- a wall's own face is lit when the light is in front of it (its base is on
  the near edge, inside the bias) and, when the light is behind, is already
  handled by spec 33 3.6's backlight test.

**A card wider than its own occluder** (a tree over its trunk footprint) is
judged at the occluder's centre x for every column: column by column, the
canopy would fall in its own trunk's shadow in vertical bands. The geometry
pass marks such cards (facing `g = 254/255`) and stores the column's offset
from that x in `b`, in place of the fine height. A card no wider than its
occluder, and every tilemap tile, is still judged per column. Sight (spec 52)
samples the same point.

Per light with a row (`occlusion_row >= 0`):

```
d     = P - L;  dist = length(d);  a = atan2(d.y, d.x)
f     = a / (2 pi) * N - 0.5;  k0 = floor(f);  w = fract(f)      // wraps at N
vis_k = dist <= exit_k * reach + bias                            // exit "none" -> 1
vis   = mix(vis_k0, vis_k1, w)               // filter the comparison, not the depth
light *= 1 - occlusion_strength * (1 - vis)
```

It sits inside the existing light loop beside spec 33's mask factor, so
**ambient light is never occluded** and the **Lighting debug view** shows the
result with no extra code. `texelFetch` on the RGBA8 map; no sampler filtering.
Directional lights compute the perpendicular offset and along-travel distance
instead of the angle. `gpu_light_uniform` gains the row index, the strength,
the softness and the reach, plus the directional frame (origin, travel, lateral
range): the struct grows from 64 to 112 bytes (`kMaxLights` stays 16). The
row is stored as `row + 1` so a zeroed light is "not occluded". The lighting
shader gets one more sampler (the map); with no occlusion light a 1x1 "none"
texture is bound and the code path is skipped by a per-light `occ.x > 0` test.
The sampling point is the pixel's **ground position**: an upright pixel's base
`(world_x, base_y)`, any other pixel's `world_xy`.

### 3.5 Soft edges: contact hardening

`"occlusion_softness"` is the light's **source radius** in world units (0 =
hard, the Godot "Filter: None" look, good for pixel art). With a source of
radius `r`, the penumbra behind an occluder grows with the distance from it:
width at `P` is `w = r * (dist - enter) / enter` (similar triangles; `enter` is
the stored near hit). A blocker search (5 taps) finds `enter`; the shader turns `w` into an angular half-width
`w / dist` and takes 5 comparisons at fixed fractions of it (Godot's PCF5),
averaging them. For a Directional light the penumbra is `softness` world
units per 100 units travelled behind the occluder; `render.occlusion_quality` selects `"hard"` (1 tap),
`"soft"` (5 taps, default) and `"high"` (13 taps, Godot's PCF13), `"off"`
disables the whole feature. The same filtering hides the angular quantisation of the map. Sharp where the
shadow touches its occluder, soft far away, which is how the real thing
looks, and it costs nothing in the CPU build (the map stores plain hits).
The spec 33 screen-space blur is unaffected.

### 3.6 Gathering occluders and what a light queries

**Implemented as a kept list of shapes per layer, without a spatial
structure** (the plan's quad-tree and revision counter were dropped: a layer
holds few occluders, a query only tests each shape's bounds, and re-sorting a
tree for moving occluders would cost more than it saves).
`gather_occluder_edges(layer, bounds, out, first_id)`
(`src/scene/occluder_index.{hpp,cpp}`) walks the layer's `OccluderComponent`s
and tilemaps and appends the edges of every shape whose bounds intersect
`bounds`:

- a component's edges come from its world transform and the shown image;
- a tilemap's outlines are cached per chunk and rebuilt when the chunk's
  revision or the tileset changes; each chunk outline is closed on its own,
  and the row sweep merges touching chunks;
- `hash_edges()` of the gathered list, with the light's pose, is the row
  cache key (3.3): nothing changed means no row build and no upload. Before
  that, `occluder_index::revision()` with the query's bounds names what the list
  would hold (`occlusion_edge_source()`), so for a light that stands still
  nothing is gathered, projected or hashed (spec/66 LGT-4);
- `render.occlusion_max_edges` (default 4096) bounds the edges one light
  processes: nearest first (`cap_edges_nearest()`).

`occluder_index` (spec/66 LGT-3), one per layer and held by it, keeps the
world edges of every occluder. Fields can be written without notice, so it
keeps no dirty flags: it compares what each shape was made from
(`occluder_outline_inputs`, world transform, mask; for a map, its chunk
revisions) and rebuilds only what differs. Lights, sight and the editor
overlay read the same index. A frame with several askers uses
`frame_occluders`, which compares the components once per layer.

The gather belongs to the scene, not to rendering, so scripts, physics-style
queries and later line-of-sight checks (section 9) can use it.

### 3.7 Light fields

`light_component` gains category "Occlusion" (Point and Directional; ambient
ignores them):

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"occlusion"` | bool | false | Occluders block this light. Off by default: existing scenes are unchanged. |
| `"occlusion_mask"` | int (bit mask) | 1 | Godot's *Shadow > Item Cull Mask*: only occluders sharing a bit with it count. |
| `"occlusion_strength"` | float 0-1 | 1 | How much of the light an occluded point loses; 1 = fully blocked, less is a coloured-glass haze. Ambient light sets how dark it gets, as with spec 33. |
| `"occlusion_softness"` | float | 0 | Source radius, 3.5. |
| `"occlusion_max_distance"` | float | 1024 | Directional only: occluders farther upstream than this are ignored. |

All lights in a frame can occlude (16 rows); the rest of spec 33's selection
order does not apply here because there is no 4-light channel limit.

### 3.8 Relation to spec 33 shadows

They are independent and multiply: `light *= (1 - strength33 * mask) * occlusion`.

- **Wall that must stop light** -> occluder tiles (this spec).
- **Tree that throws a long shadow across the ground** -> `cast_shadows`
  (spec 33).
- A wall with both is redundant: the occluder already darkens everything behind
  it to the light's range, hiding the card shadow. Authors pick one per map;
  the Inspector hint says so when both are on.

## 4. Data Flow

```
render_viewport_deferred()
  collect lights                      + occlusion row, strength, softness, reach
  for each occlusion light:
      query occluder index (own layer, range)        edges, filtered by masks, cull_mode
      cache key unchanged?  -> keep row
      else  build_occlusion_row()                    CPU, pure (3.3)
  update_dynamic_texture(map)         only if some row changed
  geometry pass, shadow pass          unchanged
  lighting pass                       + map as sampler; factor in the light loop (3.4)
  composite, overlays                 unchanged (+ editor outline overlay, section 5.3)
```

## 5. Public API Contract

### 5.1 Components and properties

`OccluderComponent`, the tile property `occluder`, the `TilemapComponent` and
`LightComponent` fields: sections 3.2 and 3.7. Accessors follow the
cached-field pattern (`occluder_component::enabled()`, `source()`,
`light_mask()`, ...; `light_component::occludes()`, `occlusion_mask()`,
`occlusion_strength()`, `occlusion_softness()`). All are reflected, so the
Inspector, MCP and scripts get them with no per-field code.

`occluder_component::world_edges(out)` appends the object's edges in world
space; `tilemap_occluder_edges(map, tileset, chunk, out)` (next to
`tilemap_chunk_collision()`) returns a chunk's merged outline.

### 5.2 Rendering interfaces

| Surface | Change |
|---|---|
| `src/render/occlusion_map.hpp` | Pure: `build_point_row()`, `build_directional_row()`, `encode()`/`decode()`; the edge type. No GPU or scene dependency. |
| `gpu_light_uniform` | `occlusion_row`, `occlusion_strength`, `occlusion_softness`, `occlusion_reach` (+16 bytes). |
| lighting shader (both backends) | Map sampler; occlusion factor in the light loop (3.4, 3.5). Hand-ported GL copy (spec 07 "Shaders"). |
| `viewport_debug_view` | New `occlusion_map`: the map as an image (rows = lights). `Lighting` shows occlusion unchanged. |
| Config | `render.occlusion_quality` (`"off"`, `"hard"`, `"soft"`, `"high"`; default `"soft"`), `render.occlusion_resolution` (default 1024), `render.occlusion_bias` (1), `render.occlusion_max_edges` (4096). |

### 5.3 Editor

- **Scene view overlay** (a gizmo category "Occluders"): outlines of every
  occluder in the layer, drawn over the scene (tile outlines are the merged
  edges), with the light-mask in the tooltip. A
  selected light shows the rays' range and a marker where its floor point is
  inside an occluder (and therefore ignores it).
- **Create menu -> Lighting -> Light Occluder**, and "Add Occluder" in a sprite's
  context menu (a sprite with the component auto-selects `Image` or `Footprint`).
- **Sprite editor**: the occluder box/circle beside the collider (3.2.1), drawn
  and dragged in the sprite preview.
- **Tileset editor**: an `occluder` dropdown beside `collision`.

## 6. Design Decisions

### 6.1 A per-light visibility map sampled by ground position

Alternatives:

- *Extruded shadow volumes into spec 33's screen-space mask.* Reuses the
  blur and the "Lighting" view, but the mask is per screen pixel and painter's
  order replays upright cells to erase and re-receive; a character behind a
  wall would need a receive stamp per cell, perspective warps every volume,
  and four lights is the ceiling. Rejected.
- *Edges in the lighting shader (loop per pixel).* No map, exact, but the cost
  is `pixels x lights x edges`; 256 edges would make it unusable. Rejected.
- *A GPU pass rendering a polar depth map (Godot).* Same lookup as chosen,
  but needs a render target format, a shader pair and a pipeline per backend
  and per-light draw calls. The CPU build is a small pure function with the
  same output. A GPU build stays an option if profiling (PLAN step 8) shows the
  CPU rows matter.

Sampling at the *ground position* is the key choice: it is what the lighting
pass already has for flat and upright pixels, so perspective, tilemap
orientations and billboards are free.

### 6.2 Derived shapes instead of polygons everywhere

Godot makes the author draw every occluder. genie already knows a wall's
cell, a tile's collision shape and a sprite's pivot, so `Footprint`, tile
`Full` and `Collision` give a working wall in one click; polygons stay for
exact shapes. The atlas-`.meta` polygon (3.2.1) is baked, per image, so
animation frames each carry their own, with no runtime pixel access.

### 6.3 Interior lit, light-inside ignored

Occluders mean walls and objects the light *reaches*; darkening a wall's own
surface because it is "inside" its polygon would make every lit wall black.
Rays that start inside a polygon would otherwise light nothing, which breaks
sconces and carried torches. Both rules are simple, testable and match what
authors expect.

### 6.4 Planar, infinite shadows

Like Godot, occluders are infinitely tall; a Directional light's shadows are
unbounded (cut by `occlusion_max_distance`). Finite shadows from short
objects exist already (spec 33). Mixing them in one model needs interval
unions per ray and is section 9.

### 6.5 Tile occluders as a property with merged outlines

Per-map toggles like spec 33's `ground_orientation` would force walls onto
their own tilemap; occlusion has no such need, since cells are ground
shapes, so the property is per tile (Godot's occlusion layer is per tile too).
Edge cancellation keeps long walls at a handful of edges, and a bounded edge
count keeps the CPU rows cheap.

## 7. Constraints and Invariants

- No occlusion light, or `render.occlusion_quality = "off"`: no row built, no
  upload, the 1x1 texture bound; the frame is bit-identical to before.
- Occlusion and spec 33 shadows never read each other's state.
- Occluders and lights interact within one layer.
- Rows are deterministic: edge order is by occluder id then edge index; ties
  in `enter`/`exit` resolve to the nearer value.
- Both backends produce the same map (it is built before the backends see it)
  and the same lighting result (hand-ported shader copies stay in step).
- A tilemap or sprite with no occluder property pays nothing.
- The map texture is `N x 16` RGBA8: 64 KiB at the default resolution.

## 8. Testing strategy

- **Pure math** (`src/render/tests/test_occlusion_map.cpp`, no GPU): a single
  wall gives enter/exit at the analytic distances for rays across it and
  "none" outside its angular span; closed square versus open segment;
  `cull_mode` per side; a light inside a polygon ignores it (and a light on
  its edge within the bias); two touching squares give the exit of the *first*;
  mask filtering; 16-bit encode/decode round trip within one step of the reach;
  wrap at angle +-pi; directional rows at several angles; edge-overflow cap.
- **Tile geometry** (`src/scene/tests`): a 1xN wall is four edges; an L-shape
  six; a ring (hole) gives two loops; chunk-border cells cancel seams;
  `Collision` follows ramps; `occlusion = false` yields nothing;
  tile edits and page switches dirty the chunk.
- **Component tests**: defaults, round trip, clone, accessors; `Auto` source
  resolution; `Footprint` centred on the floor point, width 0 = sprite width;
  `Image` uses the frame's box or circle (a frame change changes the edges);
  `world_edges()` under rotation and scale.
- **Atlas toolchain**: `occluders` in `.meta` baked and read back; a bad entry
  (no shape, a zero-size box, non-finite) is a bake error; trace-alpha
  output on a known sprite.
- **Recording-renderer tests** (`src/imgui/tests`): no occlusion light means no
  `update_dynamic_texture` call and the 1x1 binding; a static scene uploads
  once, a moved occluder or light uploads again, an unrelated object does
  not; light uniforms carry the row and softness.
- **Screenshot tests** (`tests/test_demo_lighting.cpp`, both backends via
  the automation readback; `GENIE_DEMO_SCREENSHOT_DIR` keeps the PNGs): a torch
  and a wall tile: pixel behind the wall dark, same pixel with `occlusion` off
  lit; a pixel beside the wall (past its end) lit; the wall's near face lit;
  a sprite `Footprint` casts a shadow; a door toggled off lets light through;
  light mask mismatch lets light through; soft edge is a monotonic ramp that
  widens with distance; same checks under `perspective = 0.3`; the Lighting
  debug view is dark behind the wall.
- Existing lighting and shadow tests pass unchanged (nothing sets an
  occlusion field).

## 9. Future work

- **Occluder height / finite shadows**: `"height"` on an occluder and the
  light's height giving a shadow of finite length `d * H / (Lz - H)`, merged
  with the infinite ones by per-ray interval unions (two stored intervals).
  Done by whole levels instead: a light is blocked by the occluders of the
  level it stands on ([../54_tilemap_levels/DESIGN.md](../54_tilemap_levels/DESIGN.md)
  section 3.6).
- **Line-of-sight queries**: `occluder_index::segment_blocked()` exposed as
  `genie.scene.line_of_sight(a, b)` for AI vision and stealth, with the same
  masks. The index is built for it (3.6).
- **Cone-limited rows**: spot lights build only the cone's samples.
- **Partial transparency** (stained glass, foliage): a per-occluder
  `"opacity"` and a per-ray accumulated transmittance instead of one exit.
- **Cross-layer occlusion** and **per-tile custom polygons** in `.tileset`.
- **GPU row build** if the CPU rows show in profiling; **cascaded rows** (more
  samples near the light) for very large ranges.
- A **signed distance field** of occluders for custom shaders (Godot's
  `sdf_collision`).
