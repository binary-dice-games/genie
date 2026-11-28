# 27_sprite_sorting — per-layer draw sorting, sort points and image pivots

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

- `layer` fields `"sort_mode"`, `"sort_axis"`, `"sort_depth_range"`
  (section 3.1).
- `pose_component` fields `"sort_order"` and `"sort_offset"` (section 3.2).
- Sorting groups: an object's subtree sorts as one unit (section 3.3).
- One shared ordering implementation used by Forward drawing, Deferred
  depth, the transparent/particle passes and click-to-select (section 5).
- Deferred: sorted layers get a per-item **rank depth** for the depth test,
  separate from the lighting depth (section 6.3).
- Atlas image pivots: authored in the atlas `.meta`, baked into the
  `.atlas` manifest, read by `atlas_asset` (section 3.4).
- `mesh_component` fields `"pivot"` and `"pivot_source"`, so a quad is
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
| `src/scene/sort_order.hpp/.cpp` (new) | `sort_mode` enum, `sort_key`, `sort_cells()`/`group_root()`/`group_key()` (section 7.1). |
| `src/scene/layer.hpp/.cpp` | Sort fields and cached accessors; hierarchy index for `Index` mode. |
| `src/scene/pose_component.hpp/.cpp` | `"sort_order"`, `"sort_offset"` fields; `sort_point()`. |
| `src/scene/mesh_component.hpp/.cpp` | `"pivot"`, `"pivot_source"`; `pivot()`; `local_cell_rect()` uses the pivot; resolved image pivot cache. |
| `src/toolchains/texture_atlas_toolchain.hpp/.cpp` | `"default_pivot"`/`"pivots"` in `.meta`, `"pivot"` per image in the manifest. |
| `src/assets/atlas_asset.hpp/.cpp` | `atlas_image_entry::pivot`. |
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
| `"sort_mode"` | key: `Index`, `Depth`, `YSort`, `Axis` | `Depth` | How the layer orders its groups (section 4). |
| `"sort_axis"` | `vec2` | `{0, 1}` | Axis for `Axis` mode; a larger projection is nearer. Normalized on read; a zero vector falls back to `{0, 1}`. |
| `"sort_depth_range"` | `vec2` `{near, far}` | `{0.12, 0.80}` | Deferred only: the depth range rank depths of this layer are spread over (section 6.3). The default is the spec 26 World band. |

`sort_mode()`, `sort_axis()`, `sort_depth_range()` are cached accessors
(`component.hpp`'s "Hot field pointer cache" pattern, as `camera_distance()`
in spec 25).

