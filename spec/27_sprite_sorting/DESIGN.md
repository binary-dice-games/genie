# 27_sprite_sorting — per-layer draw sorting, sort points and image pivots

Also: named image pivot points, image colliders and the sprite editor
(sections 3.6-3.8).

## 1. Purpose / Scope

Make standing sprites (trees, characters, props) overlap correctly in a
top-down or 3/4 view without hand-authored depths. Each `layer` chooses how
the objects in it are ordered; the object's **sort point** (its feet, by
default the object origin) is the value it is sorted by; and atlas images
carry a **pivot** so the object origin can sit at the feet instead of the
sprite centre.

Today ordering within a layer is "no particular guaranteed order"
(`spec/04_scene_graph/DESIGN.md`) beyond `pose_component::"depth"`, and the
demo fakes y-sorting by writing depth from y in content
(`world_depth()` in `tools/demo_content/scenes/genie_scene.py`, the
`depth_from_y` branch of `scripts/common/mover.py`). That fails in three
ways (screenshot of `scenes/camera.scene`, spec 26):

- Objects outside the hard-coded y range `[-400, 400]` clamp to one depth
  and tie.
- The per-pixel depth texture adds up to 0.10 in the World band
  (`spec/26_genie_app_and_demos/DESIGN.md` section 5.3), about 118 px of
  y-separation at the demo's mapping, so two standing sprites closer than
  that interleave pixel by pixel in Deferred (a trunk shows through a
  canopy).
- The pivot is guessed separately in each place (`h/2 - 4` in the builder,
  `28` in `mover.py`).

In scope:

- `layer` fields `"sort_mode"` and `"sort_axis"` (section 3.1).
- `pose_component` fields `"sort_order"` and `"sort_offset"` (section 3.2).
- Sorting groups: an object's subtree sorts as one unit (section 3.3).
- One shared ordering implementation used by Forward drawing, Deferred
  depth, the transparent/particle passes and click-to-select (section 5).
- Deferred: every visible layer gets its own **depth slice**, so layer
  order holds in Deferred exactly as in Forward; inside a sorted layer each
  item gets a **rank depth** in its slice. Both affect only the depth test,
  not the depth lighting reads (section 6.3).
- Atlas image pivots: authored in the atlas `.meta`, baked into the
  `.atlas` manifest, read by `atlas_asset` (section 3.4).
- Named pivot points per image, published as events when animated sprites
  and tiles show a frame (section 3.6); per-image colliders used by
  rigidbodies and tile collision (section 3.7); the Inspector's sprite
  preview that edits both (section 3.8).
- `sprite_component` fields `"pivot"` and `"pivot_source"`, so a quad is
  placed around its pivot, optionally the image's (section 3.5).
- Editor: Inspector editing comes free from field registration; a sort-point
  marker for the selection (section 9).
- Migrating the demo content off `world_depth()`/`depth_from_y`
  (section 10).

Out of scope (section 11): topological/isometric footprint sorting, sort
lines (segment sort points), distance-to-camera sorting, trimmed atlas
images, per-object override of group sorting, sorting the text overlay, a
collider offset on `rigidbody_component`.

Source files owned or changed:

