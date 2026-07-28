# src/scene — scene graph core

See [../../DESIGN.md](../../DESIGN.md) for the overall architecture.

All classes below are `bison::cloneable_dynamic<T>` (required so
`clone_ptr()` preserves concrete type through the tree, exactly like
`wish::ui_element`) and register in the `"genie"` namespace via
`register_engine_classes()` (`src/server/DESIGN.md`).

## Core types

- **`class component : public bison::cloneable_dynamic<component>`** — empty
  base, registered `"Component"`. Every gameplay component (physics,
  audio, animation, video, navigation — see each subsystem's own
  `DESIGN.md`) derives from this and lives in `src/scene/` alongside the
  core ones below, following the same field/registration pattern.
  - **`pose_component`** — `vec2 position` (a single vector field, accessed
    via `field_vector_view`/`vec2_field_view`, `src/math/DESIGN.md`; *not*
    `position_x`/`position_y` — per the root
    [DESIGN.md](../../DESIGN.md#architectural-decisions)'s vector-field
    decision, a vector-shaped value is always one field), `rotation`
    (`float`, radians), `vec2 scale` (default `{1, 1}`), `depth` (`float`,
    default `0` — base depth for the deferred rendering pipeline's geometry
    pass, see `src/render/DESIGN.md`; has no dedicated setter since it
    doesn't affect the XY culling AABB). For *array*-shaped fields (a list
    of points/AABBs/transforms), use `field_array_view`/`as_array` instead
    (`src/math/DESIGN.md`) — that is a different adaptor from the
    single-vector one `position`/`scale` use.
    Position/rotation/scale are written through dedicated bison-method
    setters (`set_position(x, y)`, `set_rotation(r)`, `set_scale(x, y)`,
    each still taking separate numeric arguments over the bison method-call
    boundary even though the underlying field is a single vector) rather
    than plain field writes — the setters walk up to the owning `layer` via
    the `userdata` parent back-pointer and mark the changed object's mesh
    cells (plus its subtree's) dirty in the render culling quad-tree (see
    `src/render/DESIGN.md`'s "Mesh-cell culling"). Plain field writes
    (deserialization, direct construction) don't dirty anything, which is
    safe because a freshly loaded/cloned `layer`'s quad-tree starts
    empty/dirty and rebuilds lazily on first query. Exposes a non-field C++
    helper `transform2d local_transform()` (not `const` -- `vec2_field_view`
    needs a mutable `bison::field&`).
  - **`mesh_component`** — `grid_cols`/`grid_rows` (`int32_t`, default `1`;
    `>1` produces a grid of quads rather than a single quad), `width`/
    `height` (world-space size of the full mesh).
  - **`material_component`** — `std::string material_name`, a lookup name
    (not a `dynamic_ptr`) resolved lazily to a `material_asset*` via
    `asset_manager::find()` on first access and cached in a non-field C++
    member, invalidated when `material_name` changes. See "Referencing
    assets from the scene tree" below.
  - **`light_component`** — a light source for the deferred rendering
    pipeline. `key_t light_type` (`"Point"` or `"Directional"`), `color3
    color` (a single vector field, default `{1, 1, 1}`; see
    `src/math/DESIGN.md`'s note on adding a `color3` math type), `intensity`
    (`float`, default `1.0`), `range` (`float`, default `200.0`, meaningful
    only for `"Point"`). Deliberately no position/direction fields — world
    position comes from the owning `object`'s `world_transform()`; a
    directional light's direction is *derived* by applying that transform to
    the canonical local vector `{0, -1}`. No spatial index of its own — see
    `src/render/DESIGN.md`.
  - **`text_component`** — a world-space text label drawn by the shared text
    overlay pass (`src/render/DESIGN.md`). `width`/`height` (default `0`,
    world-space box size, centered on the owning object's local origin —
    same convention as `mesh_component`), `std::string text`, `std::string
    font_name` (lookup name, same pattern as `material_name`), `color4
    color` (a single vector field, default `{1, 1, 1, 1}`, mirroring
    `material_asset`'s tint field — see `src/assets/DESIGN.md`).
    `resolved_font()` lazily resolves and caches the referenced `font_asset`,
    invalidated by `set_font_name()`.

### Referencing assets from the scene tree

Any field anywhere in the scene tree that refers to an asset
(`material_asset`, `sound_asset`, `font_asset`, ...) must store only the
asset's lookup name/id as a serialized field (a `std::string` or
`bison::key_t`), **never a `dynamic_ptr`/direct pointer**. `asset_manager`
(`src/assets/DESIGN.md`) caches exactly one instance per (class, path) —
that cache is the only reason two components referencing "the same
material" actually share state (e.g. a tint change is visible everywhere it
appears) instead of each getting an independent copy. A `dynamic_ptr` field
would break that: bison's `dynamic_ptr` is owned by whatever `dynamic` holds
it, so (de)serializing or `clone_ptr()`-ing a component with a `dynamic_ptr`
asset field produces its own private copy of the asset instead of a shared
reference, and two objects using "the same" material would silently
diverge. The resolved pointer is still cached, but only as a
**non-serialized C++ member** set lazily on first use and invalidated when
the id field changes, purely so hot per-frame code doesn't call
`asset_manager::find()` every frame.

Each of these name-setting setters (`material_component::set_material_name()`,
`text_component::set_font_name()`, `audio_source::set_sound_name()`,
`video_component::set_video_name()`) is also exposed as a bison method
(MIGRATION_PLAN.md step 7) -- unlike `animated_mesh_component::set_image()`/
`material_asset::set_image()`, which eagerly resolve via an `asset_manager&`
parameter not obtainable from within a generic bison method call, so those
two remain C++-only.

- **`class object : public bison::cloneable_dynamic<object>`** — the ECS
  entity. `"components"` field: a `dynamic_ptr` map keyed by component class
  name (generic named collection, matching wish's `Element::"children"`
  pattern). `"children"` field: nested `object`s, same pattern — a child's
  position is relative to its parent (`pose_component` transforms compose
  down the tree via `transform2d::compose`). `"name"` field for
  lookup/debugging. Non-field C++ helper `transform2d world_transform()
  const`, walking up the parent chain. This requires a parent
  back-reference which, per bison's `dynamic_ptr` tree-only (not graph)
  serialization, **must not** be a serialized field — it is a `userdata`-held
  raw pointer, set during a post-load tree walk (`link_parents()`) when the
  scene is constructed/deserialized. `set_component()`/`find_component()`/
  `add_child()`/`world_transform()` are each also exposed as bison methods
  (MIGRATION_PLAN.md step 7's public-API-surface audit) — `find_component()`
  returns the live component (shared ownership); `world_transform()` returns
  its `transform2d` as `"m00"`/`"m01"`/`"m10"`/`"m11"`/`"tx"`/`"ty"`.
- **`class layer : public bison::cloneable_dynamic<layer>`** — `"objects"`
  field (nested `object` children; objects within one layer render in no
  particular guaranteed order — only layers themselves are depth-sorted),
  `"order"` field (`int32_t`, depth-sort key; layers render back-to-front by
  ascending `order`), `"visible"` field (`bool`). Holds its render-culling
  `quad_tree` instance(s) as plain (non-`userdata`, non-field) C++ members —
  not `userdata`, since a `layer` may hold more than one independent index
  and `userdata_` is a single slot; also not `userdata` because
  `cloneable_dynamic<layer>::clone_ptr()` copies `userdata_` as a shallow
  `shared_ptr`, which would leave a cloned layer aliasing its source's quad
  tree. As plain members, they're simply left at their default-constructed
  (empty, dirty) state on clone, and lazily rebuild from the clone's own
  deep-cloned `"objects"` on first query — no custom `clone_ptr()` override
  needed. See `src/render/DESIGN.md` for the quad-tree itself. `add_object()`/
  `query()`/`remove_subtree()` are each also exposed as bison methods
  (MIGRATION_PLAN.md step 7); `query()`'s `mesh_cell_ref::obj` (a raw
  pointer) is returned as the object's own `"id"` field, not a `dynamic_ptr`
  — the same id-not-pointer rule `src/events/DESIGN.md` documents for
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
  `find_object()` are each also exposed as bison methods (MIGRATION_PLAN.md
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