### 3.2 Pose sort fields

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"sort_order"` | `int32_t` | `0` | Primary key in `Index`/`YSort`/`Axis` layers; higher is in front. Within a group, orders the children (section 3.3). Ignored in `Depth` mode. |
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

`mesh_component::pivot()` returns the effective pivot. `local_cell_rect()`
spans `[-w * pivot.x, w * (1 - pivot.x)] x [-h * pivot.y, h * (1 - pivot.y)]`
(today's rect for the centre pivot), subdivided into grid cells as before.
Because every consumer (quad-tree AABBs, Forward/Deferred quads, picking,
selection outline, editor bounds) already goes through
`local_cell_rect()`, they all follow the pivot. Rotation and scale happen
around the origin, i.e. around the pivot.

The effective image pivot is a runtime cache on the component (not a
field, not serialized, not cloned; like `material_component`'s
`resolved_material_`), written by `sync_image_pivots()` (section 6.5).

## 4. Sort modes and keys

Within a layer, groups are drawn in ascending key order (later is in
front):

| Mode | Group key | Use |
|---|---|---|
| `Index` | `(sort_order, hierarchy index)` | Hand-layered scenes, UI, ground decals. Makes "unsorted" deterministic. |
| `Depth` | today's: `(-depth, texture)` per cell | Default; existing scenes. |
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
- `Depth` keeps today's semantics exactly, including Deferred's per-pixel
  depth test; it ignores `"sort_order"`, `"sort_offset"` and groups.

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
4. Forward appends quads in that order; Deferred assigns rank depths in
   that order (section 6.3); the transparent pass orders particles by the
   same keys.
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

### 6.3 Deferred: rank depth, kept apart from lighting depth

In Deferred, opaque overlap is decided by the depth test, not draw order,
so sorting alone changes nothing there. For a non-`Depth` layer:

- After `sort_cells()`, item `i` of `n` groups gets
  `sort_depth = far - (i + 0.5) / n * (far - near)` from
  `"sort_depth_range"` (front-most group nearest). Every cell of a group
  shares its group's value, minus a tiny per-item step
  (`(far - near) / n / (items_in_group + 1)`) so in-group order also
  survives the depth test.
- The geometry vertex gains a `sort_depth` float (`-1` = unset). The
  built-in geometry fragment shader writes
  `gl_FragDepth = sort_depth >= 0 ? sort_depth : base_depth + offset`.
- The **depth colour target** (what lighting reads) still gets
  `base_depth + offset`, so lights keep shading per-pixel relief and light
  positions relative to sprites are unchanged.

Rejected alternatives:

- *Map y to depth directly.* Needs a world y range per layer (today's
  clamping bug) and cannot express `"sort_order"`.
- *Keep per-pixel offsets in the depth test, scaled into the slot.* Depth
  texture values have no known maximum, and per-pixel interleaving between
  standing sprites is exactly what y-sorting replaces. A single sprite does
  not self-occlude, so a flat depth per sprite loses nothing.
- *Painter's algorithm with depth test `ALWAYS` for sorted layers.* Breaks
  the transparent pass and particles, which depth-test against the
  G-buffer.
- *Bind the zero depth texture and feed rank depth as `base_depth`.* Needs
  no shader change, but flattens lighting relief and moves sprites' lit
  height.

Rank depths also take sorted layers out of spec 07's "depth must stay in
`[0, 1]`" limit: `"sort_depth_range"` is validated inside `[0, 1]` once,
and authored depths on a sorted layer feed only lighting.

**Custom material shaders** replace the geometry fragment stage
(spec 07 "Material shaders") and write `gl_FragDepth` themselves. Their
contract gains the `v_sort_depth` input at the next free location, and they
must apply the same rule; a shader that does not keeps today's per-pixel
depth and can interleave on sorted layers (documented, not detected).
`demo_tint.frag.glsl` is updated. `web_deferred` and `sdl3_gl` run only the
built-in fragment shader for geometry, so they are covered by the built-in
change.

### 6.4 Particles and other per-object draws

Particles of an emitter take the emitter object's group position: in
Forward they are appended right after the group's last cell (existing
per-particle back-to-front order kept inside); in Deferred's transparent
pass their depth is the group's rank depth minus half a step, so they draw
in front of their own emitter and behind the next group. Video meshes and
animated meshes are mesh cells and need nothing extra. The text overlay is
a separate pass and stays unsorted (section 11).

### 6.5 Image pivot resolution: a per-frame sync, not the renderer

The quad-tree needs the pivot before culling, and culling happens before
the renderer resolves images. So the image pivot is resolved earlier, by
`sync_image_pivots()`, once per scene per frame in both edit and play mode
(animation does not tick in edit mode, but the editor still draws):

- Mesh with a `material_component`: the material's image
  (`material_asset::resolved_atlas()` + `image_name()`).
- Mesh with an `animated_mesh_component`:
  `animation_manager::current_frame_image_name()`; when empty (edit mode,
  no animation), the first frame of the selected animation; else the base
  name if it is itself an image.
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

/// @brief A layer's "sort_mode".
enum class sort_mode { Index, Depth, YSort, Axis };

/// @brief Total order of one sorting group within its layer
///        (DESIGN section 4). Compared lexicographically.
struct sort_key {
  int32_t order = 0;   ///< pose "sort_order".
  float primary = 0;   ///< axis projection, or hierarchy index for Index.
  float secondary = 0; ///< sort point x (0 for Index).
  uint64_t id = 0;     ///< object id: deterministic tie-break.
  auto operator<=>(const sort_key&) const = default;
};

/// @brief Where one sorted cell sits: its group's rank among the visible
///        groups and its index among the visible items of that group.
struct sort_rank {
  int32_t group = 0;
  int32_t group_count = 0;
  int32_t item = 0;
  int32_t item_count = 0;
};

/// @brief The top-level object of @p obj's layer containing @p obj.
object& group_root(object& obj);

/// @brief Key of the group rooted at @p root under @p lyr's mode.
///        Not meaningful for sort_mode::Depth.
sort_key group_key(const layer& lyr, object& root);

/// @brief Stable-sorts @p cells into draw order (back to front) for
///        @p lyr's mode: groups by group_key(), then within a group by
///        child "sort_order", hierarchy order, cell index. A no-op for
///        sort_mode::Depth (callers keep their own depth sort).
/// @param rank_out  Optional: receives, per cell after sorting, its
///        group's rank and its index within the group (Deferred rank
///        depth, section 6.3).
void sort_cells(layer& lyr, std::vector<mesh_cell_ref>& cells,
                std::vector<sort_rank>* rank_out = nullptr);

/// @brief Rank depth for item @p item of @p item_count in group @p rank of
///        @p group_count, spread over @p lyr's "sort_depth_range".
float rank_depth(const layer& lyr, int group, int group_count, int item, int item_count);

} // namespace bdg::genie
```

`group_key()` reads each group root's pose once; `sort_cells()` computes
keys once per group per call.

### 7.2 Layer, pose, mesh, atlas

- `layer`: `sort_mode() const`, `sort_axis() const` (normalized),
  `sort_depth_range() const` (clamped to `[0, 1]`, `near <= far`).
- `pose_component`: `sort_order() const`, `sort_offset() const`; the sort
  point is `sort_point(object&)` in `sort_order.hpp`.
- `mesh_component`: `vec2 pivot() const` (effective),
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
- Rank depths of a sorted layer stay strictly inside its
  `"sort_depth_range"`.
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

- Atlas `.meta` files get pivots: feet for characters, enemies, trees,
  rocks, props and buildings; centre (default) for ground chunks, FX, items
  and UI.
- `genie_scene.py`: standing images use `pivot_source: Image` and are
  placed by their feet (positions converted from today's centres, so
  layouts stay where they are); `world_depth()` is removed; the `World`
  layer is `YSort`; `Ground` stays `Depth`; `Canopy`/HUD layers use `Index`.
- `mover.py`: `depth_from_y`, `y_min`/`y_max`, `feet_offset` removed.
- spec 26 section 5.3's World band becomes the World layer's
  `"sort_depth_range"`.
- Each demo scene is re-baked and screenshotted in Forward and Deferred;
  physics/navigation demos are re-checked for collider placement
  (section 6.7).

## 11. Future work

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
