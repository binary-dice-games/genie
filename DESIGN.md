# genie — Architecture & Design (Iteration 1: Rendering)

## 1. Overview

genie is a 2D game engine built as a set of bison classes layered on top of
wish's session, RMI, and rendering infrastructure. wish already provides a
transport-agnostic remote-object tree, a renderer abstraction (SDL3 windowed,
web via browser WebGL2), and Dear ImGui draw-command plumbing; genie reuses
all of it rather than inventing a parallel rendering stack.

**Goal of this iteration**: host a `Viewport` UI element inside a genie
application, load a `scene` containing several `object`s that each render a
textured quad, and render that scene into the `Viewport` using whichever
renderer is active (SDL3 or web) — including basic culling and an offscreen
render target for post-processing.

**Explicit non-goals for this iteration** (deferred to later iterations):
- Physics / collision.
- Gameplay logic, scripting, input handling.
- Animation.
- Audio.
- A real shader/material system (this iteration has a single implicit
  alpha-blended textured-quad "shader").
- Multiple cameras, camera blending, split-screen.
- Networked multiplayer beyond what wish's RMI transport already gives for
  free (a single client driving a single session is the target topology).

---

## 2. `genie::context` — session state

New file `src/server/genie_context.hpp/.cpp`:

```cpp
class context : public wish::context {
 public:
  using wish::context::context;

  // Session-scoped singleton, mirrors file_service/style_service. Centralizes
  // all handling of scenes -- loading, unloading, lookup by name -- so scenes
  // are not stored directly on the context. Multiple scenes may be loaded at
  // once (e.g. a menu scene and a gameplay scene); they are isolated from
  // each other and looked up by name, not nested inside one another.
  // Loaded/unloaded explicitly via RMI, not implicitly by a Viewport.
  scene_manager_ptr scene_manager;

  // Session-scoped singleton, mirrors file_service/style_service.
  asset_manager_ptr asset_manager;
};
```

A `Viewport` is an ordinary `ui_element` living in `wish::context::ui_objects`
/ `top_level_objects` like any other widget — it does not need its own
registry. It just holds a `scene` field naming which loaded scene to render
(see §6).

`genie::server : public wish::server` overrides:
- `on_create_context()` → returns `std::make_unique<genie::context>(session_id)`.
- `on_session_created(wish::context&)` → downcasts to `genie::context&` and
  constructs `s.asset_manager = asset_manager::instantiate(s.resource_dir,
  sync_ctx)` (Step 5 settled on also passing the session's `sync_context_ptr`,
  alongside `resource_dir` -- the background decode thread needs it to take
  `context_wlock` when flipping an asset's `state` field and marking
  `context::dirty`; `asset_manager` holds it as a `sync_context_ptr` member
  for its lifetime, exactly like `form::sync_ctx_`), and similarly constructs
  `s.scene_manager = scene_manager::instantiate(sync_ctx)`. No scenes are
  created here; scenes are loaded explicitly by client/editor RMI calls
  against `scene_manager` once the session exists.
- `on_create_object()` override that extends wish's `find_singleton_service`-
  style dispatch ([context.cpp:29-41](extern/wish/src/context/context.cpp)) to
  also special-case the `asset_manager`'s and `scene_manager`'s class keys,
  returning the session's existing instance instead of constructing a fresh
  one via `instantiate()`.