| Path | Change |
|---|---|
| `src/scene/sort_order.hpp/.cpp` (new) | `sort_mode` enum, `sort_key`, `sort_point()`, `sort_cells()`/`group_root()`/`group_key()` (section 7.1). |
| `src/scene/layer.hpp/.cpp` | Sort fields and cached accessors; hierarchy index for `Index` mode. |
| `src/scene/pose_component.hpp/.cpp` | `"sort_order"`, `"sort_offset"` fields. |
| `src/scene/sprite_component.hpp/.cpp` | `"pivot"`, `"pivot_source"`; `pivot()`; `local_cell_rect()` uses the pivot; resolved image pivot cache. |
| `src/toolchains/texture_atlas_toolchain.hpp/.cpp` | `"default_pivot"`/`"pivots"` in `.meta`, `"pivot"` per image in the manifest. |
| `src/assets/atlas_asset.hpp/.cpp` | `atlas_image_entry::pivot`, `points`, `collider`. |
| `src/animation/animation_manager.hpp/.cpp`, `src/scripting/script_runtime.cpp` | `sprite_points` events (section 3.6). |
| `src/physics/physics_manager.cpp`, `src/scene/rigidbody_component.*`, `src/scene/tilemap_collision.cpp`, `src/baked/tileset_definition.*` | `Sprite` collider shape / tile collision (section 3.7). |
| `src/editor/sprite_meta.*`, `src/editor/inspector_window.*`, `src/imgui/sprite_pivot_editor.*` | Sprite section of the Inspector (section 3.8). |
| `src/imgui/image_pivot_sync.hpp/.cpp` (new) | `sync_image_pivots()` (section 6.5). |
| `src/imgui/genie_ui_renderer.cpp` | Calls `sync_image_pivots()`; Forward/Deferred/transparent/picking use `sort_cells()`; Deferred rank depth; selection sort-point marker. |
| `src/imgui/shaders/geometry.{vert,frag}.glsl`, `src/render/gl_gbuffer_shaders.hpp`, `src/render/web_gbuffer_shaders.hpp`, `src/render/web_gbuffer_protocol.hpp/.cpp`, `src/render/*_renderer.cpp` | Geometry vertex gains `sort_depth`; fragment depth output uses it when set. |
| `projects/demo/assets/shaders/demo_tint.frag.glsl` | Adopts the `sort_depth` contract (section 6.3). |
| `projects/demo/assets/textures/*.meta`, `tools/demo_content/` | Pivots, feet-based placement, World layer `YSort`, `world_depth()`/`depth_from_y` removed. |

## 2. Design Goals

