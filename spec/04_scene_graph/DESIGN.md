# 04_scene_graph — scene graph core (`src/scene`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for the overall architecture.

All classes below are `bison::cloneable_dynamic<T>` (required so
`clone_ptr()` preserves concrete type through the tree, exactly like
`wish::ui_element`) and register in the `"genie"` namespace via
`register_engine_classes()` (`spec/05_server/DESIGN.md`).

## Core types

- **`class component : public bison::cloneable_dynamic<component>`** — empty
  base, registered `"Component"`. Every gameplay component (physics,
  audio, animation, video, navigation — see each subsystem's own
  `DESIGN.md`) derives from this and lives in `src/scene/` alongside the
  core ones below, following the same field/registration pattern.
  - **`pose_component`** — `vec3 position` `(x, y, z)` in world units, `z`
    the height (a single vector field, accessed via `field_vector_view`,
    `spec/02_math/DESIGN.md`; *not* `position_x`/`position_y` — per the root
    [DESIGN.md](../01_core_architecture/DESIGN.md#architectural-decisions)'s vector-field
    decision, a vector-shaped value is always one field; see
    [spec/56_scene_grid/DESIGN.md](../56_scene_grid/DESIGN.md) section 3.2),
    `rotation` (`float`, radians), `vec2 scale` (default `{1, 1}`),
    `sort_order` (`int32_t`) and
    `vec2 sort_offset` (draw-order key and sort point on a sorted layer,
    [spec/27_sprite_sorting/DESIGN.md](../27_sprite_sorting/DESIGN.md)
    section 3.2). For *array*-shaped fields (a list
    of points/AABBs/transforms), use `field_array_view`/`as_array` instead
    (`spec/02_math/DESIGN.md`) — that is a different adaptor from the
    single-vector one `position`/`scale` use.
    Position/rotation/scale are written through dedicated bison-method
    setters (`set_position(x, y[, z])`, `set_rotation(r)`, `set_scale(x, y)`,
    each still taking separate numeric arguments over the bison method-call
    boundary even though the underlying field is a single vector) rather
    than plain field writes — the setters walk up to the owning `layer` via
    the `userdata` parent back-pointer and mark the changed object's mesh
    cells (plus its subtree's) dirty in the render culling quad-tree (see
    `spec/07_rendering/DESIGN.md`'s "Mesh-cell culling"). Plain field writes
    (deserialization, direct construction) don't dirty anything, which is
    safe because a freshly loaded/cloned `layer`'s quad-tree starts
    empty/dirty and rebuilds lazily on first query. Exposes a non-field C++
    helper `transform2d local_transform()` (not `const` -- `vec2_field_view`
    needs a mutable `bison::field&`). `position()` is a cached read accessor
    (see "Hot field pointer cache" below).
  - **`sprite_component`** — `grid_cols`/`grid_rows` (`int32_t`, default `1`;
    `>1` produces a grid of quads rather than a single quad), `width`/
    `height` (world-space size of the full mesh). `cell_count()`/
    `local_cell_rect()` read all four through cached accessors (`grid_cols()`/
    `grid_rows()`/`width()`/`height()`) -- see "Hot field pointer cache"
    below. Also the sprite surface
    ([spec/42_sprite_surface/DESIGN.md](../42_sprite_surface/DESIGN.md)):
    `"image"` (`"<atlas path>#<image name>"`, a lookup name resolved lazily
    by `resolved_atlas()` and cached in a non-field C++ member, invalidated
    when the atlas path changes; see "Referencing assets from the scene
    tree" below), `color4 color` (the tint), `emissive`, and a sprite
    shader (`shader_name`, `shader_params`, `shader_textures`). Animation
    playback shows its frame through a runtime-only frame override, never
    by writing `"image"`.
  - **`light_component`** — a light source for the deferred rendering
    pipeline. `key_t light_type` (`"Point"`, `"Directional"` or
    `"Ambient"` -- a flat `color * intensity` added to every lit pixel),
    `float elevation` (degrees, Directional only: tilts the light out of the
    scene plane so it also lights flat surfaces; 0 = purely horizontal),
    `color3
    color` (a single vector field, default `{1, 1, 1}`; see
    `spec/02_math/DESIGN.md`'s note on adding a `color3` math type), `intensity`
    (`float`, default `1.0`), `range` (`float`, default `200.0`, meaningful
    only for `"Point"`). Deliberately no position/direction fields — world
    position comes from the owning `object`'s `world_transform()`; a
    directional light's direction is *derived* by applying that transform to
    the canonical local vector `{0, -1}`. No spatial index of its own — see
    `spec/07_rendering/DESIGN.md`.
  - **`text_component`** — a world-space text label drawn as geometry at its
    object's sort position (spec/34_post_processing/DESIGN.md section 3.8;
    `lit`, `align`, `outline_*`, `shadow_*` fields). `width`/`height` (default `0`,
    world-space box size, centered on the owning object's local origin —
    same convention as `sprite_component`), `std::string text`, `std::string
    font_name` (lookup name, same pattern as the mesh's `"image"`), `color4
    color` (a single vector field, default `{1, 1, 1, 1}`, mirroring
    `sprite_component`'s tint field — see `spec/03_assets/DESIGN.md`).
    `resolved_font()` lazily resolves and caches the referenced `font_asset`,
    invalidated by `set_font_name()`.
  - **`tilemap_component`** (`"TilemapComponent"`, script alias
    `tilemap`) — one tile layer: `tileset` (lookup name), `cell_size`,
    sparse `chunks` (one `[cx, cy, 256 ids]` vector per non-empty 16 × 16
    chunk), tint, emissive, collision settings and a paint `seed`. Each
    chunk is its own quad-tree entry (`kTilemapChunkCell`); writes go
    through `set_tiles()`, which bumps chunk revisions and marks the
    object dirty. `layer::insert_object_cells()` also binds the
    component's unserialized `component_owner` userdata, so a tilemap
    loaded from disk follows its object's transform. See
    [spec/30_tilemaps/DESIGN.md](../30_tilemaps/DESIGN.md) section 3.3.

### Draw order within a layer

Layers render in `"order"`. Within a layer, `"sort_mode"` (`Index` by
default, `YSort`, `Axis`; the former `Depth` mode and pose `"depth"` were
removed by [../56_scene_grid/DESIGN.md](../56_scene_grid/DESIGN.md) section
3.7) orders the objects, a top-level object
and its subtree sorting as one group; `sprite_component`'s `"pivot"`/
`"pivot_source"` place a quad around a pivot, usually its atlas image's
feet. One shared implementation (`src/scene/sort_order.hpp`) serves drawing
(it is the only thing that decides overlap, spec 28) and picking. See
[spec/27_sprite_sorting/DESIGN.md](../27_sprite_sorting/DESIGN.md).

### Referencing assets from the scene tree

Any field anywhere in the scene tree that refers to an asset
(`atlas_asset`, `sound_asset`, `font_asset`, ...) must store only the
asset's lookup name/id as a serialized field (a `std::string` or
`bison::key_t`), **never a `dynamic_ptr`/direct pointer**. `asset_manager`
(`spec/03_assets/DESIGN.md`) caches exactly one instance per (class, path) —
that cache is the only reason two components referencing "the same
atlas" actually share state (e.g. a reloaded page is visible everywhere it
appears) instead of each getting an independent copy. A `dynamic_ptr` field
would break that: bison's `dynamic_ptr` is owned by whatever `dynamic` holds
it, so (de)serializing or `clone_ptr()`-ing a component with a `dynamic_ptr`
asset field produces its own private copy of the asset instead of a shared
reference, and two objects using "the same" atlas would silently
diverge. The resolved pointer is still cached, but only as a
**non-serialized C++ member** set lazily on first use and invalidated when
the id field changes, purely so hot per-frame code doesn't call
`asset_manager::find()` every frame.

Each of these name-setting setters (`sprite_component::set_image()`,
`sprite_component::set_shader_name()`, `text_component::set_font_name()`, `audio_source::set_sound_name()`,
`video_component::set_video_name()`) is also exposed as a bison method
(spec/18_architecture_migration/PLAN.md step 7) -- unlike `animated_sprite_component::set_image()`,
which eagerly resolves via an `asset_manager&` parameter not obtainable from
within a generic bison method call, so it remains C++-only.

- **`class object : public bison::cloneable_dynamic<object>`** — the ECS
  entity. `"components"` field: a `dynamic_ptr` map keyed by component class
  name (generic named collection, matching wish's `Element::"children"`
  pattern). `"children"` field: nested `object`s, same pattern — a child's
  position is relative to its parent (`pose_component` transforms compose
  down the tree via `transform2d::compose`). `"name"` field for
  lookup/debugging. Non-field C++ helper `transform2d world_transform()
  const`, walking up the parent chain through `linked_parent()` and
  `pose()`, two memos that hold what they cached and revalidate it by
  pointer on every call (spec/59_main_loop_performance/DESIGN.md
  section 3.3). This requires a parent
  back-reference which, per bison's `dynamic_ptr` tree-only (not graph)
  serialization, **must not** be a serialized field — it is a `userdata`-held
  raw pointer, set during a post-load tree walk (`link_parents()`) when the
  scene is constructed/deserialized. `set_component()`/`find_component()`/
  `add_child()`/`world_transform()` are each also exposed as bison methods
  (spec/18_architecture_migration/PLAN.md step 7's public-API-surface audit) — `find_component()`
  returns the live component (shared ownership); `world_transform()` returns
  its `transform2d` as `"m00"`/`"m01"`/`"m10"`/`"m11"`/`"tx"`/`"ty"`. `id()`
  is a cached read accessor for `"id"` (see "Hot field pointer cache" below)
  -- every per-frame manager keys its own live-state map off it.
  `add_child()` runs `link_parents()` on the parent itself, so a child added
  over RMI (where `link_parents()` isn't reachable) is immediately linked.
  An `Object` instantiated over RMI gets its `"id"` from a `"__construct"`
  hook (and an optional `"name"` from the instantiate params), matching
  `object::create()`. A `"tags"` field (comma-separated string) and a
  `has_tag(tag)` bison method serve gameplay scripts
  (spec/23_scripting/DESIGN.md). A hidden `"prefab_node"` (`key_t`, 0 =
  none) is the object's node id within the prefab it came from, and a
  `PrefabInstanceComponent` on an instance root links it to its `.prefab`
  ([../24_prefabs/DESIGN.md](../24_prefabs/DESIGN.md)).

### Exposure to game scripts

`Component`, `Object`, `Scene` and `Layer` carry the `Scriptable` class
attribute, so every field and method of every scene class is reachable from
game scripts by reflection; each component class also names its script
shortcut with `ScriptAlias` (`obj.pose`, `obj.rigidbody`, ...), and
`pose_component`'s position/rotation/scale route script writes through
their setters (`ScriptSetter`) so culling stays correct. Structural fields
(`"components"`, `"children"`, `"id"`) are `ScriptReadOnly`. See
spec/23_scripting/DESIGN.md section 7.

### Building and reading scenes over RMI

Methods that take or return an object (`Scene.add_layer`/`find_object`,
`Layer.add_object`, `Object.set_component`/`find_component`/`add_child`)
read object parameters with `resolve_ref_param()` and write object results
with `set_ref_result()` (`ref_param.hpp`): in-process callers pass and get
the objects themselves; a `genie::client` passes RMI object ids and gets
ids back to wrap in proxies, so it can assemble and edit a scene on the
server without ever holding it. Name/id/class parameters go through
`key_param()`, which also accepts strings and int hashes. See
`spec/05_server/DESIGN.md`, "Object references over RMI".

### Hot field pointer cache

`object`/every `component` subclass is walked once or more per frame by the
render passes and the per-frame managers (`physics_manager`, `audio_manager`,
`animation_manager`, `video_manager`, `particle_manager`, `nav_manager`).
Fields read on (nearly) every visit go through `cached_field()`/
`cached_field_or<T>()`/`ensured_field()` (`src/scene/component.hpp`), which
remember where the field is, or that it is missing, in a `mutable
bison::field_cache` member instead of re-resolving it via `findField()`/`get_as()`/`operator[]` on every call.
Covered so far: `object::"id"` and its `"components"` collection field (the
latter cached inside `find_component()`, called at least once per ancestor
per object per frame via `world_transform()`'s recursive walk);
`layer::"visible"`; `pose_component::"position"/"rotation"/"scale"`;
`sprite_component::"grid_cols"/"grid_rows"/"width"/"height"`;
`rigidbody_component`'s Box2D material/body fields plus `"velocity"`/
`"pending_velocity"`/`"velocity_request_id"`/`"pending_impulse"`/
`"impulse_request_id"` (re-read/written every fixed physics sub-step, not
just at body creation -- `"body_type"`/`"shape"`/`"width"`/`"height"`/
`"radius"` stay plain `get_as()`, read only once at creation);
`audio_source`/`audio_listener`/`video_component`'s per-tick playback/
spatialization fields (mirroring each other's `set_play_state()` pattern);
`animated_sprite_component`/`light_component`/`text_component`'s per-frame
render fields (`"color"`, `"animation"`/`"playing"`/`"loop"`/`"iterations"`/
`"frame_rate"`, `"light_type"`/`"intensity"`/`"range"`, `"text"`); every
`*_component::"sound_name"/"font_name"/"video_name"/"image"/"shader_name"`
lookup-name field feeding a `resolved_*()` cache; `particle_emitter_component`'s
per-emitter-per-tick fields plus its per-*spawn* range fields (`"initial_
speed"`/`"tint_min"`/`"tint_max"`/`"life"`/`"size"`/`"initial_direction_
spread_degrees"` -- read once per particle spawned, not just once per tick);
`particle_attractor_component`/`particle_force_field_component`'s per-tick
force fields; `nav_blocking_component::"blocking"` (read every `nav_manager`
tick, unlike its sibling `"shape"`/`"width"`/`"height"`/`"radius"` fields,
which `nav_manager.cpp`'s `shape_world_aabb()`/`point_in_shape_local()` read
generically off a `const bison::dynamic&` shared with `nav_terrain_component`/
`rigidbody_component` -- not worth a typed split for that one hot caller).

Safe because `bison::dynamic` never erases a named-key field once created and
its `fields_` map never invalidates existing entries' addresses on insert/
erase of other keys, so a field's pointer is stable for its owning instance's
lifetime once resolved -- mirrors `wish::ui_element`'s identical hot-field
caching (`extern/wish/CLAUDE.md`'s "Performance: hot-path bison::dynamic
field access" section), as free functions rather than members since more
than one unrelated class hierarchy here needs them (every `component`
subclass, `object`, `layer`), none of which derive from each other. Only
worth adding for a field genuinely read at real per-frame (or per-spawn)
volume across (nearly) every instance of a class -- not for a field read
once per call, from a cold/debug or editor-interaction path (e.g. the
transform gizmo's drag-start/drag-commit handlers in `genie_ui_renderer.cpp`,
each a one-shot read per user action), or for a field resolved generically
off a `const bison::dynamic&` shared across component types with only one
hot caller.
- **`class layer : public bison::cloneable_dynamic<layer>`** — `"objects"`
  field (nested `object` children; objects within one layer render in no
  particular guaranteed order — only layers themselves are depth-sorted),
  hidden `"name"` field (the readable name of the layer's key in its scene:
  `scene::add_layer()` records it from bison's key-name registry and
  `scene::load()` re-registers it, so a scene loaded in a fresh process
  shows and addresses its layers by name),
  `"order"` field (`int32_t`, depth-sort key; layers render back-to-front by
  ascending `order`), `"visible"` field (`bool`), and the parallax fields
  `"camera_distance"` (`float`, default 1) and `"screen_space"` (`bool`) with
  their `camera_distance()`/`parallax_scale()`/`layer_to_view()` helpers and
  `layer_view()` (spec/25_camera_parallax/DESIGN.md). Holds its render-culling
  `quad_tree` instance(s) as plain (non-`userdata`, non-field) C++ members —
  not `userdata`, since a `layer` may hold more than one independent index
  and `userdata_` is a single slot; also not `userdata` because
  `cloneable_dynamic<layer>::clone_ptr()` copies `userdata_` as a shallow
  `shared_ptr`, which would leave a cloned layer aliasing its source's quad
  tree. As plain members, they're simply left at their default-constructed
  (empty, dirty) state on clone, and lazily rebuild from the clone's own
  deep-cloned `"objects"` on first query — no custom `clone_ptr()` override
  needed. See `spec/07_rendering/DESIGN.md` for the quad-tree itself. `add_object()`/
  `query()`/`remove_subtree()` are each also exposed as bison methods
  (spec/18_architecture_migration/PLAN.md step 7); `query()`'s `mesh_cell_ref::obj` (a raw
  pointer) is returned as the object's own `"id"` field, not a `dynamic_ptr`
  — the same id-not-pointer rule `spec/08_events/DESIGN.md` documents for
  `event_manager::source_id`.
- **`class scene : public bison::cloneable_dynamic<scene>`** — `"layers"`
  field, `"name"` field. `refresh_layers_order()`/`for_each_layer_ordered()`
  depth-sort `"layers"` by each layer's `"order"` field, caching the sorted
  key sequence — a from-scratch reimplementation of
  `wish::ui_element::refresh_children_order()`'s algorithm applied to
  `scene::"layers"`/`layer::"order"` (not a direct call into wish's version,
  which is hardcoded to `ui_element`). `layer`/`object` have no equivalent
  ordering of their own — only `scene::"layers"` needs it.
  `scene::save(path, resource_dir)` / `static scene::load(path,
  resource_dir)` are thin wrappers around `bison::stream_serializer`/
  `stream_deserializer` plus `dynamic::deserialize_instance()`. `load()`
  opens the stream with exceptions enabled on `failbit`/`badbit` so a
  truncated/corrupted file surfaces as a thrown `std::runtime_error` instead
  of a partially-built tree, then calls `link_parents()` on every layer's
  root objects before returning. `add_layer()`/`reindex_objects()`/
  `find_object()` are each also exposed as bison methods (spec/18_architecture_migration/PLAN.md
  step 7) — `save()`/`load()` are deliberately *not*: both need a raw
  `resource_dir` filesystem path, which would bypass the session's own
  sandboxing if taken as a bison method parameter (the sandboxed equivalent,
  `scene_manager::load()`, is exposed instead). `find_object()`'s bison
  method wraps the returned raw `object*` in a non-owning (no-op-deleter)
  `dynamic_ptr`, matching `src/editor/scene_path.hpp`'s `resolve_object()`
  contract: resolve, use immediately, never retain past the current call.

## Named-collection mutation pitfall

Every collection-field mutator (`object::add_child()`,
`object::set_component()`, `layer::add_object()`, `scene::add_layer()`) goes
through a shared `set_collection_entry()` helper that always assigns a
**wholly new** `dynamic_ptr` to the field rather than fetching-and-mutating
whatever it currently holds. A freshly-instantiated `object`/`layer`/`scene`
that has never had its collection field explicitly assigned is holding the
*class prototype's own default* `dynamic_ptr` value: bison's lazy
per-instance field cache copies the *field*, and since `dynamic_ptr` is a
`shared_ptr`, that copy aliases the exact same pointee as the prototype's
default (and every other not-yet-written sibling instance). Fetching that
default and inserting into it in place silently corrupts every other
instance's default collection too — concretely, this can make one
freshly-built `object` appear as its own descendant, infinite-looping
`link_parents()`. Always replace the field wholesale, matching wish's own
convention for `"children"`-style fields, rather than mutating a fetched
`dynamic_ptr` collection in place.

## Component lookup on an object

`object::find_component()` remembers its answer, "none" included, for the
classes asked about every frame (`hot_component`: pose, sprite, animated
sprite, text, tilemap, tile sprite, particle emitter, occluder, video,
light), and `object::component_as<T>()` also remembers the typed pointer, so
the `dynamic_cast` is made once (spec/66 CPU-5). `set_component()`,
`remove_component()`, the collection helpers, `link_parents()` and replacing
the whole `"components"` field are seen by the object. Code that writes an
entry into the collection by hand calls `components_changed()`.

## Component index

Per-frame subsystems (physics, audio, particle, animation, video,
navigation, plus the renderer's own component-scanning passes) each need to
find the small subset of objects carrying one particular component class,
out of a scene that can have thousands of objects that are purely static
level geometry. Doing that by walking every object every frame
(`layer::for_each_descendant()` + `object::find_component()` +
`dynamic_cast`, repeated once per manager) is the same "spend O(scene) to
find O(matches)" problem the quad tree above already solves for *spatial*
queries — this section solves it for *component-type* queries, at the same
granularity and with the same clone-safety story: a plain, non-`userdata`,
non-serialized `layer` member (`component_index_`, a `key_t` → vector of
`{object*, component*}` entries) that starts unbuilt on every fresh/cloned
`layer` and rebuilds lazily on first use.

Each entry captures its owning `object*` directly at
`rebuild_component_index()` time, rather than recovering it later via a
component's `component_owner` userdata (the mechanism `object::find_component()`-style
code has no need for, since it already starts from the object). That
userdata is deliberately never serialized (`component.hpp`'s doc comment),
so it is null for any component freshly loaded from disk until something
calls `set_component()` on it again — which, for a loaded scene, may never
happen. Recovering the owner from userdata at query time would silently
skip every such component; storing it in the index entry instead sidesteps
the whole issue.

Removing a subtree does not search the index once per component. The
removed components are noted and their entries are dropped in one pass,
keeping the order of the rest (the light order relies on it), before the
index is next read or added to; a visit in progress skips them (spec/66
CPU-8).

It lives on `layer`, not `scene`, for the same reason the quad tree does:
`"visible"` is a per-layer field, and `layer` is already the granularity
every manager's visibility check operates at. `scene::for_each_component()`
is a thin wrapper that walks layers in render order (same as
`for_each_layer_ordered()`), skips invisible ones, and delegates into each
visited layer's own index — so a manager migrated from the old walk to this
API sees identical results, computed over each layer's pre-filtered index
instead of its whole object subtree.

**Idle objects cost nothing per frame** (spec/66 WP2). Three answers derived
from the tree are kept and refreshed only when it changes:

- *Id index* (`scene::find_object()`). `layer` adds and removes entries as it
  attaches and removes subtrees; `scene::ensure_object_index()` rebuilds only
  when `component_generation()` shows a change nobody applied (a layer added or
  removed, a raw collection write followed by `invalidate_component_index()`).
  Generations come from one process-wide counter, so equal values never refer
  to different structures.
- *Sprite queue* (`layer::queue_sprite_sync()`, spec/27 section 6.5):
  `mark_dirty()` and structural changes queue what they touch. Code that writes
  a sprite's inputs raw must call `mark_dirty()` or
  `component::queue_sprite_sync()`; an RMI `set` does it through bison's
  `__setter` hook on `Component`.
- *Index sort order*: ranks are computed for the visible groups only.

Keep such caches as members of the scene or layer, never in a map keyed by
pointer (a new scene can take a destroyed one's address).

A full rebuild of the component index visits in tree order; a
precise attach (below) appends, so a spawned object's components come last
until the next rebuild. No consumer depends on that order: the renderer
sorts what it draws.

**Invalidation is coarse on attach, except for a fresh subtree, and precise
on detach.**

- *Attach* of a subtree that was never linked to a layer
  (`layer::add_object()`/`object::add_child()` with a fresh object: a
  spawn, a network placement, a prefab instance, a loaded object) is
  precise: `layer::attach_subtree()` links and appends just that subtree
  (spec/59_main_loop_performance/DESIGN.md section 3.4). Anything else —
  `layer::link_objects()` after `scene::load()` deserializes straight into
  `"objects"`, an object re-added or moved (it may still be indexed where it
  was) — marks the whole index stale (`component_index_built_ = false`)
  rather than trying to update it precisely. Those paths are too varied to
  hook precisely without risking one being missed — the same reasoning the
  quad tree's own `built_` flag already relies on. `object::set_component()`
  does the same coarse invalidate when it can find its object's owning
  layer, purely as a steady-state optimization (so editing an
  already-attached object doesn't force a full-layer rebuild on every
  other component's next query too) — it is not load-bearing for
  correctness, since a component very commonly gets attached *before* an
  object is ever added to a layer (`owning_layer` is null at that point),
  and `link_objects()`'s coarse invalidate is what actually covers that
  case once the object is attached.
- *Detach* (`layer::remove_subtree()`, called by every object-removal/
  reparent path *before* the object is erased from its collection) is
  precise: it walks just the removed subtree and prunes exactly those
  component pointers from `component_index_`. This has to be precise, not
  lazy, because a stale entry here is an actual dangling `component*`, not
  just an out-of-date cache — the object may be destroyed moments later.
  `object::remove_component()` is the *only* supported way to detach a
  single component (as opposed to removing the whole object); the editor's
  `add_component_command::undo()`/`remove_component_command::redo()` both
  route through it rather than calling `remove_collection_entry()` on
  `"components"` directly, which is what makes this the one path that can
  ever detach a component.

Net guarantee: the index is never wrong for longer than until the next
`for_each_component()` call on that layer. Every mutation path either
updates it precisely (`layer::remove_subtree()`, `layer::attach_subtree()`)
or forces a full rebuild on next use (`layer::link_objects()`, a re-attach,
`object::set_component()`) — there is
no path that leaves it silently stale indefinitely.

Migrated onto this index: `physics_manager`, `audio_manager`,
`particle_manager`, `animation_manager`, `video_manager`, `nav_manager`'s
per-frame walk, and `genie_ui_renderer.cpp`'s `TextComponent`/
`ParticleEmitterComponent`/`LightComponent` collection passes.
**Deliberately left as full-tree/`for_each_descendant()` walks**: every
`genie_ui_renderer.cpp` pass whose primary lookup is already driven by
`layer::query()` (the mesh quad-tree above) — `find_object_at_point()`,
`render_wireframe_overlay()`, and both render modes' geometry passes. Those
already run in O(matches) via the spatial index; a `SpriteComponent`,
`VideoComponent` or `AnimatedSpriteComponent` lookup on an
already-culled candidate object is a single `find_component()` map lookup,
not a tree walk, so routing it through `component_index_` too would add a
second index with no matching win.

**Change counter.** `layer::component_generation()` increments on every
`invalidate_component_index()` and `remove_subtree()`;
`scene::component_generation()` mixes every ordered layer's identity,
generation and visibility. Equal values mean a list a consumer built from
`for_each_component()` is still current, so per-frame managers can keep
theirs instead of rebuilding it (spec/59_main_loop_performance/DESIGN.md
section 3.1).