A new free function `register_engine_classes()` (`src/server/genie_registry.hpp/.cpp`,
mirroring wish's `register_all()` in [registry.cpp](extern/wish/src/server/registry.cpp))
is called once from `genie::server` construction, before delegating to
`wish::server::start()`. It registers every genie class in a new `"genie"`
bison namespace, kept separate from `"wish"`'s registry map. The one
exception is `Viewport`, which must register in `"wish"` (see §6).

---

## 3. Math library (`src/math/`)

Header-only, **no** dependency on bison or wish — genie uses its own 2D math
types rather than reusing ImGui's `ImVec2`, so the math layer stays testable
and reusable independent of the UI/render stack. Conversion to `ImVec2`
happens only at the render boundary, inside `render_viewport` (§7) — never in
the math headers themselves.

### SIMD policy

`src/math/simd_config.hpp` centralizes SIMD availability detection for all
three headers below: on x86-64, SSE2 is part of the baseline ABI (both
GCC/Clang via `__SSE2__` and MSVC via `_M_X64`/`_M_AMD64`), so it's used
with zero extra build flags; every other target (ARM, wasm, 32-bit x86
without `/arch:SSE2`) falls back to a plain scalar loop, selected entirely
at **compile time** — there is no runtime CPU dispatch. Defining
`GENIE_MATH_FORCE_SCALAR` forces the fallback path even on x86-64, which is
how `genie_math_tests_scalar_fallback` (below) exercises it from ordinary
dev/CI machines.

Only **batch** operations (many `vec2`/`rect` at once) use SIMD. Single-value
operations (`vec2::dot`, `::length`, `transform2d::apply`, ...) stay plain
scalar code: at 2-4 floats per call, intrinsic load/shuffle overhead is more
likely to lose to scalar code than beat it, and it would bloat every header
for no real gain. The batch functions exist because genie's actual hot
paths — transforming every vertex of a mesh by one world matrix, computing
world AABBs for every mesh cell when a layer's quad-tree rebuilds,
broad-phase culling one query rect against many candidates — operate on
*lists* against one shared value, not on isolated pairs.

- `src/math/vec2.hpp` — `struct vec2 { float x, y; };` with `+ - * /`
  (scalar and component-wise), `dot`, `length`, `normalized`. Batch free
  functions (`bdg::genie::`, not members, since there's no `this` to batch
  against): `add_batch`, `sub_batch`, `scale_batch`, `dot_batch`,
  `length_batch`, `normalize_batch` — each processes two `vec2` (4 floats)
  per SSE2 register where available.
- `src/math/transform2d.hpp` — `struct transform2d`, a 2D affine transform
  (translation, rotation, non-uniform scale, shear) stored as a 3x2 matrix.
  - `transform2d::compose(const transform2d& parent, const transform2d& local)`
    — builds a child's world transform from its parent's world transform and
    its own local transform. This is what `object::world_transform()` (§5)
    uses when walking up the scene tree.
  - `apply(vec2 point)` — transforms a point (includes translation).
  - `apply_vector(vec2 dir)` — transforms a direction (ignores translation).
  - `apply_batch(const vec2* in, vec2* out, size_t count)` /
    `apply_vector_batch(...)` — the same two operations applied to many
    points at once, for the mesh-vertex-transform hot path in
    `render_viewport` (§7); two points per SIMD register.
  - `transform_rect(const rect&)` — the rotation-aware world AABB of a rect
    (transforms center + half-extent via the matrix's absolute value,
    *not* a naive re-wrap of the transformed min/max corners, which would
    be wrong under rotation — this is the standard Arvo AABB-transform
    trick). `transform_rect_batch(...)` — the batched form used by
    `layer::rebuild_quad_tree()` (§7.2) to recompute every mesh cell's
    world AABB from the same world matrix in one pass; one rect (already
    exactly 4 floats: center.x/y + half-extent.x/y) per SIMD register.
  - `inverse()`.
- `src/math/rect.hpp` — `struct rect { vec2 min, max; };` with
  `intersects(const rect&)` / `contains(vec2)`, used for AABBs and the
  quad-tree (§7), plus `intersect_ray(vec2 origin, vec2 dir) -> ray_hit`
  (segment/rect intersection via the slab method, for line-of-sight checks
  — `dir`'s length is the segment's reach, not a normalized direction;
  `ray_hit{bool hit, vec2 in_point, vec2 out_point}`). Batch free functions
  test a *fixed* value against a list (matching the actual query shape —
  one viewport/quad-tree-node against many candidates, one line-of-sight
  segment against many obstacles, or one click point against many
  candidate rects — rather than zipping two arbitrary lists together):
  - `intersects_batch(query, rects[], out_bool[], count)` vectorizes the
    per-rect overlap test as `max(mins) <= min(maxes)` instead of four
    scalar comparisons.
  - `contains_batch(rect, points[], out_bool[], count)` — many points
    against one rect (e.g. "which of these objects' positions are inside
    the viewport"); packs two points per register.
  - `contains_batch(rects[], point, out_bool[], count)` — the reverse: one
    point against many rects (e.g. "which object is under the mouse
    click"). A point is a zero-size rect, and a zero-size rect
    intersecting `rects[i]` is exactly `rects[i].contains(point)`, so this
    is implemented as `intersects_batch({point, point}, rects, ...)`
    rather than a second hand-written SIMD kernel.
  - `intersect_ray_batch(origin, dir, rects[], ray_hit_out[], count)` — the
    batched form of `intersect_ray`, one rect's worth of slab-test algebra
    (4 floats: two axes × near/far plane) per SIMD register.

### Bridging to `bison::dynamic` fields (`src/math/field_array_view.hpp`)

`bison::dynamic` has no native `vec2`/`rect`/`transform2d` field type — only
flat `std::vector<float>` (see §5's `pose_component` note: a *single*
`vec2`-shaped field is still stored as separate `*_x`/`*_y` floats, and that
convention is unchanged). What `field_array_view.hpp` addresses is the
*array* case — a field that logically holds a list of points, AABBs, or
transforms (mesh vertex data, a batch of world AABBs, etc.) — where the
underlying `std::vector<float>` can be reinterpreted as `T*` with zero copy,
since every genie math type is a standard-layout, padding-free struct of
`float`s (the exact same layout the SIMD batch helpers above already
reinterpret-cast to/from).

- `field_array_view<T>` (`T` = `vec2`/`rect`/`transform2d`) binds to a
  `bison::field&`, coercing an unset field to an empty `std::vector<float>`,
  and exposes it as `size()`/`operator[]`/`resize()`/`push_back()`/iteration
  over a `std::span<T>`. Aliases: `vec2_array_view`, `rect_array_view`,
  `transform2d_array_view`.
- `as_array<T>(const bison::field&)` — read-only `std::span<const T>` for
  call sites that only need to read an already-populated field (e.g. through
  a `const bison::dynamic&`) without binding a mutable view.
- **Deliberately kept out of `genie_math` itself** — `genie_math` stays
  bison-free (this section's opening paragraph), so this header lives in its
  own `genie_math_dynamic` INTERFACE target (`src/CMakeLists.txt`, linked
  into `genie_server`) that depends on both `genie_math` and `bison`. Its
  tests live in `src/math/tests_dynamic/` (not `src/math/tests/`, which must
  stay bison-free too) and are wired in via `genie_add_test`, same as the
  asset/scene tests.

Future array-shaped `bison::dynamic` fields in the scene graph (§5) — e.g. a
`mesh_component`'s per-cell world AABBs, or precomputed mesh vertex data —
should use this wrapper rather than hand-rolling another `std::vector<float>`
reinterpret_cast at the call site.

Unit tests in `src/math/tests/` (`genie_math_tests` GoogleTest target):
transform composition of a parent+child chain matches hand-computed expected
points; rect intersection/containment edge cases; every batch function's
output matches its scalar-loop equivalent across a range of counts
(0, odd, even, in-place where applicable), and `transform_rect` is checked
against the brute-force corner-transform AABB. A second target,
`genie_math_tests_scalar_fallback`, builds the identical test sources with
`GENIE_MATH_FORCE_SCALAR` defined so the non-SIMD fallback path is verified
by the same CI run, without needing real ARM/wasm hardware.

---

## 4. Assets (`src/assets/`)

- `class asset : public bison::cloneable_dynamic<asset>` — base for loadable
  resources. Fields: `key_t name`, `bison::key_t state` (one of
  `unloaded`/`loading`/`loaded`/`failed`, stored as a field so remote callers
  can poll it). Registered as `"Asset"` in the `"genie"` namespace. Declares
  `virtual bool load_contents(const std::filesystem::path& resolved_path)`
  (default: returns `false`) — each concrete subclass implements its own
  decode/validation here; `asset_manager` calls it from a background worker
  but has no per-type loading knowledge itself. `resolved_path` is already
  sandbox-checked by the caller (`asset_manager::resolve_or_throw()`).
- `class texture_asset : public asset` — field `std::string path` (relative,
  sandboxed the same way `Image::src` is). The resolved `ImTextureID` is
  **not** a bison field — texture handles are per-session/per-renderer and
  meaningless to serialize — it is held as a plain C++ member set once the
  asset manager finishes loading (never touched by (de)serialization).
  `load_contents()` reads the whole file and decodes it via `stb_image`
  (mirroring [web_renderer.cpp](extern/wish/src/web/web_renderer.cpp)'s
  `get_or_load_texture()`), immediately freeing the decoded pixels — this is
  purely a validity check; GPU upload happens later, on the render thread,
  via that same `get_or_load_texture()`-style cache re-decoding from the same
  path.
- `class material_asset : public asset` — fields: `dynamic_ptr texture`
  (reference to a `texture_asset`), `float r, g, b, a` (tint), `bison::key_t
  shader` (placeholder for this iteration: there is no real shader system
  yet, every material renders as an alpha-blended textured quad; `shader` is
  reserved as the extension point for iteration 2).
- `class asset_manager : public bison::dynamic` — behavior-only singleton
  service (empty-fields prototype, like `file_service`/`style_service`),
  registered as `"__GenieAssetManager"` and special-cased in
  `on_create_object` (§2). RMI methods, mirroring `file_service`'s
  constructor-registered `addMethod` pattern:
  - `load(path, class) -> asset_ref` — resolves `path` through the same
    sandboxing `file_service::resolve_path()` uses, and **returns
    immediately** with a `state = loading` asset if this (`class`, resolved
    path) pair isn't already cached. Never blocks. `class` names the asset's
    registered class in the `"genie"` namespace (e.g. `"TextureAsset"_key`)
    and is instantiated via `dynamic::create_instance()`, so the returned
    object is the correct concrete C++ subtype -- and it's that object's own
    `load_contents()` that does the actual loading (see `asset` above);
    `asset_manager` itself has no per-type loading knowledge. The C++ API
    (not exposed over RMI) also accepts an optional `on_complete(asset,
    success)` callback, invoked exactly once **from the background worker**
    once `state` has settled -- callers touching shared state from it must
    synchronize themselves, the same way the worker itself only ever touches
    session state via `context_wlock`. Only fires for the `load()` call that
    actually started the work, never for a concurrent/later call that
    instead hit the cache.
  - `unload(name, class)`.
  - `find(name, class) -> asset_ref | null`.

  Every asset class (`texture_asset`, and eventually `sound_asset`/
  `shader_asset`/`mesh_asset`, ...) has its own independent cache, keyed by
  resolved path within that class — the same path requested under two
  different classes yields two unrelated entries, never a collision.

  The load path uses a `bison::synchronized<std::unordered_set<path>>`
  in-flight guard (keyed by `(class, path)`, split the same way the asset
  cache is) plus one `std::async(std::launch::async, ...)` task per load,
  which calls the new asset's own `load_contents()` and then atomically
  flips its `state` field under the session's `context_wlock` and marks
  `context::dirty` so the render loop wakes and picks up the texture next
  frame. GPU upload itself stays synchronous, on the render thread, via the
  same `get_or_load_texture()`-style cache the UI renderer already uses.

  **Lifetime hazard this design specifically avoids:** the in-flight guard
  and the decode counter are held via their own `shared_ptr`s (constructed
  once, independent of the `asset_manager` instance), and the async task
  captures those `shared_ptr`s directly instead of a `shared_ptr`/
  `weak_ptr::lock()` back to `asset_manager` itself. Reasoning: `load()`
  retains every dispatched task's `std::future<void>` in a member vector
  (`std::async`'s returned future blocks in its destructor until the task
  finishes if discarded, which would make `load()` synchronous again --
  so it must be kept alive somewhere instead). If the async task's own
  thread ever took the *last* strong reference to `asset_manager` (e.g. via
  `weak_from_this().lock()` to reach a member), dropping that reference at
  the end of the task would run `~asset_manager()` **on that same worker
  thread**, which destroys the future vector -- including the current
  task's own still-running future. A future's destructor blocking on its own
  task is a guaranteed self-join deadlock. This was hit and reproduced
  (intermittently, under `gdb`) during implementation before the fix.

---

## 5. Scene graph (`src/scene/`)

All classes below are `bison::cloneable_dynamic<T>` (required so `clone_ptr()`
preserves concrete type through the tree, exactly like `wish::ui_element`) and
register in the `"genie"` namespace.

- `class component : public bison::cloneable_dynamic<component>` — empty
  base, registered as `"Component"`.
  - `class pose_component : public component` — fields `float position_x`,
    `float position_y`, `float rotation` (radians), `float scale_x`,
    `float scale_y` (default `1`). (bison's `field` has no `vec2` variant, so
    position/scale are stored as separate `float` fields, consistently named
    `*_x`/`*_y` — do not mix in a packed-vec2 scheme for a *single* field
    elsewhere in the engine. For *array*-shaped fields — a list of points,
    AABBs, or transforms — use `field_array_view` / `as_array` instead
    (§3's "Bridging to `bison::dynamic` fields"), which map a
    `std::vector<float>` field to a zero-copy `vec2`/`rect`/`transform2d`
    array.)
    Exposes a non-field C++ helper `transform2d local_transform() const`.
  - `class mesh_component : public component` — fields `int32_t grid_cols`,
    `int32_t grid_rows` (both default `1`; a value `>1` produces a grid of
    quads rather than a single quad), `float width`, `float height`
    (world-space size of the full mesh).
  - `class material_component : public component` — field `std::string
    material_name` (the same lookup name passed as `path`/`name` to
    `asset_manager::load()`/`find()` for the `"MaterialAsset"_key` class) —
    **not** a `dynamic_ptr` to the `material_asset` itself. See "Referencing
    assets from the scene tree" below for why. Resolution is a non-field
    C++ member `material_asset_ptr resolved_material_`, lazily populated by
    `material_asset* resolved_material()` on first access via
    `asset_manager::find(material_name, "MaterialAsset"_key)` and cleared
    whenever `material_name` is changed through its setter, so steady-state
    per-frame access never calls `find()`.

**Referencing assets from the scene tree.** Any field anywhere in the scene
tree (`component`s, `object`, `layer`, `scene`) that refers to an asset
(`material_asset`, and later `texture_asset`/`sound_asset`/`mesh_asset`
references directly from a component, sprite components, etc.) must store
only the asset's lookup name/id as a serialized field (a `std::string` or
`bison::key_t`, matching whatever `asset_manager::load()`/`find()` takes),
never a `dynamic_ptr`/direct pointer to the asset. `asset_manager` caches
exactly one instance per (class, path) — that cache is the only reason two
components referencing "the same material" actually share state (e.g. a
tint change is visible everywhere it's used) instead of each getting an
independent copy. A `dynamic_ptr` field would break that: bison's
`dynamic_ptr` is owned by whatever `dynamic` holds it, so (de)serializing
or `clone_ptr()`-ing a component with a `dynamic_ptr` asset field produces
its own private copy of the asset instead of a shared reference, and two
objects using "the same" material would silently diverge. The resolved
pointer is still cached, but as a **non-serialized C++ member** set lazily
on first use (and invalidated when the id field changes) purely so hot
per-frame code doesn't call `asset_manager::find()` every frame — it is
never itself the source of truth and never serialized/cloned.
- `class object : public bison::cloneable_dynamic<object>` — the ECS entity.
  - `"components"` field: a `dynamic_ptr` map keyed by component class name
    (generic named collection, matching wish's `Element::"children"`
    pattern) — the resolved answer to "how do components attach to a game
    object."
  - `"children"` field: nested `object`s, same `dynamic_ptr`-map pattern. A
    child object's position is relative to its parent (`pose_component`
    transforms compose down the tree via `transform2d::compose`).
  - `"name"` field (`std::string`), for lookup/debugging.
  - Non-field C++ helper: `transform2d world_transform() const`, walking up
    the parent chain composing each level's `pose_component::local_transform()`.
    This requires a parent back-reference. Per bison's `dynamic_ptr`
    tree-only (not graph) serialization, that back-reference **must not** be
    a serialized field — it is a `userdata`-held raw pointer, set during a
    post-load tree walk when the scene is constructed/deserialized.
- `class layer : public bison::cloneable_dynamic<layer>`:
  - `"objects"` field: nested `object` children, same pattern as above.
    Objects within one layer render in no particular guaranteed order —
    only layers themselves are depth-sorted.
  - `"order"` field (`int32_t`) — depth-sort key read by the owning
    `scene`; layers render back-to-front by ascending `order` (see
    `scene` below for the ordering implementation).
  - `"visible"` field (`bool`) — toggles rendering of the whole layer.
  - A `userdata`-held quad-tree spatial index (never serialized — it is a
    derived/cached acceleration structure). See §7 for its build/rebuild
    contract.
- `class scene : public bison::cloneable_dynamic<scene>`:
  - `"layers"` field: nested `layer` children, same pattern.
  - `"name"` field.
  - `scene::refresh_layers_order()` / `for_each_layer_ordered()` — depth-sort
    `"layers"` by each layer's `"order"` field, caching the sorted key
    sequence in a `"__layers_order__"` field. This is a **from-scratch copy**
    of `wish::ui_element::refresh_children_order()` /
    `for_each_child_ordered()`'s exact algorithm (stable sort by an `order`
    field, cache the sorted key sequence, iterate through the cache falling
    back to hash order) applied to `scene::"layers"`/`layer::"order"`
    instead of `ui_element::"children"`/`"order"` — not a direct call into
    wish's implementation, which is hardcoded to
    `dynamic_cast<ui_element*>` and isn't reusable by a non-`ui_element`
    type. `layer`/`object` have no equivalent ordering of their own
    (`object::"children"` and `layer::"objects"` are unordered collections);
    only `scene::"layers"` needs it.
  - `scene::save(const std::string& path, const std::filesystem::path&
    resource_dir) const` / `static scene_ptr scene::load(const std::string&
    path, const std::filesystem::path& resource_dir)` — thin wrappers around
    `bison::stream_serializer` / `stream_deserializer` plus the fixed
    `dynamic::deserialize_instance()` (§9), opening a binary
    `std::ofstream`/`std::ifstream`. `resource_dir` is the caller's session
    sandbox (`wish::context::resource_dir`) — `scene` itself holds no session
    reference, unlike `asset_manager`, so both calls take it explicitly
    rather than storing it. Paths are resolved via
    `wish::file_service::resolve_path()`, same as `asset_manager::resolve_or_throw()`.
    `load()` opens the `ifstream` with exceptions enabled on
    `failbit`/`badbit` (`stream_deserializer`'s reads don't throw on a short
    read by themselves) so a truncated/corrupted file surfaces as a thrown
    `std::runtime_error` instead of a partially-built tree, then calls
    `link_parents()` (§5) on every layer's root objects before returning, so
    `object::world_transform()` works immediately on the result.

**Named-collection mutation pitfall.** Every collection-field mutator
(`object::add_child()`, `object::set_component()`, `layer::add_object()`,
`scene::add_layer()`) goes through a shared `set_collection_entry()` helper
(`object.hpp`/`object.cpp`) that always assigns a **wholly new**
`dynamic_ptr` to the field rather than fetching-and-mutating whatever it
currently holds. A freshly-instantiated `object`/`layer`/`scene` that has
never had its collection field explicitly assigned is holding the *class
prototype's own default* `dynamic_ptr` value: bison's lazy per-instance
field cache copies the *field*, and since `dynamic_ptr` is a `shared_ptr`,
that copy aliases the exact same pointee as the prototype's default (and
every other not-yet-written sibling instance). Fetching that default and
inserting into it in place silently corrupts every other instance's default
collection too — concretely, this can make one freshly-built `object`
appear as its own descendant, infinite-looping `link_parents()`. Always
replace the field wholesale (matching `wish::ui_importer`'s/
`file_dialog.cpp`'s convention for the same `"children"`-style fields)
rather than mutating a fetched `dynamic_ptr` collection in place.

`register_engine_classes()` registers these in dependency order: `component`
→ `pose_component` / `mesh_component` / `material_component`, then `object`,
`layer`, `scene`, `asset` → `texture_asset` / `material_asset`, then
`asset_manager` — each via `addClass("genie"_key, proto, parent_key,
dynamic::make_factory<T>("genie"_key, klass))`, following the
[image.cpp](extern/wish/src/ui/ui_elements/image.cpp) template.

---

## 6. Viewport UI element (`src/ui/viewport.hpp/.cpp`)

### Namespace (resolved)

bison's class registry is strictly single-namespace: `addClass`'s cycle
detection and `findMethod`/`findClass`'s prototype-chain walk only ever
search within the same namespace's collection (`col = (*lp)[ns]`, see
[bison_object.hpp:1319](../bison/src/bison/bison_object.hpp), and the lookup
loops at [1421-1450, 1463-1469](../bison/src/bison/bison_object.hpp)). A class
registered with a parent from a *different* namespace does not error — it
silently fails to inherit that parent's fields/methods.

Therefore **`Viewport` must be registered in the `"wish"` namespace with
parent `"Element"_key`**, exactly like every built-in wish widget — it cannot
live in `"genie"` and still inherit `children`/`order` from `Element`. Every
other genie class in §5 stays in `"genie"` since none of them need to inherit
from a `"wish"`-namespace class.

### Fields

- `"scene"` (`std::string`) — name of the scene to render, looked up via
  `genie::context::scene_manager`.
- `"camera_x"`, `"camera_y"` (`float`) — world-space camera center.
- `"camera_zoom"` (`float`, default `1.0`).
- `"width"`, `"height"` (`int32_t`) — viewport size in pixels, same
  convention as `Image`.
- `"gamma"` (`float`, default `1.0`) — the one concrete post-process knob
  from the notes, included to prove the offscreen-target → post-process →
  composite pipeline end-to-end without building a general effects graph.

### Render dispatch (resolved, requires a small wish-level change)

`imgui_renderer::render_node`'s class → function lookup is currently a
**closed** `static const std::unordered_map<bison::hash_t, render_fn>`
literal built inline in `render_dispatch()`
([imgui_renderer.cpp:33-100](extern/wish/src/imgui/imgui_renderer.cpp)) — not
extensible, and only wish itself can add entries to it.

Rather than adding a single genie-specific `Viewport` entry to that literal,
wish makes the class → `render_*` mapping a **construction-time parameter**
of `imgui_renderer`, so any project embedding wish — genie included — can
supply `render_*` functions for its own `ui_element` subclasses when it
builds its renderer, without forking or patching `imgui_renderer.cpp`, and
without a mutable global registry that could race with rendering. This
requires a small, separately-reviewed change to wish itself (`c:\github\wish`,
the canonical checkout, per the same propose-then-approve convention as the
bison change in §9):

1. `imgui_ui_renderer.hpp` gains a `render_fn_map` alias
   (`std::unordered_map<bison::hash_t, render_fn>`) and `imgui_renderer`'s
   constructor (and every concrete backend's, e.g. `sdl3_renderer`,
   `web_renderer`) takes `const render_fn_map& extra_render_fns = {}`.
2. The base class merges `extra_render_fns` over its own seeded built-in
   entries into a `render_fns_` **instance member** at construction time —
   an override on `class_id` collision wins, so a project could in principle
   replace a built-in `render_*`, not just add new ones. `render_node` reads
   from this per-instance member instead of a shared static table. Built-in
   dispatch behavior is unchanged when constructed with the default empty
   map.

genie's server setup (§8, Step 8) constructs its concrete renderer with
`{{"Viewport"_key.id, render_viewport}}` as `extra_render_fns`, then passes
that renderer instance into `wish::server`'s construction — no registration
call exists anywhere, and the mapping is fixed for the renderer's lifetime.
The `render_viewport` function body itself still lives in genie's own
`src/imgui/genie_ui_renderer.cpp`, linked into `genie_server` — wish only
provides the construction-time mechanism, never a `Viewport`-specific hook.

---

## 7. Rendering pipeline

Per the chosen scope ("build culling + offscreen render target now"):

### 7.1 Offscreen render target

Add to `imgui_renderer`: `virtual ImTextureID begin_scene_target(int w, int
h)` / `virtual void end_scene_target()`. Base implementation returns null
(headless-safe, "not supported"). Overridden per backend:

- **`sdl3_renderer`**: `SDL_CreateTexture(..., SDL_TEXTUREACCESS_TARGET, w,
  h)` + `SDL_SetRenderTarget()`, restoring the previous target in
  `end_scene_target()`. The texture handle is reused as `ImTextureID` exactly
  like `get_or_load_texture()` already does
  (`reinterpret_cast<ImTextureID>(SDL_Texture*)`).
- **`web_renderer`**: render the scene's quads into a CPU-side RGBA8 buffer
  via a software rasterizer (in scope for this iteration for the
  alpha-blended textured-quad case — simpler than plumbing a second WebGL
  render pass through the existing wire protocol), then wrap it as an
  `ImTextureData` via `ImGui::RegisterUserTexture()` — the same mechanism
  `get_or_load_texture()` uses for a decoded image file, reused here for a
  render target instead.

  **Open question flagged for review** (see §8, item 2): this makes genie's
  software rasterizer the source of truth for "correct" quad rendering on
  the web backend, while SDL3 does real GPU compositing. That asymmetry
  needs sign-off, or web should be deprioritized/stubbed for this iteration.

### 7.2 Quad-tree culling

Each `layer`'s `userdata`-held quad tree (§5) indexes one entry per **mesh
cell** — i.e. for an object with a `mesh_component` grid larger than 1x1,
one AABB per grid cell, not one AABB per object — keyed by its world-space
AABB (`object::world_transform()` applied to the cell's local rect).

Rebuild is lazy, driven by a per-layer dirty flag set whenever any
descendant's `pose_component` changes.

**Open question flagged for review** (see §8, item 1): marking that dirty
flag needs a write hook on `pose_component`'s position/rotation/scale
fields. If `bison::dynamic` has no generic field-change callback, the
options are (a) a plain settable field plus best-effort dirty marking
wherever code happens to write it, or (b) a dedicated `pose_component::
set_position(x, y)`-style RMI method that both writes the field and marks
the owning layer dirty — turning "must be a `bison::field` for persistence"
into "field for persistence + dedicated setter for the dirty-tracking side
effect." This is a deviation from the simplest field-only design and needs
confirmation before implementation.

### 7.3 Query + draw

`render_viewport`:
1. Computes the camera's world-space visible rect from `camera_x/y/zoom` and
   the viewport's `width`/`height`.
2. Queries each visible layer's quad-tree for overlapping cells.
3. For each hit, calls `ImDrawList::AddImageQuad(tex, p1..p4, uv1..uv4,
   tint)` — the four world-space corners come from
   `object::world_transform()`, converted to screen space by the camera
   transform, and only converted to `ImVec2` at this final call site.
4. Draws happen into the *offscreen target's* draw list, i.e. between
   `begin_scene_target()`/`end_scene_target()`, wrapped in
   `PushClipRect`/`PopClipRect` to the viewport rect (existing clipping
   precedent in `imgui.h`).
5. Layers are drawn back-to-front by `"order"`, reusing
   `refresh_children_order()`'s exact caching pattern from `Element`.

### 7.4 Post-process + composite

Apply `gamma` to the resolved scene texture, then `ImGui::Image(resolved_tex,
...)` composites the final texture into the `Viewport`'s position in the UI,
same as `render_image()`.

**Open question flagged for review** (see §8, item 3): SDL3's 2D renderer
API has no custom-shader hook — only `SDL_SetTextureColorMod`/blend modes —
so true per-pixel gamma correction is not directly available on that
backend. Recommendation: accept an `SDL_SetTextureColorMod`-level
approximation for this iteration, and document SDL3's GPU API (a bigger
scope increase) as future work, pending confirmation.

---

## 8. Open items (flagged for explicit review before/while implementing)

1. **Quad-tree dirty-tracking mechanism** — plain settable field on
   `pose_component` vs. a dedicated RMI setter method that also marks the
   owning layer's quad tree dirty (§7.2).
2. **Web backend's offscreen scene rendering** — CPU software rasterizer vs.
   deprioritizing/stubbing the web renderer for this iteration (§7.1).
3. **SDL backend's gamma post-process** — `SDL_SetTextureColorMod`-level
   approximation vs. a scope increase to SDL3's GPU API for true per-pixel
   gamma (§7.4).

(The namespace/inheritance question and the render-dispatch-table extension
point that were open during design are resolved in §6, not left open here.)

---

## 9. Prerequisite: bison `deserialize_instance()` fix

**Rationale**: `dynamic::deserialize()` (stream variant at
[bison_object.hpp:1699](../bison/src/bison/bison_object.hpp), buffer variant
at 1835, and the `dynamic_ptr` case inside `field::deserialize` at ~1650/1766)
always constructs a plain `bison::dynamic`, ignoring the factory registered
for the class named by the deserialized `CLASS`/`NAMESPACE` fields. Without a
fix, loading any genie scene file would silently lose every concrete C++ type
(`object`, `pose_component`, ...), producing a tree of base `dynamic`s and
breaking `dynamic_cast` immediately after load. This is a general bison
correctness gap — `create_instance()` already does the factory lookup
correctly, `deserialize()` just never calls it — not a genie-specific patch.

**Change**, in `c:\github\bison\src\bison\bison_object.hpp`:
1. Add `static dynamic_ptr dynamic::deserialize_instance(stream_deserializer&)`
   and a `buffer_deserializer` overload: read fields into a temporary
   `dynamic` as today, read its `CLASS`/`NAMESPACE`, call `create_instance(ns,
   klass)` (factory lookup, already falls back to plain `dynamic` if
   unregistered), overwrite the factory-produced instance's fields with the
   deserialized values, and return it.
2. Change `field::deserialize`'s `tag_of<dynamic_ptr>()` case (both stream
   and buffer variants) to call `deserialize_instance()` instead of wrapping
   plain `dynamic::deserialize()` — this is what makes nested scene-tree
   children reconstruct with correct concrete types too.
3. Keep `dynamic::deserialize()`'s existing signature/behavior unchanged for
   back-compat; `deserialize_instance()` is additive.
4. Add a bison unit test round-tripping a `cloneable_dynamic` subclass (with
   a factory and one level of nested `dynamic_ptr` child) through
   `serialize()`/`deserialize_instance()`, asserting `dynamic_cast` to the
   concrete subclass succeeds after load.

**Process** (per [extern/wish/CLAUDE.md](extern/wish/CLAUDE.md)'s "The bison
library" section):
1. Implement + test on `c:\github\bison`'s `main`.
2. `git push origin main` from `c:\github\bison`.
3. In `c:\github\genie\extern\wish\extern\bison`: `git fetch origin && git
   checkout <new-sha>`.
4. `git -C c:\github\genie\extern\wish add extern/bison && git -C
   c:\github\genie\extern\wish commit`.
5. `git -C c:\github\genie\extern\wish push` (only with explicit go-ahead).
6. `git -C c:\github\genie add extern/wish && git -C c:\github\genie commit`
   to bump genie's own submodule pointer.

This is a real code change with a real push chain across three repos — treat
it as a distinct, reviewable step, separate from the rest of this iteration's
implementation work.

---

## 10. Directory / build layout

New CMake targets in `src/CMakeLists.txt`:
- `genie_math` — header-only interface library, no dependencies, linked into
  `genie_server`.
- `genie_math_dynamic` — header-only interface library for
  `field_array_view.hpp` (§3), depending on `genie_math` + `bison`, linked
  into `genie_server`. Kept separate from `genie_math` so the latter stays
  dependency-free.
- New sources folded into the existing `genie_server` target (it, not
  `genie_client`, compiles bison classes — mirrors how wish's own
  `ui_elements` live in `wish_server`, not `wish_client`):
  `src/assets/*`, `src/scene/*`, `src/ui/viewport.*`,
  `src/imgui/genie_ui_renderer.*`, `src/server/genie_context.*`,
  `src/server/genie_registry.*`.
- `genie_math_tests` (GoogleTest) — transform composition, rect
  intersection.
- `genie_scene_tests` (GoogleTest) — class registration doesn't throw;
  `scene::save`/`load` round-trip (including verifying concrete
  `pose_component` type survives via the §9 fix); transform composition
  across parent/child objects; quad-tree query returns expected cells for a
  small synthetic scene.
