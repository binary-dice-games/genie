# genie — Implementation Plan (Iteration 1: Rendering)

See [DESIGN.md](DESIGN.md) for the full architecture and rationale. Each step
below produces a self-contained, testable deliverable, small enough to review
on its own, and is tagged with its current status:

`[PLANNED]` not started · `[WORKING]` in progress · `[DONE]` complete and
tested · `[BLOCKED]` waiting on an external decision or dependency.

Steps are ordered so every dependency is in place before it's needed. Do not
skip or reorder steps without updating this file first.

---

## Step 1 — Bison fix: `deserialize_instance()` `[DONE]`

**Repo:** `c:\github\bison` (separate checkout — **requires explicit
human approval before pushing**, per [DESIGN.md §9](DESIGN.md#9-prerequisite-bison-deserialize_instance-fix)).

**Goal:** Deserializing a `dynamic_ptr` field (or a top-level `dynamic`)
reconstructs the concrete registered C++ type via its factory, instead of
always producing a plain `bison::dynamic`.

**Deliverables:**
- `src/bison/bison_object.hpp`: add `static dynamic_ptr
  dynamic::deserialize_instance(stream_deserializer&)` and a
  `buffer_deserializer` overload, per DESIGN.md §9's algorithm (deserialize
  into a temporary `dynamic`, read `CLASS`/`NAMESPACE`, call
  `create_instance(ns, klass)`, overwrite its fields, return it).
- Change `field::deserialize`'s `tag_of<dynamic_ptr>()` case (stream and
  buffer variants) to call `deserialize_instance()`.
- Keep `dynamic::deserialize()`'s existing signature/behavior unchanged.
- New test file (or addition to an existing serialization test file) in
  `src/bison/` (or `tests/`, matching whatever convention the existing
  serialization tests use).

**Tests:**
- Round-tripping a plain (unregistered-subclass) `dynamic` through
  `serialize()`/`deserialize_instance()` still works (back-compat).
- Registering a `cloneable_dynamic` subclass with a factory, serializing an
  instance, then `deserialize_instance()`-ing it back: `dynamic_cast` to the
  concrete subclass succeeds.
- Same test with one level of nested `dynamic_ptr` child of a *different*
  registered subclass: the child's concrete type also survives.
- Existing bison test suite still passes (`ctest` in the bison build).

**Process on completion:** push `c:\github\bison` `main`, then fetch +
checkout the new SHA in `extern/wish/extern/bison`, commit the submodule
bump in wish (do **not** push wish without separate approval), then bump
genie's own `extern/wish` pointer and commit. See DESIGN.md §9 for the exact
command sequence.

---

## Step 2 — wish render dispatch as an `imgui_renderer` construction parameter `[DONE]`

**Repo:** `c:\github\wish` (separate checkout — **requires explicit human
approval before pushing**).

**Goal:** `imgui_renderer`'s class → render-function dispatch stops being a
**closed** table that only wish itself can extend, and becomes **per-instance
configuration supplied at construction time**, so any project embedding
wish — genie included — can add `render_*` functions for its own
`ui_element` subclasses without forking or patching `imgui_renderer.cpp`, and
without any registration call that could race with rendering. genie
constructs its renderer (e.g. `sdl3_renderer`) with `Viewport`/`render_viewport`
included in that construction-time map, then hands that renderer instance to
`wish::server`; wish itself gains no genie-specific knowledge.