1. **Defaults change nothing.** A scene that sets none of the new fields
   renders, picks and lights exactly as before: `"sort_mode"` defaults to
   `Depth` (today's behaviour), `"pivot"` to the centre, `"pivot_source"`
   to `Mesh`. Old `.atlas` manifests and scenes load unchanged.
2. **One ordering, every consumer.** Forward draw order, Deferred depth, the
   transparent pass and picking all come from `sort_cells()`, so what is
   drawn in front is what is clicked.
3. **Render-mode parity.** Forward and Deferred produce the same order
   (`spec/01_core_architecture/DESIGN.md`, "Render-mode parity policy").
4. **Deterministic.** Equal keys never swap from frame to frame: the key
   ends in the object's stable id.
5. **Authoring lives with the art.** The feet of a tree are a property of
   the tree image, set once in the atlas; scenes and scripts do not repeat
   it.
6. **Cheap.** Sorting runs per sorted layer on the culled visible set, with
   one key per sorting group, not per mesh cell.

## 3. Key Abstractions

### 3.1 Layer sort fields

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"sort_mode"` | key: `Index`, `YSort`, `Axis` | `Index` | How the layer orders its groups (section 4). |
| `"sort_axis"` | `vec2` | `{0, 1}` | Axis for `Axis` mode; a larger projection is nearer. Normalized on read; a zero vector falls back to `{0, 1}`. |

`sort_mode_key()` and `sort_axis()` are cached accessors
(`component.hpp`'s "Hot field pointer cache" pattern, as `camera_distance()`
in spec 25).

### 3.2 Pose sort fields

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"sort_order"` | `int32_t` | `0` | Primary key in `Index`/`YSort`/`Axis` layers; higher is in front. Within a group, orders the children (section 3.3). |
| `"sort_offset"` | `vec2` | `{0, 0}` | Local-space offset from the object origin to its sort point. |

`sort_point(object&)` (`sort_order.hpp`) returns the world (layer-unit)
position of `world_transform().apply(sort_offset)`, so the point follows the object's
scale and rotation. With an image pivot at the feet (section 3.5) the origin
already is the sort point and `"sort_offset"` stays zero; it exists for
objects whose origin cannot be moved (physics-driven, shared prefabs) or
that have no image.

### 3.3 Sorting groups

A **group** is a top-level object of the layer (an entry of the layer's
`"objects"`) together with its whole `"children"` subtree. Groups are the
unit that is sorted; the group's key comes from its root's pose. Inside a
group, items keep a fixed order: by `"sort_order"` then depth-first
hierarchy order. A hero made of shadow, body and weapon children therefore
never has another sprite drawn between its parts.

All mesh cells of one object share their object's position in the order.
Particles of an emitter and an object's other drawn components belong to
the emitter's/object's group (section 6.4).

This is Unity's Sorting Group and Godot's "children of a y-sorted node"
applied to every top-level object; there is no opt-out in this project.

### 3.4 Atlas image pivots

A pivot is a point in an image, **normalized** to the image's own size:
`{0, 0}` is the top-left corner, `{1, 1}` the bottom-right, `{0.5, 0.5}` the
centre (the same +y-down convention as the world, spec 07 "Conventions").
Values outside `[0, 1]` are allowed (a hanging sign pivoting on its
bracket).

**Authoring (atlas `.meta`).** Two optional fields next to `"page_size"`/
`"filter"`/`"padding"`:

```json
{
  "toolchain": "texture_atlas",
  "sources": [{"role": "images", "path": "environment"}],
  "output_name": "environment",
  "default_pivot": [0.5, 0.5],
  "pivots": [
    {"image": "oak", "pivot": [0.5, 0.95]},
    {"image": "house", "pivot_px": [64, 92]},
    {"image": "bonfire_burn", "pivot": [0.5, 0.9]},
    {"image": "bonfire_burn_03", "pivot": [0.5, 0.88]}
  ]
}
```

- `"image"` names a **base name** (`oak`), an **animation**
  (`bonfire_burn`, i.e. `<base>_<anim>` as in the manifest's `"anim"`), or
  one **logical image** (`bonfire_burn_03`). The most specific match wins:
  logical image, then animation, then base name, then `"default_pivot"`,
  then `{0.5, 0.5}`.
- Each entry has exactly one of `"pivot"` (normalized) or `"pivot_px"`
  (pixels from the source image's top-left; pixel-art authors think in
  pixels). `"pivot_px"` is converted with each matched image's own size, so
  one entry works for frames of different sizes only if they share the
  pixel position.
- An entry that matches no image is a bake **error** (a typo would
  otherwise silently centre the sprite). So is an entry with both or
  neither pivot form, or a non-finite value.
- An array of `{image, pivot}` objects, not a JSON object keyed by image
  name, for the reason given in `asset_meta.hpp` (a hashed `key_t` object
  key cannot be read back as a string).

**Manifest (`.atlas`).** Each image entry gains `"pivot": [x, y]`
(normalized), written only when it differs from `{0.5, 0.5}`, so atlases
without pivots bake byte-identical manifests.

**Runtime.** `atlas_image_entry::pivot` (`vec2`, default `{0.5, 0.5}`); a
manifest entry without `"pivot"` reads as the centre.

Padding and packing do not affect the pivot: it is relative to the source
image. If trimming is ever added, the pivot must stay relative to the
untrimmed size (section 11).

### 3.5 Mesh pivot

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"pivot"` | `vec2` | `{0.5, 0.5}` | Normalized point of the mesh placed at the object origin. |
| `"pivot_source"` | key: `Mesh`, `Image` | `Mesh` | `Mesh`: use `"pivot"`. `Image`: use the pivot of the image this object currently shows, falling back to `"pivot"`. |

`sprite_component::pivot()` returns the effective pivot. `local_cell_rect()`
spans `[-w * pivot.x, w * (1 - pivot.x)] x [-h * pivot.y, h * (1 - pivot.y)]`
(today's rect for the centre pivot), subdivided into grid cells as before.
Because every consumer (quad-tree AABBs, Forward/Deferred quads, picking,
selection outline, editor bounds) already goes through
`local_cell_rect()`, they all follow the pivot. Rotation and scale happen
around the origin, i.e. around the pivot.

The effective image pivot is a runtime cache on the component (not a
field, not serialized, not cloned; like `sprite_component`'s
`resolved_atlas_`), written by `sync_image_pivots()` (section 6.5).

### 3.6 Named pivot points and pivot events

Besides its ground pivot an image may carry **named pivot points** (a fist,
a muzzle, the head) for game logic: where a punch lands in this frame, where
a bullet spawns.

**Authoring.** A `"pivots"` entry with a `"name"` sets that point instead of
the ground pivot: `{"image": "hero_punch_03", "name": "fist", "pivot_px":
[44, 12]}`. Resolution is the ground pivot's (section 3.4), done per name:
for each name the most specific entry wins, so an animation entry names a
point for all its frames and a frame entry overrides it. There is no
default: a name no entry gives the image is absent. Points may lie outside
the image (a jump's ground below the frame, a fire punch in front of it).
Two entries with the same image and name are a bake error.

**Manifest/runtime.** Each baked image gets `"points"`: `[{name, pos:
[x, y]}]`, normalized, written only when non-empty (format version
unchanged: older atlases read as having none). `atlas_image_entry::points`
(sorted by name) holds them; `atlas_asset` registers each name as a bison
key name so scripts see strings. Tile-sliced pieces get none.

**Events.** `animation_manager` publishes the points each time a frame
*starts* showing (not every tick), on the frame's image:

- `AnimatedSpriteComponent`: point local = `image_point_local(uv, pivot,
  {width, height})` with the mesh's effective pivot (the image's when
  `"pivot_source"` is `Image`), then the object's world transform.
- `TilemapComponent`: for each animated tile whose shown frame changed,
  once per cell showing it, through the tile's quad (`tile_image_rect`)
  and the map's world transform; the payload adds `"cell": [x, y]`.

The owner object gets the method call `on_sprite_points(params)` (scripts:
`on_sprite_points(event)`) and the event `"sprite_points"` is sent with
`{"image", "animation", "points": {name: [x, y]}}` (world units). Frames
without points send nothing. The engine does not query overlaps itself:
what a point means is game logic.

### 3.7 Image colliders

An image may carry one **collider** in image pixels: a box or a circle.

```json
"colliders": [
  {"image": "hero", "box_px": [8, 4, 16, 28]},
  {"image": "coin", "circle_px": [8, 8, 7]},
  {"image": "hero_dead", "none": true}
]
```

Matched like pivots (most specific wins); `"none"` removes an inherited
collider. A non-positive size/radius, a non-finite value or an entry
matching no image is a bake error. Baked as `"collider": {shape: "box" |
"circle", values}`; `atlas_image_entry::collider` (`atlas_collider`).

Consumers map it onto the quad the image is drawn on, like the points:

- `rigidbody_component` shape `Sprite`: the shown image's collider on the
  `SpriteComponent` quad (size, pivot, pose scale). The body is created once
  the atlas has loaded; an image without a collider gets the component's
  `"width"`/`"height"` box. `rigidbody_collider()` computes the shape for the
  simulation, the editor's physics overlay and the navigation bake.
- Tileset collision `Sprite` (`spec/30_tilemaps`): per cell, the tile's
  first-frame image's collider (a circle becomes an octagon) as its own
  polygon, not merged with neighbours; `Full` when the image has none.

### 3.8 Editor: the sprite section

Selecting an atlas image (`AtlasImage` in the Assets window) gives the
Inspector a **Sprite** section: a `SpritePivotEditor` preview
(`src/imgui/sprite_pivot_editor`) of the image on a checkerboard, with the
ground pivot, named points and collider as draggable handles (integer
pixel snap, Shift for quarter pixels; the preview keeps its zoom while
dragging so points can leave the image), previous/next frame buttons, an
object inspector with the ground pivot and collider values in pixels, a
table of named pivots (name, position and, for own points, a remove button
on one row), plus **Add Pivot**.

Edits go to the image's **exact** entries of the atlas `.meta`
(`src/editor/sprite_meta`): an inherited point or collider is shown
(hollow / "(inherited)") and editing it writes an override for this image;
remove and rename apply to own entries only. Each edit is one
`set_asset_files_command` (write `.meta`), so it is undoable and the file
stays hand-editable. The atlas is not rebaked until the user asks (spec/09
"Deferred bakes"); meanwhile the section and preview recompute pivots and the
collider from the `.meta` (`sprite_meta::apply_to_entry()`, the toolchain's
matching rules).

## 4. Sort modes and keys

Within a layer, groups are drawn in ascending key order (later is in
front):

| Mode | Group key | Use |
|---|---|---|
| `Index` | `(sort_order, hierarchy index)` | Default. Hand-layered scenes, UI, ground decals. Makes "unsorted" deterministic. |
| `YSort` | `(sort_order, sort_point.y, sort_point.x, id)` | Top-down and 3/4 views. |
| `Axis` | `(sort_order, dot(sort_point, sort_axis), sort_point.x, id)` | X-sort, isometric (`{1, 1}`), slanted views. |

- `hierarchy index` is the position of the group root in the layer's
  `"objects"` collection.
- `id` is `object::id()`, stable for the object's lifetime and across
  save/load, so ties never flicker.
- `sort_point` is in layer units. A layer's parallax scales all its objects
  uniformly, so sorting in layer units and in screen units agree.
- `YSort` is `Axis` with `{0, 1}`; it is a separate value because it is the
  common case and reads clearly in the Inspector.
- The original `Depth` mode (per-cell pose `"depth"`, the old default) was
  removed by spec/56_scene_grid (its DESIGN.md section 3.7): a `Depth`
  layer loads as `Index`, each list of siblings ordered by `"sort_order"`
  ranked from its old depths.

Under a turned view the keys are taken in view space, and a volume tilemap's
floor and wall faces are ordered among the layer's objects by rows of view
depth rather than by these keys: `spec/53_view_directions/DESIGN.md` section
3.6.

## 5. Data Flow

Per frame, per scene (edit and play mode):

1. Simulation ticks as today (scripts, animation, physics...), gated by
   play mode.
2. `sync_image_pivots(scene, asset_manager, animation_manager)` runs
   **ungated**: for each mesh with `pivot_source == Image`, resolve the
   shown image's pivot and, if it changed, store it and mark the object
   dirty for the quad-tree (section 6.5).
3. Each Viewport renders its scene. Per layer:
   `lyr.query(visible_rect)` returns the visible mesh cells; for a non-
   `Depth` layer `sort_cells(lyr, cells)` orders them (section 7.1).
4. Forward appends quads in that order. Deferred maps every depth into
   the layer's depth slice, and gives a sorted layer's items rank depths in
   that order (section 6.3); particles take their emitter's place in the
   order (section 6.4).
5. Click-to-select gathers the cells under the cursor and asks the same
   order for the frontmost one.

## 6. Design Decisions

### 6.1 Per-layer mode, not a global or per-camera setting

Unity sets the transparency sort axis once per camera/renderer; Godot
enables y-sort per parent node; Tiled has `draworder` per object layer.
genie layers already carry per-layer view settings (spec 25 parallax,
screen space) and a sky, a ground, a world and a HUD layer want different
ordering in one scene, so the layer is the natural unit. It also maps
one-to-one onto Tiled's `draworder` for a future importer.

### 6.2 Groups are whole subtrees

Sorting individual children lets other sprites slip between a character's
parts. Making the top-level object the unit matches what users expect from
Unity's Sorting Group and Godot's y-sort, and costs one key per group.
Nested sorting (a child group re-entering the parent layer's sort) is left
out until a case needs it.

### 6.3 Deferred: per-layer depth slices and rank depth

> **Superseded** by [../28_unified_deferred_rendering/DESIGN.md](../28_unified_deferred_rendering/DESIGN.md):
> the depth buffer is gone and the renderer draws in `sort_cells()` order,
> so depth slices, rank depth and `sort_rank` were removed. Kept for the
> history of the decision.

**The problem.** Deferred draws every layer into one G-buffer pass with one
depth buffer, and batches quads across layers (spec 07, "Draw-call
batching"), so overlap is decided only by the depth test. Before this
project, layer order was therefore *not* guaranteed in Deferred: a back
layer with a smaller authored depth drew over a front layer, which Forward
never does. Content kept layers apart only by convention (spec 26 section
5.3's depth bands).

**Depth slices.** The renderer gives each visible layer, in layer order,
its own slice of the depth range: with `n` visible layers, layer `i`
(0 = drawn first, furthest back) gets
`[kMaxDepth * (1 - (i + 1) / n), kMaxDepth * (1 - i / n)]`, where
`kMaxDepth` is just below the depth clear value 1. All depths a layer
writes or tests with are mapped into its slice, so any depth in a front
layer is nearer than any depth in a back layer. The result is the same as
clearing the depth buffer between layers, without losing cross-layer
batching or the depth information the particle pass needs.

**Inside a layer.**

- `Depth` layer: the depth is today's `base_depth + offset` (the pose depth
  plus the depth texture), clamped to `[0, 1]` and mapped into the slice.
  Per-pixel interleaving inside the layer works as before.
- Sorted layer (`Index`/`YSort`/`Axis`): after `sort_cells()`, each item
  gets a **rank depth** (`rank_depth()`, section 7.1): the layer's `[0, 1]`
  range is split into one slot per visible group, the front-most group
  nearest, and the objects of a group step slightly nearer in draw order.
  Rank depths are strictly monotonic in draw order, so the less-than depth
  test gives exactly the sort order. One flat depth per sprite: a single
  sprite does not self-occlude, and per-pixel interleaving between standing
  sprites is what y-sorting replaces.

**Mechanism.** The geometry vertex gains `depth_bias` and `depth_scale`.
The geometry fragment shader writes
`gl_FragDepth = depth_bias + depth_scale * clamp(base_depth + offset, 0, 1)`:
a `Depth` layer passes its slice (`bias` = slice near, `scale` = slice
size); a sorted layer passes the slice-mapped rank depth as `bias` and
`scale = 0`. The **depth colour target** (what lighting reads as the
surface z) still gets the unmapped `base_depth + offset`, so lighting looks
exactly as before.

Rejected alternatives:

- *Clear the depth buffer between layers.* Draws must then go layer by
  layer, losing cross-layer batching, and the depth buffer ends up holding
  only the last layer, so the particle pass cannot tell what is in front.
- *Render and light each layer separately, then alpha-composite.* Fully
  independent layers, and it enables per-layer lights; but one G-buffer and
  lighting pass per layer, a lighting shader that outputs alpha and a
  composite pass. Kept as future work (section 11); slices give the same
  ordering now and do not block it.
- *A per-layer authored `"sort_depth_range"`.* Still a hand-kept
  convention that two layers can break by overlapping.
- *Map y to depth directly.* Needs a world y range per layer (the demo's
  clamping bug) and cannot express `"sort_order"`.
- *Depth test off inside sorted layers.* Same result as rank depth with the
  normal test, but needs an "always" compare op on every backend (disabling
  the test also disables depth writes in Vulkan and OpenGL), and particles
  still need the written depth.

Slices also lift spec 07's "depth must stay in `[0, 1]`" limit from a
global concern to a per-layer one: a `Depth` layer's out-of-range depth is
clamped into its own slice instead of leaking into a neighbour.

**Sprite shaders** replace the geometry fragment stage
(spec 07 "Sprite shaders") and write `gl_FragDepth` themselves. Their
contract gains the `v_depth_bias`/`v_depth_scale` inputs, and they must
apply the same rule; a shader that does not writes an unmapped depth that
ignores layer order (documented, not detected). `demo_tint.frag.glsl` is
updated. `web_deferred` and `sdl3_gl` run only the built-in fragment shader
for geometry, so they are covered by the built-in change.

### 6.4 Particles and other per-object draws

On a sorted layer, each emitter object joins `sort_cells()` as an extra
cell (index `kEmitterCell`) after its object's own mesh cells, so its
particles take that place in the order: in Forward they are drawn there
(existing per-particle back-to-front order kept inside); in Deferred their
depth is that item's rank depth, mapped into the layer's slice, so they draw
in front of their own emitter and behind the next item. On a `Depth` layer
particles keep their emitter's pose depth, mapped into the slice. The
particle fragment shader now writes this depth (`gl_FragDepth`): before,
particles were drawn at clip z = 0 and their depth was used only for the CPU
sort, so how far they were occluded depended on the backend. Video meshes and
animated spritees are mesh cells and need nothing extra. The text overlay is
a separate pass and stays unsorted (section 11).

### 6.5 Image pivot resolution: a per-frame sync, not the renderer

The quad-tree needs the pivot before culling, and culling happens before
the renderer resolves images. So the image pivot is resolved earlier, by
`sync_image_pivots()`, once per scene per frame in both edit and play mode
(animation does not tick in edit mode, but the editor still draws):

- Mesh with an `animated_sprite_component` whose frame the mesh does not
  show yet (edit mode, not yet ticked): the first frame of the selected
  animation; else the base name if it is itself an image.
- Otherwise the mesh's current image (`sprite_component::resolved_atlas()` +
  `current_image_name()`): the frame `animation_manager` set, or its own
  `"image"` (spec/42_sprite_surface/DESIGN.md).
- Unresolved image (atlas not loaded yet, unknown name): keep the last
  resolved pivot; before the first resolution use `"pivot"`. The quad-tree
  is marked dirty only when the value changes, so a steady scene pays a
  compare per `Image`-mode mesh per frame.

It lives with the renderer (`src/imgui/`) because it needs scene, assets
and animation, and that target already links all three; the scene library
must not depend on animation.

Per-frame pivots (frames of different sizes or poses) are supported by the
same path: a frame change that changes the pivot re-marks the object dirty.

Copying the image pivot into the mesh field at authoring time was
rejected: an artist's later pivot change would not reach existing scenes
and prefabs, and animations could not vary it per frame.

### 6.6 Sort point separate from mesh pivot

The mesh pivot decides where the quad sits around the origin; the sort
point decides where the object is "standing". With image pivots at the
feet they coincide and `"sort_offset"` is zero, which is the intended
setup. Keeping `"sort_offset"` covers objects whose origin is fixed by
something else (a centred physics body, a shared prefab root, a mesh-less
group root).

### 6.7 Consequences of moving origins to the feet

Physics colliders are centred on the object origin (`rigidbody_component`
has no offset). With feet pivots, a character's circle collider moves to
its feet, which is the usual top-down setup; demo walls and colliders are
re-checked in the migration (section 10). Navigation agents, audio sources
and lights positioned on such objects follow the origin too. A collider
offset is out of scope.

## 7. Public API Contract

### 7.1 `src/scene/sort_order.hpp`

```cpp
namespace bdg::genie {

enum class sort_mode { Index, Depth, YSort, Axis };
sort_mode layer_sort_mode(const layer& lyr);   // unknown key -> Depth

/// Total order of one sorting group, compared lexicographically.
struct sort_key {
  int32_t order = 0;    // root pose "sort_order"
  float primary = 0;    // axis projection, or hierarchy index (Index)
  float secondary = 0;  // sort point x (0 for Index)
  uint64_t id = 0;      // root object id: deterministic tie-break
  auto operator<=>(const sort_key&) const = default;
};

/// A sorted cell's group rank among the visible groups, and its object's
/// rank among the group's visible objects.
struct sort_rank { int32_t group, group_count, item, item_count; };

/// Cell index marking an emitter object's particles in sort_cells().
inline constexpr uint16_t kEmitterCell = 0xFFFF;
/// Tilemap cells (spec/30_tilemaps section 4.4): a whole tilemap drawn at
/// one place (Index/Depth), one tile (YSort/Axis), one chunk's quad-tree
/// entry (expanded into the other two before sorting).
inline constexpr uint16_t kTilemapCell = 0xFFFE;
inline constexpr uint16_t kTilemapTileCell = 0xFFFD;
inline constexpr uint16_t kTilemapChunkCell = 0xFFFC;

object& group_root(object& obj);   // top-level object containing obj
vec2 sort_point(object& obj);      // world_transform().apply(sort_offset)
sort_key group_key(const layer& lyr, object& root, int32_t hierarchy_index);

/// Draw order (back to front) for lyr's mode; no-op for Depth.
void sort_cells(layer& lyr, std::vector<mesh_cell_ref>& cells,
                std::vector<sort_rank>* rank_out = nullptr);

/// Rank depth in [0, 1] (0 nearest), strictly monotonic in draw order.
float rank_depth(const sort_rank& rank);

/// One visible layer's share of the depth range (section 6.3).
struct depth_slice {
  float near_depth = 0, size = 1;
  float map(float d) const;   // near_depth + clamp(d, 0, 1) * size
};
depth_slice layer_depth_slice(int32_t layer_index, int32_t layer_count);

} // namespace bdg::genie
```

`sort_cells()` computes one key per visible group and the in-group order
only for groups that show more than their root.

`mesh_cell_ref` carries `int16_t tile_x, tile_y`. A `kTilemapTileCell`
entry is its own sorting group, keyed by its tile's sort point (the bottom
centre of its cell, plus the tile's `sort_offset` property) instead of the
object's, so tall tiles and stamp pieces interleave with characters on a
`YSort` layer. A `kTilemapCell` sorts like any object and draws all its
visible tiles in `tile_grid::render_order()`. A tilemap with
`"sort_per_tile"` off is one `kTilemapCell` on every layer
(spec/45_animated_tilemap).

### 7.2 Layer, pose, mesh, atlas

- `layer`: `sort_mode_key() const`, `sort_axis() const` (normalized; a
  zero axis reads as `{0, 1}`).
- `pose_component`: `sort_order() const`, `sort_offset() const`; the sort
  point is `sort_point(object&)` in `sort_order.hpp`.
- `sprite_component`: `vec2 pivot() const` (effective),
  `pivot_source() const`, `void set_image_pivot(vec2)` (used by
  `sync_image_pivots()`; marks the owner dirty when the value changes),
  `local_cell_rect()` as in section 3.5.
- `atlas_image_entry::pivot`.
- `src/imgui/image_pivot_sync.hpp`:
  `void sync_image_pivots(scene&, asset_manager&, const animation_manager*)`.

All new fields are ordinary registered bison fields: serialized,
prefab-overridable, editable in the Inspector, reachable from scripts
(`Scriptable`) and MCP, with no extra code.

## 8. Constraints and Invariants

- A layer in `Depth` mode with default pose/mesh fields produces the same
  draw list, G-buffer and pick results as before this project.
- `sort_cells()` is deterministic for a given scene state and independent
  of the input cell order.
- Forward draw order, Deferred rank order and picking order are the same
  sequence for a sorted layer.
- Every depth a layer writes or tests with lies inside its own depth
  slice, and slices are ordered like the layers: in Deferred, a front
  layer's pixel always wins over a back layer's.
- An image's pivot, the mesh's effective pivot and `local_cell_rect()`
  agree after `sync_image_pivots()` for that frame.
- `.atlas` manifests of atlases with no pivots are byte-identical to
  before.

## 9. Editor

- Layer and component fields appear in the Inspector through field
  registration (enum dropdowns for `"sort_mode"`/`"pivot_source"`, vector
  editors for the vec2 fields), edited through the existing undoable
  commands (`set_layer_field_command`, component field commands).
- Selected objects on a non-`Depth` layer show a small sort-point marker
  (a cross at `sort_point(obj)`) in the Scene view, with the selection
  outline.
- Move/rotate/scale gizmos stay at the object origin, which is now the
  pivot.

## 10. Demo content migration

- Atlas `.meta` files get feet pivots (`pivot_px = [w/2, h - 4]`, written by
  `tools/demo_content/pixelkit.py`'s `feet_pivots()`) for standing
  environment props, characters and enemies; flat or floating images
  (terrain, FX, items, UI, flowers, plate, door, flames) keep the centre.
- `genie_scene.py`: scenes still give sprite centres; `image()`/`anim()`
  read the atlas pivot from the `.meta`, set `"pivot_source"` Image and move
  the origin to the pivot, so layouts stay where they were. `world_depth()`
  is removed; World layers are `YSort`, `Ground` stays `Depth`.
- Overlays drawn over a prop (torch flames, fires, waterfall foam, particle
  emitters) pass `sort_y` = the prop's feet + 1, which sets their pose
  `"sort_offset"`. Flat images (flowers, plates) get `"sort_order"` -1; the
  camera gets +1000, so HUD images parented to it stay in front.
- `mover.py`: `depth_from_y`, `y_min`/`y_max`, `feet_offset` removed.
- Scripts that set `pose.depth` to reorder things use `sort_order` (the
  explosions) or scale (the scripting demo's dialog box, which used to hide
  "behind the ground" -- impossible once layers have depth slices).
- Origins at the feet move the hero's collider to its feet and make the
  follow camera track the feet (section 6.7).

## 11. Future work

- **Per-layer lighting and compositing:** render and light each layer into
  its own image and alpha-composite them in order. Enables lights that
  target only some layers (Unity 2D's "Target Sorting Layers"), unlit HUD
  layers and per-layer effects (section 6.3, rejected alternatives).

- **Topological / isometric sorting:** order by footprint boxes when large
  objects span several tiles; needs footprint data and up to O(n^2) over
  overlapping pairs.
- **Sort lines:** a segment instead of a point, for diagonal walls and
  fences under y-sort.
- **Trimmed atlas images:** store pivots relative to the untrimmed size.
- **Nested groups:** a child opting back into the layer's sort.
- **Collider offset** on `rigidbody_component`.
- **Text overlay** in sorted order.
- **Tiled import:** `draworder` maps to `Index`/`YSort`.