**Deliverables:**
- `src/imgui/imgui_ui_renderer.hpp`: add a
  `using render_fn_map = std::unordered_map<bison::hash_t, render_fn>;` (or
  equivalent, matching the existing `render_fn` typedef) and extend
  `imgui_renderer`'s constructor to accept `const render_fn_map& extra_render_fns
  = {}`. The base class merges `extra_render_fns` over its own built-in
  entries into an **instance member** (e.g. `render_fn_map render_fns_;`) —
  entries in `extra_render_fns` take precedence on `class_id` collision,
  so a project can override a built-in `render_*` if it ever needed to, not
  just add new ones.
- `src/imgui/imgui_renderer.cpp`: change `render_dispatch()` from a function-
  local `static const` literal shared by all instances into the seed data
  used to initialize each instance's `render_fns_` member in the
  constructor; `render_node` looks up `render_fns_` (instance state) instead
  of calling a static function. No global mutable state remains.
- `sdl3_renderer` / `web_renderer` (and any other concrete `imgui_renderer`
  subclass) constructors: add the same `const render_fn_map& extra_render_fns
  = {}` parameter and forward it to the `imgui_renderer` base constructor.
- No behavior change for any existing built-in class when constructed with
  no extra map (default `{}` reproduces today's dispatch table exactly).
- genie side (this step's second half, in genie's own repo, not wish): genie
  constructs its concrete renderer (Step 8, server setup) with
  `{{"Viewport"_key.id, render_viewport}}` passed as `extra_render_fns`, and
  passes that renderer instance into `wish::server`'s construction. No
  registration call exists anywhere — the mapping is fixed for the lifetime
  of the renderer instance. `render_viewport` itself is still implemented in
  genie's `src/imgui/genie_ui_renderer.cpp` (Step 12) — this step only wires
  up the *mechanism*; `Viewport` isn't constructed with a real
  `render_viewport` until Step 8/12 land.

**Tests:**
- Existing wish test suite still passes unchanged (built-in `render_*`
  dispatch behavior is unaffected when constructed with the default empty
  `extra_render_fns`).
- A new test constructs an `imgui_renderer` (or minimal test subclass) with
  a dummy class + no-op `render_fn` in `extra_render_fns` and confirms
  `render_node` dispatches to it instead of falling through to the "unknown
  class" path.
- A test confirms built-in classes (e.g. `Window`) still dispatch correctly
  on an instance constructed with an unrelated `extra_render_fns` entry (the
  seeded built-ins aren't clobbered by unrelated additions).
- A test confirms an `extra_render_fns` entry whose `class_id` collides with
  a built-in overrides it on that instance (documents the override-wins
  semantics above), while a separately-constructed instance with no override
  still uses the built-in — proving the mapping is per-instance, not global.

**Process on completion:** commit to `c:\github\wish` `main`; push only with
explicit go-ahead; then bump genie's `extern/wish` submodule pointer and
commit in genie (this bump can happen even before wish is pushed, since
genie's own build only needs the local submodule checkout — but do not push
genie's bumped pointer until wish itself is pushed and the SHA is resolvable
by others).

---

## Step 3 — `genie_math` library `[DONE]`

**Goal:** `vec2`, `transform2d`, `rect` exist, are unit-tested, and have zero
dependency on bison or wish (per [DESIGN.md §3](DESIGN.md#3-math-library-srcmath)).

**Deliverables:**
- `src/math/simd_config.hpp` — shared SIMD-availability detection
  (`GENIE_MATH_SSE2`, compile-time only, no runtime CPU dispatch — see
  [DESIGN.md §3](DESIGN.md#3-math-library-srcmath)) used by all three
  headers below.
- `src/math/vec2.hpp` — `struct vec2 { float x, y; };` with `+ - * /`
  (scalar and component-wise), `dot`, `length`, `normalized`, plus batch
  free functions `add_batch`/`sub_batch`/`scale_batch`/`dot_batch`/
  `length_batch`/`normalize_batch` (SSE2 pairs two `vec2` per register,
  scalar loop fallback elsewhere).
- `src/math/transform2d.hpp` — `struct transform2d` (3x2 affine matrix) with
  `compose(parent, local)`, `apply(vec2)`, `apply_vector(vec2)`, `inverse()`,
  `apply_batch`/`apply_vector_batch` (mesh-vertex transform), and
  `transform_rect`/`transform_rect_batch` (rotation-aware world AABB of a
  rect via the Arvo center+half-extent trick, for `layer::rebuild_quad_tree()`
  in Step 11).
- `src/math/rect.hpp` — `struct rect { vec2 min, max; };` with
  `intersects(const rect&) const`, `contains(vec2) const`, and
  `intersect_ray(vec2 origin, vec2 dir) -> ray_hit` (slab-method
  segment/rect intersection for line-of-sight checks), plus batch free
  functions `intersects_batch(query, rects[], out[], count)`,
  `contains_batch(rect, points[], out[], count)`,
  `contains_batch(rects[], point, out[], count)` (hit-testing — which
  rect is under a click point; reuses `intersects_batch` via the
  zero-size-rect identity rather than a new kernel), and
  `intersect_ray_batch(origin, dir, rects[], ray_hit_out[], count)` (one
  line-of-sight segment against every obstacle in a layer) — each testing
  one fixed value against a list, matching the actual quad-tree-query/
  hit-test/line-of-sight shape.
- `src/CMakeLists.txt`: new `genie_math` INTERFACE library target
  (header-only, no deps), linked into `genie_server`.
- `src/math/tests/CMakeLists.txt` + test sources, new `genie_math_tests`
  GoogleTest target wired into the top-level test run, plus
  `genie_math_tests_scalar_fallback` (same sources, `GENIE_MATH_FORCE_SCALAR`
  defined) to cover the non-SIMD path in CI.

**Addendum (added after this step was marked `[DONE]`):**
`src/math/field_array_view.hpp` bridges `genie_math` types to
`bison::dynamic` array fields (`field_array_view<T>`/`as_array<T>` mapping a
`std::vector<float>` field to a zero-copy `vec2`/`rect`/`transform2d` span —
see [DESIGN.md §3](DESIGN.md#3-math-library-srcmath)). It is **not** part of
the `genie_math` target (which stays bison-free per this step's goal);
instead it has its own `genie_math_dynamic` INTERFACE target
(`src/CMakeLists.txt`, deps: `genie_math` + `bison`, linked into
`genie_server`), tested by `genie_math_dynamic_tests` in
`src/math/tests_dynamic/` (wired via `genie_add_test`, unlike
`genie_math_tests` above). Steps 6/11 (scene graph, quad-tree) should use
this wrapper for any array-shaped field (mesh vertex data, per-cell world
AABBs) rather than a fresh reinterpret_cast at the call site.

**Tests** (`src/math/tests/test_vec2.cpp`, `test_transform2d.cpp`, `test_rect.cpp`):
- `vec2` arithmetic operators produce expected component values.
- `dot`/`length`/`normalized` match hand-computed values for at least one
  non-trivial vector.
- `transform2d::compose` of a parent (translate + rotate 90°) and a child
  (translate only) maps a known local point to the hand-computed world
  point.
- `transform2d::apply_vector` ignores translation (a pure-translation
  transform leaves a direction unchanged).
- `transform2d::inverse()` composed with the original transform maps a point
  back to itself (within float tolerance).
- `rect::intersects` true/false cases (overlapping, touching-edge, disjoint).
- `rect::contains` true/false cases including boundary points.
- `transform2d::apply_batch`/`apply_vector_batch` match the scalar
  `apply`/`apply_vector` loop across point counts 0/1/2/3/4/5/7/16 (even,
  odd, and empty), and support in-place use (`in == out`).
- `transform2d::transform_rect` matches the brute-force AABB of the four
  transformed corners under a transform with rotation; `transform_rect_batch`
  matches the scalar `transform_rect` loop across a range of rect counts.
- `vec2`'s `add_batch`/`sub_batch`/`scale_batch`/`dot_batch`/`length_batch`/
  `normalize_batch` and `rect`'s `intersects_batch`/both `contains_batch`
  overloads each match their scalar-loop equivalent across a range of
  counts.
- `rect::intersect_ray` cases: a segment passing straight through, a
  segment that misses entirely, a segment starting inside the rect (entry
  clamps to the segment's own start), a segment too short to reach the
  rect, and an axis-aligned segment (`dir.x == 0`). `intersect_ray_batch`
  matches the scalar `intersect_ray` loop (hit flag and both points) across
  a range of rect counts.
- All batch-function assertions above re-run under
  `genie_math_tests_scalar_fallback` to validate the non-SIMD fallback path
  gives identical results to the SSE2 path.
- `cmake --build build --target genie_math_tests genie_math_tests_scalar_fallback
  && ctest -R "genie_math|Vec2Test|Transform2DTest|RectTest|VariousCounts"`
  passes.

---

## Step 4 — Asset classes (no async loading yet) `[DONE]`

**Goal:** `asset`, `texture_asset`, `material_asset` exist as registered
bison classes with the fields from [DESIGN.md §4](DESIGN.md#4-assets-srcassets),
instantiable and (de)serializable, but without the asset manager's
background-thread loading yet (that's Step 5).

**Deliverables:**
- `src/assets/asset.hpp/.cpp` — `class asset : public
  bison::cloneable_dynamic<asset>`, fields `name` (key_t), `state` (key_t:
  `unloaded`/`loading`/`loaded`/`failed`, stored as one of those literal key
  values). Registers as `"Asset"` in `"genie"_key`.
- `src/assets/texture_asset.hpp/.cpp` — `class texture_asset : public asset`,
  field `path` (string). Non-serialized C++ member for the resolved
  `ImTextureID` (default/empty until Step 4's loader or Step 5 sets it —
  leave a setter for now, no loading logic yet).
- `src/assets/material_asset.hpp/.cpp` — `class material_asset : public
  asset`, fields `texture` (dynamic_ptr), `r`/`g`/`b`/`a` (float, default
  `1.0` each), `shader` (key_t, placeholder default value — document in a
  comment that it is unused this iteration).
- Add all three to `register_engine_classes()` (new file, see Step 7 — if
  Step 7 hasn't landed yet, add a minimal local `register_engine_classes()`
  stub here that Step 7 extends).

**Tests** (`src/assets/tests/test_asset_classes.cpp`):
- Registration does not throw; calling it twice is idempotent.
- `instantiate("genie"_key, "Asset"_key)` produces a valid object with
  `state` defaulting to `unloaded`.
- `texture_asset` instance has a `path` field of string type.
- `material_asset` instance has `r/g/b/a` fields defaulting to `1.0` and a
  `texture` field that accepts a `texture_asset` `dynamic_ptr`.
- `clone_ptr()` on a `texture_asset` instance returns something
  `dynamic_cast`-able back to `texture_asset*` (validates the
  `cloneable_dynamic` mixin is used correctly).

---

## Step 5 — `asset_manager`: async load `[DONE]`

**Goal:** `asset_manager::load(path)` returns immediately with a `loading`
asset and never blocks the calling thread; the asset transitions to
`loaded`/`failed` once a background decode completes, per
[DESIGN.md §4](DESIGN.md#4-assets-srcassets).

**Deliverables:**
- `src/assets/asset_manager.hpp/.cpp` — `class asset_manager : public
  bison::dynamic`, registered as `"__GenieAssetManager"`. RMI methods
  `load(path) -> asset_ref`, `unload(name)`, `find(name) -> asset_ref | null`.
- In-flight guard: `bison::synchronized<std::unordered_set<std::string>>`
  keyed by resolved path.
- One detached `std::thread` per load: decodes via `stb_image`, then under
  the session's `context_wlock`, sets the asset's `state` field and marks
  `context::dirty`.
- Path resolution reuses `file_service::resolve_path()`-equivalent
  sandboxing (call the real one via the session's `file_service` member if
  accessible from `asset_manager`, or a small helper wrapping the same
  logic — do not reimplement sandboxing rules independently).

**Tests** (`src/assets/tests/test_asset_manager.cpp`) — use an in-memory or
temp-dir session context, no real GPU/renderer involved:
- `load()` returns synchronously (no blocking) even for a large test image.
- Immediately after `load()`, the returned asset's `state` is `loading`.
- Polling `find(name)` after the background thread completes eventually
  observes `state == loaded` for a valid image path.
- `load()` with a path outside the sandbox throws/returns an error, matching
  `file_service`'s existing sandbox-violation behavior.
- `load()` called twice concurrently with the same path only starts one
  decode thread (verify via a counting hook or by checking the in-flight set
  behavior directly).
- `unload()` removes the asset from subsequent `find()` results.

---

## Step 6 — Scene graph classes `[DONE]`

**Goal:** `component`, `pose_component`, `mesh_component`,
`material_component`, `object`, `layer`, `scene` exist as registered bison
classes with the fields and helpers from
[DESIGN.md §5](DESIGN.md#5-scene-graph-srcscene), instantiable and buildable
into a tree in-memory (no save/load yet — that's Step 7, which depends on
Step 1's bison fix).

**Deliverables:**
- `src/scene/component.hpp/.cpp` — empty base, registered `"Component"`.
- `src/scene/pose_component.hpp/.cpp` — fields `position_x`, `position_y`,
  `rotation`, `scale_x` (default 1), `scale_y` (default 1); C++ helper
  `transform2d local_transform() const`.
- `src/scene/mesh_component.hpp/.cpp` — fields `grid_cols`, `grid_rows`
  (default 1 each), `width`, `height`.
- `src/scene/material_component.hpp/.cpp` — serialized field
  `material_name` (`std::string`, the id `asset_manager::load()`/`find()`
  takes for `"MaterialAsset"_key` — **not** a `dynamic_ptr` to the asset
  itself, see [DESIGN.md §5, "Referencing assets from the scene
  tree"](DESIGN.md#5-scene-graph-srcscene)). Plus a non-serialized C++
  member caching the resolved `material_asset_ptr`, lazily populated via
  `asset_manager::find()` on first access through a `resolved_material()`
  accessor and invalidated by the `material_name` setter, so per-frame
  render code never re-resolves it.
- `src/scene/object.hpp/.cpp` — fields `components` (dynamic_ptr map keyed by
  component class name), `children` (dynamic_ptr map of nested `object`s),
  `name` (string). C++ helper `transform2d world_transform() const` using a
  `userdata`-held non-serialized parent back-pointer (set by a tree-walk
  helper, see below — **not** a serialized field, per DESIGN.md §5).
- `src/scene/layer.hpp/.cpp` — fields `objects`, `order` (int32), `visible`
  (bool, default true). For this step, no quad-tree member yet (built in
  Step 11, which ended up storing it as a plain C++ member rather than the
  `userdata`-held placeholder originally sketched here — see DESIGN.md
  §7.3/§8 item 4 for why).
- `src/scene/scene.hpp/.cpp` — fields `layers`, `name`. No `save`/`load` yet
  (Step 7).
- A tree-walk helper (e.g. `void link_parents(object& root)`, called after
  building/loading a scene) that sets each child's `userdata` parent pointer
  — used by both manual tree construction (this step's tests) and scene load
  (Step 7).
- `register_engine_classes()` (extends/finalizes the stub from Step 4):
  registers `component` → its three subclasses, then `object`, `layer`,
  `scene`, in dependency order.

**Tests** (`src/scene/tests/test_scene_classes.cpp`):
- Registration does not throw; idempotent on double-call.
- Building a 3-level object tree (`scene` → `layer` → `object` (parent) →
  `object` (child)) by hand, calling `link_parents`, then calling
  `child.world_transform()` matches the hand-computed composition of
  parent's and child's `pose_component`s (cross-check against
  `transform2d::compose` unit-tested in Step 3).
- A `layer`'s `objects` field, populated with objects at different `order`-
  irrelevant positions (order applies to layers, not objects within one —
  confirm this in DESIGN.md is accurate; objects within a layer don't have
  their own explicit render-order field per current design — if the test
  reveals this is actually needed, flag it rather than silently adding a
  field).
- `layer`s within a `scene` sorted by `"order"` field reproduce the same
  `refresh_children_order()`/`for_each_child_ordered()` semantics
  `ui_element` has — confirmed a *copy* is required, not a direct call:
  `ui_element::for_each_child_ordered()` is hardcoded to
  `dynamic_cast<ui_element*>` and isn't templated, so it cannot run against
  `layer`/`object`. `scene::refresh_layers_order()`/
  `for_each_layer_ordered()` reimplement the identical algorithm (same
  stable-sort-by-`"order"`, same `__<field>_order__`-style cache field) over
  `scene::"layers"`/`layer::"order"` instead.
- `clone_ptr()` on a populated `scene` returns a tree that's fully
  `dynamic_cast`-able back to concrete types at every level.

**Implementation note:** every named-collection mutator (`object::add_child()`,
`object::set_component()`, `layer::add_object()`, `scene::add_layer()`) goes
through a shared `set_collection_entry()` helper that always assigns a
**wholly new** `dynamic_ptr` to the field rather than mutating whatever it
currently holds in place. A freshly-instantiated `object`/`layer`/`scene`
that has never had its collection field explicitly assigned holds the
*class prototype's own default* `dynamic_ptr` (bison's lazy-field-copy
aliases the shared_ptr, not a deep copy) — mutating it in place corrupts
every sibling instance's (and the prototype's) default collection. This was
hit directly: two `object`s' aliased default `"children"` map made one
appear as its own descendant, infinite-looping `link_parents()`. See
`set_collection_entry()`'s doc comment in `object.hpp`.

---

## Step 7 — `scene::save`/`load` (depends on Step 1) `[DONE]`

**Goal:** A `scene` tree round-trips through a binary file on disk with
every concrete C++ type preserved, using the Step 1 bison fix.

**Deliverables:**
- `src/scene/scene.cpp`: `void scene::save(const std::string& path) const`
  and `static scene_ptr scene::load(const std::string& path)`, using
  `bison::stream_serializer`/`stream_deserializer` +
  `dynamic::deserialize_instance()`, opening binary
  `std::ofstream`/`std::ifstream`. Paths sandboxed via the same
  `file_service::resolve_path()`-style logic as elsewhere.
- `scene::load` calls `link_parents()` (from Step 6) on the loaded tree
  before returning, so `world_transform()` works immediately on a freshly
  loaded scene.

**Tests** (`src/scene/tests/test_scene_serialization.cpp`):
- Save then load a scene with one layer containing a two-level object tree
  (parent `object` with a `pose_component` + `mesh_component` +
  `material_component`, one child `object` with just a `pose_component`):
  every node's concrete C++ type survives (`dynamic_cast` succeeds at every
  level, including the components inside the `components` map).
- Loaded scene's field values (position/rotation/scale, mesh dimensions,
  material tint) match what was saved, exactly.
- `world_transform()` on the loaded child object matches what it was before
  saving (validates `link_parents` ran correctly post-load).
- Loading a corrupted/truncated file throws rather than crashing or
  returning a partially-built tree.
- Save path outside the sandbox is rejected.

---

## Step 8 — `genie::context` / `genie::server` `[DONE]`

**Goal:** A genie session has a singleton `scene_manager` (which centralizes
all scene handling — scenes are not stored directly on the context), a
singleton `asset_manager`, and the already-implemented `event_manager`
(Step 13), reachable exactly as
[DESIGN.md §2](DESIGN.md#2-geniecontext--session-state) describes.

**Deliverables:**
- `src/server/scene_manager.hpp/.cpp` — `class scene_manager : public
  bison::dynamic`, session-scoped singleton (mirrors `asset_manager`) that
  owns the `unordered_map<key_t, scene_ptr>` of currently loaded scenes and
  centralizes all load/unload/lookup handling for them (RMI-callable, same
  shape as `asset_manager::load`/`unload`/`find`).
- `src/server/genie_context.hpp/.cpp` — `class context : public
  wish::context`, adding `scene_manager_ptr scene_manager`,
  `asset_manager_ptr asset_manager`, and `event_manager_ptr event_manager`
  (constructed via `event_manager::instantiate()` — see Step 13, already
  implemented). The context does **not** hold a `scenes` map itself; all
  scene access goes through `scene_manager`.
- `src/server/genie_registry.hpp/.cpp` — finalized `register_engine_classes()`
  covering every class from Steps 4-6 plus `asset_manager`, `scene_manager`,
  and `event_manager` (the latter already registered as of Step 13), called
  once at server startup.
- `src/server/genie_server.hpp/.cpp` — override `on_create_context()`,
  `on_session_created()`, `on_create_object()` per DESIGN.md §2 (the latter
  extending `find_singleton_service`-style dispatch for `asset_manager`,
  `scene_manager`, and `event_manager`).

**Tests** (`src/server/tests/test_genie_context.cpp`):
- Starting a `genie::server` and connecting a session produces a
  `genie::context` (verified via a test hook or by downcasting the context
  the server hands to `on_session_created`).
- The session's `asset_manager`, `scene_manager`, and `event_manager` are
  all non-null immediately after `on_session_created` fires.
- Two different sessions get two different `asset_manager`/`scene_manager`/
  `event_manager` instances (no cross-session sharing).
- Within one session, requesting the `asset_manager`'s (or
  `scene_manager`'s/`event_manager`'s) class key twice via
  `on_create_object`-equivalent instantiation returns the *same* instance
  both times (singleton semantics, mirroring the existing
  `find_singleton_service` test pattern in wish if one exists — check
  `extern/wish` test files for the precedent).
- `register_engine_classes()` runs without throwing as part of server
  startup, and running it twice (e.g. two server instances in one process,
  if that's a realistic test scenario) doesn't double-register.

**Small wish change required (approved before implementing):**
`wish::server::on_create_object()` was declared `private` and `override
final`, so `genie::server` had no way to extend its dispatch for its own
session singletons. Changed to `protected` and non-`final` in
`extern/wish/src/server/server.hpp` (implementation in `server.cpp`
unchanged) so `genie::server::on_create_object()` can override it and fall
back to `wish::server::on_create_object(...)` for every class it doesn't
itself recognize. `genie::server::start()` also now calls
`register_engine_classes()` before delegating to `wish::server::start()`,
per DESIGN.md §2.

---

## Step 9 — `Viewport` UI element registration (depends on Step 2) `[DONE]`

**Goal:** `Viewport` exists as a `wish`-namespace class inheriting `Element`,
with the fields from [DESIGN.md §6](DESIGN.md#6-viewport-ui-element-srcuiviewporthppcpp),
instantiable from a client exactly like any other wish widget — but not
rendering anything yet (that's Steps 10-12).

**Deliverables:**
- `src/ui/viewport.hpp/.cpp` — registers `"Viewport"` in `"wish"_key` with
  parent `"Element"_key`; fields `scene` (string), `camera_x`, `camera_y`
  (float), `camera_zoom` (float, default 1.0), `width`, `height` (int32),
  `gamma` (float, default 1.0).
- Wire `register_viewport()` into `register_engine_classes()` even though
  it's a `"wish"`-namespace class — call it right after `wish::registry::
  register_all()` runs, so `Element` already exists.

**Tests** (`src/ui/tests/test_viewport.cpp`):
- `instantiate("wish"_key, "Viewport"_key)` succeeds and the instance has
  `visible`/`children`/`order` fields inherited from `Element` (proves the
  cross-namespace-avoidance decision in DESIGN.md §6 actually works).
- All `Viewport`-specific fields are present with correct default values.
- A `Viewport` can be added as a child of a `Window` the same way any other
  `Element`-derived widget can (exercise via the same import/instantiate
  path an existing wish UI test uses).

---

## Step 10 — Offscreen render target `[DONE]`

**Goal:** `imgui_renderer::begin_render_target(w, h)` /
`end_render_target()` exist with an SDL3 implementation, per
[DESIGN.md §7.1](DESIGN.md#71-offscreen-render-target). Named generically
(not `*_scene_target`) since this is a wish-level primitive with no
knowledge of genie's scene concept.

**Resolved:** web backend's software-rasterizer path
([DESIGN.md §8](DESIGN.md#8-open-items-flagged-for-explicit-review-beforewhile-implementing)
item 2) is deprioritized/stubbed for this iteration — `web_renderer` uses
the base class's null-returning default rather than a CPU rasterizer.

**Deliverables:**
- `extern/wish` change (small, separately reviewable like Step 2): added
  `virtual ImTextureID begin_render_target(int w, int h)` / `virtual void
  end_render_target()` to `imgui_renderer` base (default: return null /
  no-op).
- `sdl3_renderer` override: `SDL_CreateTexture(...SDL_TEXTUREACCESS_TARGET...)`
  + `SDL_SetRenderTarget()`, restoring the previous target on
  `end_render_target()`. The texture is cached and reused across calls with
  the same size, freed in `teardown()`.
- `web_renderer` path: **not implemented** — uses the base no-op default.

**Tests** (`extern/wish/tests/test_imgui_renderer.cpp`,
`extern/wish/tests/test_sdl3_renderer.cpp`):
- `sdl3_renderer::begin_render_target(w, h)` returns a non-null
  `ImTextureID`; drawing into it and calling `end_render_target()` restores
  the previous render target (verified via `SDL_RenderReadPixels` on a
  follow-up draw call, confirming it landed on the window's own backbuffer,
  not the offscreen texture).
- Base `imgui_renderer::begin_render_target` (no override) returns null and
  doesn't throw — headless safety.
- Calling `end_render_target()` without a matching `begin_render_target()`
  is documented and tested as a safe no-op, for both the base class and
  `sdl3_renderer`.

---

## Step 11 — Quad-tree culling `[DONE]`

**Goal:** A `layer`'s spatial index returns the correct set of mesh cells
overlapping a query rect, and rebuilds when marked dirty, per
[DESIGN.md §7.2](DESIGN.md#72-quad-tree-culling).

**Resolved** (DESIGN.md §8 item 1): `pose_component` gains dedicated RMI
setters (`set_position(x, y)`, `set_rotation(r)`, `set_scale(x, y)`) that
write the field(s) and then walk up (via `component_owner`/`object_parent`
userdata back-pointers) to the owning `layer`, marking the changed object's
own mesh cells plus its full descendant subtree dirty. Plain field writes
(deserialization, direct construction) do not dirty anything — a layer's
quad tree is unbuilt/empty by construction and does a full lazy build on
first `query()`, so this is safe.

**Deliverables:**
- `src/spatial/quad_tree.hpp` — a generic `quad_tree<T>` spatial index
  (loose quadtree, AABB-keyed, id-keyed insert/remove) — its own
  `genie_spatial` INTERFACE CMake target, bison-free like `genie_math`.
- `layer.hpp/.cpp` — `mesh_cell_ref{object*, cell_index}`,
  `layer::link_objects()` (owning-layer back-pointer wiring, called by
  `add_object()` and `scene::load()`), `layer::mark_dirty(object&)`,
  `layer::rebuild_quad_tree()` (lazy full build on first call, incremental
  remove+reinsert of dirty objects thereafter), `layer::query(rect)`.
- `mesh_component::cell_count()`/`local_cell_rect(int)` — per-cell local
  rects for a `grid_cols` x `grid_rows` mesh, centered on the object's
  local origin.
- `component.hpp`'s new `component_owner` userdata (component → owning
  object) and `object.hpp`'s `object_parent` extended with `owning_layer`
  (object → owning layer, propagated down by `link_parents()`).
- `pose_component::set_position()`/`set_rotation()`/`set_scale()`, each a
  C++ method plus a registered RMI method.

**Tests** (`src/scene/tests/test_quad_tree.cpp`):
- A synthetic scene with several objects at known positions: querying a
  rect that covers only some of them returns exactly the expected subset.
- An object moved (position field changed) and the layer marked dirty:
  a subsequent query reflects the new position, not the stale one.
- Querying before any `rebuild_quad_tree()` call either lazily builds first
  or documents that it must be called explicitly — pick one and test it.
- A >1x1 grid `mesh_component` produces multiple query-able cells for a
  single object, each with its own correct world AABB.

---

## Step 12 — `render_viewport`: query, draw, post-process, composite `[DONE]`

**Goal:** A `Viewport` with a loaded scene actually renders textured quads
into the SDL3 window, end to end, per
[DESIGN.md §7.3-7.4](DESIGN.md#73-query--draw).

**Note:** the SDL gamma post-process approach is resolved (DESIGN.md §8 item
3) — a flat brightness multiply applied as the composite's `ImGui::Image()`
tint color, not a literal `SDL_SetTextureColorMod()` call (keeps
`render_viewport` backend-agnostic).

**Wish-level prerequisite (approved, separately reviewable — see
[DESIGN.md §7.1's addendum](DESIGN.md#71-offscreen-render-target)):**
`begin_render_target()`/`end_render_target()` alone don't isolate ImGui's
own once-per-frame draw list flush, so `imgui_renderer` gained a second
primitive, `flush_draw_list(ImDrawList&, int w, int h)`, that immediately
submits a caller-built draw list to whatever target is active. Base: no-op.
`sdl3_renderer`: wraps it in a throwaway `ImDrawData` and calls
`ImGui_ImplSDLRenderer3_RenderDrawData()` directly.

**Deliverables:**
- `src/imgui/genie_ui_renderer.hpp/.cpp` — `render_viewport(...)`
  implementing DESIGN.md §7.3-7.4: camera rect computation, quad-tree query,
  a manually built `ImDrawList` populated via `AddImageQuad` inside
  `PushClipRect`/`PopClipRect`, submitted via `flush_draw_list()` while the
  offscreen target is active, layers drawn back-to-front by `order`, gamma
  tint, final `ImGui::ImageWithBg` composite. Also performs Step 13's two
  deferred `event_manager` dispatch points (`"scene_will_render"` before the
  draw loop, `"scene_rendered"` after).
- `app/main.cpp` constructs its `sdl3_renderer` with
  `{{"Viewport"_key.id, render_viewport}}` as `extra_render_fns`.
- `genie::standalone::start()` (mirroring `genie::server::start()`) now
  calls `register_engine_classes()` before delegating to
  `wish::standalone::start()`, so `Viewport`/scene-graph classes exist in
  standalone mode at all.

**Known gap (not closed by this step, see DESIGN.md §8's addendum) --
resolved by Step 14:** `genie::standalone` could not attach `scene_manager`/
`asset_manager`/`event_manager` to its session (`wish::standalone` had no
`on_create_context()` factory hook, unlike `wish::server`), so a real
windowed `genie` app run could not construct/load a scene. Closed by
Step 14's wish-level `on_create_context()`/`session_context_ptr()` hooks.

**Tests:**
- Automated (`src/imgui/tests/test_genie_ui_renderer.cpp`): a `genie::server`
  session (via `memory_server_transport`, mirroring
  `test_genie_context.cpp`'s fixture) builds a scene with one layer and two
  objects at distinct positions sharing one material/texture, saves and
  reloads it through `scene_manager` (exercising the real Step 7 path),
  attaches it to a `Viewport`, and drives one `render_viewport` call against
  a mock `imgui_renderer` test seam (fakes `begin_render_target`/
  `get_or_load_texture`, captures the `ImDrawList` `flush_draw_list()`
  receives). Asserts exactly 2 quads at world-to-screen-correct coordinates,
  correct UVs/tint, plus no-op paths (empty/unknown scene, non-positive
  size, a renderer with no offscreen support) and the `"scene_will_render"`/
  `"scene_rendered"` dispatch order.
- Manual/visual: not performed this session (no windowed environment
  available, and blocked on the standalone-mode gap above regardless) —
  left for a human/follow-up session once that gap is closed.

---

## Step 13 — Event system (`src/events/`) `[DONE]`

**Goal:** `event_manager` exists as a session-scoped singleton per
[DESIGN.md §11](DESIGN.md#11-event-system-srcevents), supporting
channel-wide and channel+source subscriptions, a thread-safe `send()` that
only enqueues, and a caller-driven `dispatch()` that delivers queued events
synchronously on the calling thread.

**Landed ahead of Step 8:** `event_manager` itself, its registration, and
its full test suite are implemented and passing now, so later steps can
already publish/subscribe to events. The two items that depend on
`genie::context`/the render loop existing (adding `event_manager_ptr
event_manager` to `genie::context`, and the per-frame
`dispatch({"scene_will_render"_key})` / `dispatch({"scene_rendered"_key})`
calls) are deferred until Steps 8 and 12 land, respectively, since neither
`genie::context` nor `render_viewport` exists yet.

**Deliverables:**
- `src/events/event.hpp` — `struct event { bison::key_t channel;
  bison::key_t source_id; dynamic_ptr params; };`, `using event_handler =
  std::function<void(const event&)>;`, `using subscription_id = uint64_t;`.
  `source_id` identifies the publisher by a plain, non-owning id value —
  never a `dynamic_ptr`/pointer to the object itself, per DESIGN.md §11's
  "Identifying a source by id, not by pointer" (same reasoning as §5's
  `material_component::material_name`: a persistent subscription holding a
  `dynamic_ptr` would either leak the source object or risk comparing
  against a dangling/reallocated pointer).
- `src/events/event_manager.hpp/.cpp` — `class event_manager : public
  bison::dynamic`, registered `"__GenieEventManager"`. `send()`, two
  `subscribe()` overloads (channel-only, channel+`source_id`, matched by
  `bison::key_t` value equality), `unsubscribe()`,
  `dispatch(const channel_set& channels = {})` (`channel_set` =
  `std::unordered_set<bison::key_t, bison::key_t, bison::key_t>`, since
  `bison::key_t` has no `operator<` for a plain `std::set`; empty = all
  pending channels), per the two-lock (pending queue / subscriber table)
  partition-and-drain contract in DESIGN.md §11. Subscriber table entries
  store `std::optional<bison::key_t> source_filter` (`std::nullopt` = whole
  channel), never a pointer to the filtered object.
- `register_engine_classes()` registers `event_manager` alongside the other
  session singletons. **Done now.**
- **Deferred to Step 8:** `genie::context` gains `event_manager_ptr
  event_manager`; `on_create_object` special-cases its class key exactly
  like `asset_manager`/`scene_manager`. Not yet possible -- `genie::context`
  doesn't exist until Step 8 lands.
- **Deferred to Step 12:** genie's per-session frame tick (wherever the
  render loop walks that session's `Viewport`s) calls
  `dispatch({"scene_will_render"_key})` before `render_viewport` draws and
  `dispatch({"scene_rendered"_key})` right after, so other channels (e.g. a
  future `"before_physics"`) aren't drained at either of those points. Not
  yet possible -- `render_viewport` doesn't exist until Step 12 lands.

**Tests** (`src/events/tests/test_event_manager.cpp`):
- `send()` followed immediately by `dispatch()` (no filter) invokes a
  channel-wide subscriber exactly once, with the correct
  `channel`/`source_id`/`params`.
- A channel+`source_id` subscription only fires for events whose
  `source_id` equals that value; an event with a different (or default)
  `source_id` on the same channel is not delivered to it.
- A channel-wide subscription still receives events regardless of
  `source_id`, alongside any channel+`source_id` subscription also active
  on the same channel.
- Subscribing with a `source_id` that matches an object which has since been
  destroyed does not crash and does not resurrect/access it — `event_manager`
  never dereferences `source_id`, only compares it by value (guards against
  regressing back to storing/comparing a pointer).
- Multiple `send()` calls before a single `dispatch()` deliver all of them,
  in order.
- `send()` called without a following `dispatch()` invokes no handler.
- `dispatch({channel_a})` delivers only events sent on `channel_a`, leaving
  events already queued on `channel_b` undelivered and still pending; a
  later `dispatch({channel_b})` (or a no-filter `dispatch()`) then delivers
  those.
- A no-filter `dispatch()` (default empty set) drains and delivers every
  pending channel in one call.
- `unsubscribe()` stops further delivery to that handler; calling it twice
  does not throw.
- A handler that calls `send()` on the same channel from inside `dispatch()`
  does not get its own event delivered until a later `dispatch()` call for
  that channel (the batch it's running inside of was already taken out of
  the queue).
- `send()` from a background thread (simulated via `std::async`) followed
  by `dispatch()` on the test's main thread delivers the event correctly
  (validates the cross-thread contract).
- Registration does not throw; idempotent on double-call.

---

## Step 14 — `genie::standalone` context factory + E2E textured-quads demo `[DONE]`

**Goal:** Close DESIGN.md §8's addendum (`genie::standalone` couldn't produce
a `genie::context`, so a `Viewport` in the standalone app silently no-opped),
and give `app/main.cpp` an actual scene and UI to render, so Completion
Criterion 3 is achievable by a manual run instead of blocked entirely.

**Wish-level prerequisite (approved, separately reviewable, mirrors Step 8's
`on_create_object` un-sealing):** `wish::standalone` (`extern/wish`) gained
a protected virtual `on_create_context(bison::key_t) -> std::unique_ptr<
bison::rmi::context>` hook (default: `std::make_unique<context>(session_id)`),
called from `on_session_created(bison::rmi::context&)` instead of a
hard-coded construction; a `session_context_ptr()` accessor returning the
session's `sync_context_ptr` (mirrors `wish::server::session_contexts()`,
simplified for standalone's single session); and `on_create_object()`
moving from `private final` to `protected` (overridable), same rationale as
`wish::server::on_create_object()`. Also fixed an unrelated pre-existing
`cmake -P` policy bug in `cmake/StageResources.cmake` (`CMP0007` defaulting
to `OLD` outside the main project's `cmake_minimum_required()`, breaking
resource staging on newer CMake) discovered while building this step.

**Deliverables:**
- `extern/wish/src/standalone/standalone.hpp/.cpp`: the three additions
  above.
- `src/standalone/genie_standalone.hpp/.cpp`: `genie::standalone` overrides
  `on_create_context()` (returns `genie::context`), `on_session_created()`
  (attaches `asset_manager`/`scene_manager`/`event_manager`, mirroring
  `genie::server::on_session_created()`), and `on_create_object()`
  (special-cases genie's three session singletons via
  `wish::detail::current_context`, falling back to
  `wish::standalone::on_create_object()`).
- `app/main.cpp`: a `demo_session` (`genie::standalone` subclass) that, once
  its session exists, installs the checked-in `resources/*.png` icons into
  the session's sandbox, builds a `"Demo"` scene (one layer, four textured
  quads at varied position/rotation/scale, one per icon) via the same
  in-process C++ construction + save/load round-trip
  `src/imgui/tests/test_genie_ui_renderer.cpp`'s `build_test_scene()` uses,
  and builds a `Window` containing a `Viewport` showing it, registered as a
  top-level renderable object the same way
  `ui_template::instantiate_prototype()` registers a template's root.
- `app/CMakeLists.txt`: `GENIE_RESOURCES_DIR` compile definition so the demo
  can locate `resources/*.png` regardless of the process's working directory.

**Tests:**
- `extern/wish/tests/test_standalone.cpp`: a subclass overriding
  `on_create_context()` to return a custom `context` subtype, confirming
  `on_session_created(context&)` receives an instance of that subtype; a
  subclass overriding `on_create_object()` to observe one class and fall
  back to the base for everything else, confirming both paths work.
- `tests/test_genie_standalone.cpp`: `on_session_created` hands back a real
  `genie::context` with all three services non-null; two
  `instantiate("genie"_key, "__GenieAssetManager"_key)` calls against the
  same standalone session return the same underlying instance (singleton
  semantics), mirroring `src/server/tests/test_genie_context.cpp`'s
  equivalent server-side proof.
- Manual/visual: confirmed in this session via a headless Xvfb display --
  `./build/app/genie` run under `DISPLAY=:99 SDL_VIDEODRIVER=x11`, screenshot
  captured with `xwd`/`convert`. The four quads render at the expected 2x2
  positions with visible rotation (Bison, BinaryDice) and non-uniform scale
  (Wish), confirming the render pipeline end-to-end, not just that the app
  starts without throwing.

---

## Step 15 — Vendor miniaudio `[DONE]`

**Goal:** genie can link and call into miniaudio, on the platforms wish
already builds on, with a smoke test proving a device-less engine can
actually decode and mix a real audio file.

**Deliverables:**
- `extern/miniaudio` — genie's own submodule (`mackron/miniaudio`); genie's
  first third-party dependency of its own, alongside `extern/wish`.
- Root `CMakeLists.txt`: `add_subdirectory(extern/miniaudio)` (upstream
  options forced off: examples/tests/tools/install) — miniaudio ships a real
  `CMakeLists.txt` (unlike `stb_image`), so this is the same integration
  shape as wish's `sdl3`/`civetweb`, not a hand-rolled `INTERFACE` target;
  it also picks up that build's own Linux `pthread`/`m`/`dl` linking for
  free.
- `src/CMakeLists.txt`: `target_link_libraries(genie_server PRIVATE
  miniaudio)`; `ole32`/`user32`/`winmm` linked under `if(WIN32)` (unverified
  against a real MSVC/MSYS2 build — DESIGN.md §13.7).

**Tests** (`src/audio/tests/test_miniaudio_smoke.cpp`, new `genie_audio_tests`
GoogleTest target): a `noDevice` engine (`ma_engine_config::noDevice =
MA_TRUE`, explicit channels/sample rate — no real audio hardware touched)
constructs/tears down repeatedly without error; loads a hand-built in-memory
sine-wave WAV via `ma_sound_init_from_file(..., MA_SOUND_FLAG_DECODE, ...)`,
mixes it via `ma_engine_read_pcm_frames()`, and confirms both non-silent
output and correct end-of-playback detection (`ma_sound_at_end()`/
`ma_sound_is_playing()`).

---

## Step 16 — `sound_asset` `[DONE]`

**Goal:** `sound_asset` exists as a registered `"genie"`-namespace bison
class descending from `asset`, following `texture_asset`'s two-phase-load
shape (DESIGN.md §13.2), with a background-thread-safe magic-bytes
validation step.

**Deliverables:**
- `src/assets/sound_asset.hpp/.cpp` — one field (`"path"`), manual
  `clone_ptr()` override, `load_contents()` checking WAV (`"RIFF"`/`"WAVE"`),
  FLAC (`"fLaC"`), and MP3 (`"ID3"` tag or a bare MPEG frame-sync byte
  pair) leading signatures — not a real decode (DESIGN.md §13.2's
  rationale). Deliberately no `is_music`/default-volume field.
- `register_sound_asset()` added to `register_engine_classes()`'s asset
  block, after `register_font_asset()`, before `register_asset_manager()`.

**Tests** (`src/audio/tests/test_audio_classes.cpp`): registration
idempotent; `"path"` field present and typed correctly; `clone_ptr()`
preserves concrete type; `load_contents()` returns `true` for valid
WAV/FLAC/ID3-tagged-MP3/bare-frame-sync-MP3 fixtures and `false` for
garbage/empty files.

---

## Step 17 — `audio_source` component `[DONE]`

**Goal:** `audio_source` exists as a registered component resolving a
`sound_asset` by name (DESIGN.md §13.3), with `play()`/`pause()`/`stop()`
RMI methods, holding zero engine state of its own.

**Deliverables:**
- `src/scene/audio_source.hpp/.cpp` — fields `sound_name`, `volume`, `loop`,
  `autoplay`, `attenuation_model`, `min_distance`/`max_distance`,
  `play_state`, `play_request_id`; `resolved_sound(asset_manager&)` mirrors
  `material_component::resolved_material()` line-for-line; `play()`/
  `pause()`/`stop()` registered as RMI methods mirroring
  `pose_component::set_position`'s `addMethod` shape. `play()` always bumps
  `play_request_id`, which is what lets `audio_manager` (Step 19)
  distinguish "restart an already-playing sound" from "leave it alone."
- `register_audio_source()` added to the component block of
  `register_engine_classes()`, after `register_text_component()`, before
  `register_object()`.

**Tests** (`test_audio_classes.cpp`): registration/defaults/clone;
`resolved_sound()` short-circuits on an empty name without calling
`asset_manager::find()`; two components with the same name share the
cached resolution; `set_sound_name()` invalidates the cache;
`play()`/`pause()`/`stop()` drive the expected `play_state`; repeated
`play()` calls keep bumping `play_request_id`.

---

## Step 18 — `audio_listener` component `[DONE]`

**Goal:** `audio_listener` exists (DESIGN.md §13.4), with a
`master_volume` field and a statically-testable forward-vector derivation.

**Deliverables:**
- `src/scene/audio_listener.hpp/.cpp` — one field (`master_volume`); a
  `static vec2 forward(const transform2d&)` helper applying the canonical
  local vector `{0, -1}` via `apply_vector()`, matching
  `light_component`'s directional-light derivation exactly, callable
  without a live scene for unit testing.
- `register_audio_listener()` added to the component block, after
  `register_audio_source()`.

**Tests** (`test_audio_classes.cpp`): registration/defaults/clone;
`forward()` at identity, 90°, and 180° rotations matches
`light_component`'s own `apply_vector({0,-1})` formula.

---

## Step 19 — `audio_manager` `[DONE]`

**Goal:** A per-session singleton owning one `ma_engine`, ticked once per
`Viewport` render, driving every `audio_source`/`audio_listener` in the
ticked scene plus an independent music/crossfade bus (DESIGN.md §13.5).

**Deliverables:**
- `src/audio/audio_manager.hpp/.cpp` — pimpl'd (`engine_impl` opaque,
  defined only in the `.cpp`, the sole translation unit including
  `<miniaudio.h>`); `instantiate(asset_manager_ptr, resource_dir)`;
  device-less degradation on `ma_engine_init()` failure; `tick(scene&)`
  implementing the full `{stopped,playing,paused} x
  {request-id-changed}` transition table, listener discovery/push,
  self-healing eviction of removed objects, and autoplay; `play_music()`/
  `crossfade_to()`/`stop_music()` RMI methods on the music bus. Every live
  `ma_sound` is constructed in place inside its final storage (a map node
  or a separately heap-allocated `unique_ptr`) — never in a temporary later
  moved in, since miniaudio wires a sound's own address into its engine
  node graph.
- `register_audio_manager()` registers `"__GenieAudioManager"` with
  `play_music`/`crossfade_to`/`stop_music` as RMI methods (mirroring
  `asset_manager::load`'s `addMethod` shape); no fields, no factory (same
  shape as `event_manager`).
- `src/CMakeLists.txt`: `audio/audio_manager.hpp/.cpp` added to
  `genie_server`.

**Tests** (`src/audio/tests/test_audio_manager.cpp`, all running against
whichever engine this environment actually opens — a real device or the
`noDevice` fallback, behaviorally identical either way): construction never
throws regardless of device availability; an autoplay, non-looping source
starts and self-stops (`play_state` writes back to `"stopped"`) once
finished; explicit `play()`/`pause()`/`stop()` drive the expected
create/pause-in-place/resume/tear-down sequence across ticks; removing an
object between ticks evicts its live sound with no explicit cleanup call;
`pose_component::set_position()` between two ticks changes what
`ma_sound_get_position()` reports; zero listeners doesn't crash; two
listeners is deterministic (first found wins); `play_music`/`stop_music`/
`crossfade_to` start/stop/crossfade the music bus correctly, including the
old track surviving until its fade-out duration elapses.

---

## Step 20 — `genie::context`/`genie::server`/`genie::standalone`/registry wiring `[DONE]`

**Goal:** `audio_manager` is reachable exactly like `asset_manager`/
`scene_manager`/`event_manager`/`editor_manager`, in both `genie::server`
and `genie::standalone` (DESIGN.md §13.6).

**Deliverables:**
- `src/server/genie_context.hpp`: `audio_manager_ptr audio_manager`.
- `genie_server.cpp`/`genie_standalone.cpp`'s `on_session_created()`:
  `gs.audio_manager = audio_manager::instantiate(gs.asset_manager,
  gs.resource_dir);` (after `gs.asset_manager` is assigned, since it's a
  constructor dependency).
- Both files' `on_create_object()`: new `"__GenieAudioManager"_key` branch.
- `register_audio_manager()` call added to `register_engine_classes()`'s
  manager block.

**Tests** (`src/server/tests/test_genie_context.cpp`, extending the
existing suite): `audio_manager` non-null immediately after
`on_session_created`; two sessions get distinct instances; `play_music`/
`stop_music` are reachable end-to-end over a real RMI client connection
without throwing.

---

## Step 21 — Integration: `render_viewport` actually drives audio `[DONE]`

**Goal:** Beyond Step 19's direct-`tick()` tests, prove the real call site
added to `render_viewport_forward()`/`render_viewport_deferred()`
(`src/imgui/genie_ui_renderer.cpp`) — right alongside
`render_text_overlay()`/`draw_and_handle_gizmo()`, per §1's render-mode-
parity policy — actually runs during a real `render_viewport()` call.

**Deliverables:**
- `render_viewport_forward()`/`render_viewport_deferred()`: `if
  (gs.audio_manager) gs.audio_manager->tick(*sc);` added right before each
  function's own `render_text_overlay()` call.
- `audio_manager::debug_source_position(key_t)`: a small test-only
  introspection hook (mirroring `asset_manager::debug_decode_count()`'s
  precedent) returning `ma_sound_get_position()`'s result for a tracked id,
  added specifically so this integration test can observe engine-side state
  without needing any miniaudio type in `audio_manager.hpp`.

**Tests** (`src/imgui/tests/test_genie_ui_renderer.cpp`, extending the
existing `memory_server_transport`/`tracking_server` fixture): a new
`build_audio_test_scene()` helper (mirroring `build_test_scene()`'s
save/load-through-`scene_manager` convention) builds a scene with one
`audio_listener` object and one looping, autoplaying `audio_source` object;
two consecutive `render_viewport()` calls, with the source object's
position changed via `pose_component::set_position()` between them, show
two different engine-reported positions — proving the wiring from Step 20
through the actual render call site, not just `audio_manager::tick()`
exercised directly.

---

## Completion Criteria (Iteration 7 — Audio)

Iteration 7 is complete when:
1. `cmake -S . -B build && cmake --build build` succeeds with the new
   `extern/miniaudio` submodule vendored.
2. `ctest --test-dir build` passes, including `genie_audio_tests`, the
   extended `genie_context_tests`, and the extended
   `genie_ui_renderer_tests`.
3. `audio_manager` spatializes an `audio_source` relative to an
   `audio_listener` (position/panning updates each frame, Step 21) and
   correctly crossfades between two music tracks (Step 19).
4. DESIGN.md §13, README.md's Status section, and this file are all updated
   to reflect the shipped design, not a stale draft of it.
5. Every step above is tagged `[DONE]`.

---

## Completion Criteria

Iteration 1 is complete when:
1. `cmake -S . -B build && cmake --build build` succeeds.
2. `ctest --test-dir build` passes all tests (math, assets, scene, context,
   viewport, quad-tree, events, standalone) with no failures.
3. A manual run of the `genie` app, with a hand-built or loaded test scene,
   shows several textured quads correctly positioned/scaled/rotated inside
   a `Viewport`, rendered via the active renderer (SDL3 at minimum; web per
   whatever was decided for the open item in Step 10). **Met** as of Step 14:
   verified via a screenshot of `./build/app/genie` running under Xvfb --
   four textured quads render at their expected 2x2 grid positions with
   visible rotation and non-uniform scale.
4. `scene::save`/`load` round-trips a non-trivial scene with every concrete
   C++ type intact.
5. All three DESIGN.md §8 open items have been explicitly resolved (not
   silently defaulted) and this plan updated to reflect the resolution.
6. `event_manager::dispatch()` correctly decouples a `"scene_will_render"`
   publisher from both a channel-wide and a channel+source subscriber
   (Step 13).
7. Every step above is tagged `[DONE]`.
