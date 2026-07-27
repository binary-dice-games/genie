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
- ~~Physics / collision.~~ Resolved by Iteration 8 — see §14.
- Gameplay logic, scripting, input handling.
- Animation.
- Audio.
- A real shader/material system (this iteration has a single implicit
  alpha-blended textured-quad "shader").
- Multiple cameras, camera blending, split-screen.
- Networked multiplayer beyond what wish's RMI transport already gives for
  free (a single client driving a single session is the target topology).

**Render-mode parity policy** (project-wide, not tied to this or any single
iteration): a `Viewport` picks a `"render_mode"` (§6) -- `Forward` (§7) and
`Deferred` (§12) today, whatever gets added later -- and any renderable
scene-graph capability genie adds (text, a future particle/effects
component, ...) must work under **every** `render_mode`, not just whichever
one was easiest to prototype against. "Forward first, deferred later" is not
an acceptable end state for a shipped feature. In practice this means
preferring a single, mode-agnostic implementation over duplicating draw
logic separately inside `render_viewport_forward()`/`render_viewport_deferred()`
whenever the feature doesn't inherently need per-pass GPU work -- §7.6's text
overlay is the concrete example: one function, called from both, so a third
render mode added later gets text for free instead of needing someone to
remember to wire it up twice.

**Main renderers vs. compatibility renderers** (renderer consolidation,
project-wide policy, see also §12.10's closing note): genie's own
`sdl3_gpu_renderer` (§12.5, SDL3) and `web_deferred_renderer` (§12.10, web)
are genie's two **main** renderer backends -- built by default
(`GENIE_ENABLE_SDL3_GPU`/`GENIE_ENABLE_WEB_DEFERRED`, both `ON`) and the
only ones new code is required to be tested against. wish's own
`sdl3_renderer`/`web_renderer` (forward-only, §7/§12.1) remain in the tree
and selectable via `--renderer sdl3`/`web` for compatibility, but are no
longer a testing requirement for new scene-graph features -- carrying every
new capability through wish's two forward renderers *and* genie's two
deferred ones was the maintenance cost this consolidation removes.

This narrows the render-mode parity policy above in practice, since neither
main renderer implements the ordinary offscreen-target virtuals
(`begin_render_target()`/`flush_draw_list()`) -- both leave them at
`imgui_renderer`'s base no-op (§12.5's, §12.10's own doc comments), the same
contract a headless renderer gets. `render_viewport_forward()` is therefore
a no-op under *both* main renderers: a `Forward`-mode `Viewport` only
actually draws today under a demoted, compatibility-only wish renderer. New
scene-graph features are still written to work correctly under both
`render_viewport_forward()` and `render_viewport_deferred()` (§7.6's shared
text overlay stays the model to follow), but the tested, required-to-pass
verification is `Deferred` mode against `sdl3_gpu_renderer`/
`web_deferred_renderer` -- Forward-path correctness against a wish renderer
is best-effort, not gated.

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

  // Session-scoped singleton, mirrors asset_manager/scene_manager. Pub/sub
  // notification hub decoupling publishers from subscribers -- see §11.
  event_manager_ptr event_manager;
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
  against `scene_manager` once the session exists. Also constructs
  `s.event_manager = event_manager::instantiate()` (§11) -- it needs no
  `sync_context_ptr` of its own, since its pending-event queue and
  subscriber table are each independently `bison::synchronized`.
- `on_create_object()` override that extends wish's `find_singleton_service`-
  style dispatch ([context.cpp:29-41](extern/wish/src/context/context.cpp)) to
  also special-case the `asset_manager`'s, `scene_manager`'s, and
  `event_manager`'s class keys, returning the session's existing instance
  instead of constructing a fresh one via `instantiate()`.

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
    `layer::rebuild_quad_tree()` (§7.3) to recompute every mesh cell's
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
- `class material_asset : public asset` — fields: `std::string image`
  (a `"<atlas path>#<image name>"` reference, §18.3; resolves to up to
  three textures — albedo always, normal/depth only if the atlas image has
  those channels, consumed by the deferred rendering pipeline's geometry
  pass, §12 — a missing channel means a flat `(0,0,1)` normal / zero depth
  offset respectively), `float r, g, b, a` (tint), `std::string
  shader_name` (§16: an optional `shader_asset` reference customizing the
  deferred geometry pass's fragment stage; unset means the forward path
  always draws an alpha-blended textured quad and the deferred path uses
  one fixed pair of geometry/lighting shaders).
- `class font_asset : public asset` — field `std::string path` (relative
  TTF/OTF path, sandboxed the same way `texture_asset::path` is) and `float
  size` (default `16.0`, the base pixel size to rasterize at, before any
  camera/object-transform scaling a consumer applies on top — see
  `text_component`, §5, and §7.6's scaling formula). The resolved `ImFont*`
  is, like `texture_asset::texture_id_`, a plain C++ member, never a bison
  field — font handles are per-renderer/per-atlas state, meaningless to
  serialize. `load_contents()` validates the file's leading bytes against
  the known SFNT/OpenType signatures (`0x00010000`, `"OTTO"`, `"true"`,
  `"typ1"`, `"ttcf"`) rather than a full parse — deliberately avoids adding
  a font-parsing dependency, since real glyph rasterization can only happen
  later anyway, on the render thread, through a renderer's own
  `wish::imgui_renderer::get_or_load_font()` (§7.6), never on
  `asset_manager`'s background worker.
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
    `float scale_y` (default `1`), `float depth` (default `0`) — base depth
    for the deferred rendering pipeline's geometry pass (§12): final
    per-pixel depth is this value plus a per-pixel offset sampled from the
    material's atlas image's depth channel (§18.3), so overlapping quads
    interleave correctly via a real depth test instead of draw order. Unlike position/rotation/
    scale, `depth` has no dedicated setter — it doesn't affect the XY
    culling AABB `layer`'s quad-tree tracks, so there's nothing to mark
    dirty; read/write it as a plain field, like `mesh_component`'s
    `width`/`height`. (bison's `field` has no `vec2` variant, so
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
  - `class light_component : public component` — a light source for the
    deferred rendering pipeline (§12). Fields: `key_t light_type` (default
    `"Point"_key`, or `"Directional"_key`), `float color_r`/`color_g`/`color_b`
    (default `1.0`, following `material_asset`'s `r`/`g`/`b` convention),
    `float intensity` (default `1.0`), `float range` (default `200.0`,
    meaningful only for `"Point"_key`). Deliberately no position/direction
    fields: world position comes from the owning `object`'s
    `world_transform()` like every other component, and a directional
    light's direction is *derived* by applying that same transform to the
    canonical local vector `{0, -1}` (`transform2d::apply_vector()`) rather
    than stored redundantly. No spatial index of its own (unlike mesh
    cells, lights are never inserted into `layer`'s quad-tree) — §12.2 has
    the full rationale.
  - `class text_component : public component` — a world-space text label:
    a box, a string, a tint, and a font reference, drawn by §7.6's shared
    text overlay pass. Fields: `float width`/`height` (default `0`,
    world-space size of the text box, **centered on the owning object's
    local origin** — same convention as `mesh_component::width`/`height`;
    position/rotation/scale come from `pose_component`, not a separate
    offset field), `std::string text` (default `""`), `std::string
    font_name` (default `""` — the same lookup name passed to
    `asset_manager::load()`/`find()` for the `"FontAsset"_key` class), and
    `float r`/`g`/`b`/`a` (default `1.0` each, mirroring `material_asset`'s
    tint). Like `material_component::material_name`, `font_name` is a name,
    not a `dynamic_ptr` — the same asset_manager-caching-is-the-only-sharing-
    mechanism rule the paragraph below states applies here too.
    `resolved_font(asset_manager&)` resolves and caches the referenced
    `font_asset` lazily in a non-serialized `resolved_font_` member,
    invalidated by `set_font_name()` — line-for-line
    `material_component::resolved_material()`'s pattern. No spatial index
    of its own, for the same reason `light_component` has none: a text
    label has no mesh-cell shape to hang a quad-tree entry off of; §7.6's
    overlay pass walks `layer::for_each_descendant()` and culls each text
    object's world AABB against the camera rect directly instead.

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
  - Plain (non-`userdata`, non-field) C++ members holding `layer`'s
    `quad_tree` spatial-index instance(s) (never serialized — each is a
    derived/cached acceleration structure; see §7.2/§7.3). Not `userdata`:
    `userdata_` is a single slot per `dynamic` instance, but `layer` needs
    more than one independent index (mesh-cell culling now, collision/
    whole-object-AABB culling later, §7.2) — cramming several into one
    `userdata` payload is worse than just declaring them as ordinary typed
    members. Plain members also sidestep a hazard `userdata` would
    introduce: `cloneable_dynamic<layer>`'s generated `clone_ptr()`
    constructs a fresh, default-constructed `layer` and fills it in via
    `dynamic::clone_into()`, which copies `userdata_` **as a shallow
    `shared_ptr` copy** — a cloned layer holding its quad tree in
    `userdata` would end up pointing at the exact same tree object as its
    source. `clone_into()` has no knowledge of `layer`'s own plain members
    at all, so they're simply left at whatever the fresh instance's normal
    C++ default-construction already gave them — which for a quad tree is
    exactly the desired outcome: an independent, empty, dirty index that
    lazily rebuilds from the clone's own (already deep-cloned) `"objects"`
    on first query. No custom `clone_ptr()` override needed for this.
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
- `"render_mode"` (`key_t`, default `"Forward"_key`) — `"Forward"_key`
  (this section's classic textured-quad draw list) or `"Deferred"_key`
  (§12's G-buffer + lighting pass). A `"Deferred"` viewport rendered by a
  backend that doesn't implement `genie::deferred_capable_renderer` is a
  safe no-op (reserves layout space, draws nothing) — the same contract
  the forward path already has for a headless renderer.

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

This section documents the **forward** rendering path specifically
(`render_viewport_forward()`, the default and the only path when a
`Viewport`'s `"render_mode"` is unset or `"Forward"_key`). §12 documents the
alternative **deferred** path (`render_viewport_deferred()`); §12.3 covers
the small dispatcher (`render_viewport()`) that picks between the two.

### 7.1 Offscreen render target

Added to `imgui_renderer`: `virtual ImTextureID begin_render_target(int w,
int h)` / `virtual void end_render_target()`. Named generically (not
`*_scene_target`) since this is a wish-level primitive with no knowledge of
genie's scene concept — from the renderer's point of view it is simply "start
drawing into a separate offscreen target of this size." Base implementation
returns null (headless-safe, "not supported"). Overridden per backend:

- **`sdl3_renderer`**: `SDL_CreateTexture(..., SDL_TEXTUREACCESS_TARGET, w,
  h)` + `SDL_SetRenderTarget()`, restoring the previous target in
  `end_render_target()`. The texture is cached and reused (recreated only if
  the requested size changes) and freed in `teardown()`; the handle is
  reused as `ImTextureID` exactly like `get_or_load_texture()` already does
  (`reinterpret_cast<ImTextureID>(SDL_Texture*)`).
- **`web_renderer`**: implemented (no longer deferred, see §8) — since this
  backend runs ImGui headlessly with no GPU to redirect draws to, the
  offscreen target lives in the *browser* instead: a render target's color
  attachment is assigned an id from the same space as normal texture ids, a
  `target_id` field on the `FRAME` message tells the browser to render a
  batch of draw commands into an offscreen WebGL framebuffer/texture
  instead of the canvas, and that texture is then sampled like any other
  texture by later compositing draw commands. See "Offscreen Render
  Targets" in wish's `src/web/DESIGN.md` for the full design (wire format,
  vertical-flip handling, synchronous vs. rAF-deferred rendering).

**Addendum (Step 12): `flush_draw_list()`.** `begin_render_target()`/
`end_render_target()` alone only redirect *raw* SDL draw calls — ImGui itself
still accumulates one draw list per window and flushes all of them together
in a single backend call at `end_frame()`, so `AddImageQuad` calls issued
between `begin_render_target()`/`end_render_target()` would *not* actually
land on the offscreen texture; they'd be flushed to the window backbuffer at
the normal end-of-frame point like everything else. `imgui_renderer` gained
a second primitive to close this gap: `virtual void
flush_draw_list(ImDrawList& draw_list, int w, int h)`, which immediately
submits a caller-built `ImDrawList` to whatever target is currently active,
bypassing the once-per-frame path entirely. Base implementation is a no-op
(headless-safe, same "unsupported" contract as `begin_render_target()`);
`sdl3_renderer`'s override wraps the list in a throwaway `ImDrawData` and
calls `ImGui_ImplSDLRenderer3_RenderDrawData()` directly. `render_viewport()`
(§7.4) builds its own `ImDrawList` via `ImGui::GetDrawListSharedData()`,
populates it with `AddImageQuad` calls, and flushes it this way while the
offscreen target from `begin_render_target()` is still active.

### 7.2 Quad-tree spatial index

`src/spatial/quad_tree.hpp` — `template <typename T> class quad_tree`, a
generic AABB-keyed spatial index, **not** a mesh-cell-specific structure.
This iteration's only consumer is `layer`'s culling index (below), but
the type itself carries no rendering-specific assumptions: later
iterations broad-phase collision detection and whole-object culling
(distinct from the per-mesh-cell culling below) both need "find all
entries whose AABB overlaps this query rect," and both should reuse this
same type rather than growing their own bespoke tree — a `layer` may end
up holding more than one `quad_tree` instance (e.g. one for mesh-cell
render culling, later one for collision bounds), each templated on
whatever payload `T` that use case needs (a `{object*, cell_index}` pair
for render culling; an `object*` alone for whole-object AABB culling or
collision broad-phase). Physics/collision itself is still out of scope
for this iteration (§1) — this section only commits to the index type
being reusable when that lands, not to building the collision use yet.

**Id-keyed entries, not pointers (implemented, simplified from the
originally-sketched bit-packed path encoding below).** Each inserted entry
is identified by an opaque monotonically-increasing `uint64_t` id, not a
raw pointer/back-pointer into node storage — a raw pointer would dangle if
a node were ever freed/reallocated. `quad_tree<T>` is a loose quadtree of
actual heap-allocated nodes (`unique_ptr<node> children[4]`, lazily
created); `insert()` descends from the root while the inserted AABB fits
entirely within one child quadrant, stopping (and appending the entry to
the current node's list) once it no longer fits a single quadrant or
`max_depth` (default 8) is reached, and returns the new id. A side
`unordered_map<id, node*>` records which node holds each id, so `remove(id)`
erases the entry directly from that node's list — an id lookup, not a
tree walk, matching this section's original goal even though the id
itself is no longer the node's own path-encoded location.

The original design below sketched packing each entry's id as its
quad-tree path (A/B/C/D per level, 2 bits/level, sentinel bit marking
depth) instead of a plain counter, specifically to enable an
ancestor-prefix dirty short-circuit. That scheme was **not** implemented:
`layer`'s dirty-tracking granularity (§7.3) is per-*object*, not
per-quad-tree-ancestor, so the O(1) whole-subtree dirty-marking the path
encoding would have enabled doesn't come up in practice for this
iteration's only consumer, and the plain-counter id is simpler to get
right. `quad_tree<T>` remains generic and reusable if a future consumer's
access pattern makes the path-encoding worthwhile; the sketch is kept
below for that reference.

**Ancestor-prefix dirty short-circuiting (not implemented — see above).**
Because a descendant's id always has its ancestor's id as a bit-prefix
(after the sentinel), the tree can mark an entire subtree dirty in O(1) by
recording just the ancestor's id, and a query/rebuild walk can test "is
this id's prefix already in the dirty set" before descending further,
skipping the rest of that subtree once it hits a dirty ancestor rather
than checking every descendant individually. This is an optimization on
top of the entry-level dirty tracking below, not a replacement for it —
it only pays off when several dirtied entries happen to share a common
quad-tree ancestor, which isn't guaranteed (a moved parent object's
children can land in any
quadrant; scene-graph adjacency and quad-tree adjacency are unrelated).

### 7.3 Mesh-cell culling instantiation

`layer`'s plain-member quad tree (§5) is a `quad_tree<mesh_cell_ref>`
(`mesh_cell_ref` = `{object* obj, uint16_t cell_index}`) indexing one entry
per **mesh cell** — i.e. for an object with a `mesh_component` grid larger
than 1x1, one AABB per grid cell, not one AABB per object — keyed by its
world-space AABB (`object::world_transform()` applied to the cell's local
rect).

Rebuild is lazy and **incremental**, not a whole-tree rebuild on any
change: re-clearing and re-inserting every mesh cell in the layer whenever
a single object moves is wasteful once a layer holds more than a handful
of objects.

- **Dirty unit is a mesh cell, not a layer.** When a cell's world AABB
  goes stale, only that entry's id is removed and reinserted at its new
  AABB (via the generic `quad_tree` id-keyed operations above) —
  everything else in the tree is untouched.
- **Dirty propagates down the subtree, not just the changed object.**
  `pose_component` transforms compose down the tree
  (`object::world_transform()` walks up through parents), so moving a
  parent invalidates the world AABB of every descendant's mesh cells too,
  not just the moved object's own. Marking dirty therefore means: the
  changed object's own mesh cells, plus a walk down its `"children"`
  subtree marking every descendant's mesh cells dirty as well. An object
  with no children touches only its own cells; an object near the scene
  root touches everything under it — which degrades to the equivalent of
  a full rebuild in the worst case, but is no worse than today's
  always-rebuild baseline and strictly better whenever the moved object
  is a leaf or has a small subtree (the common case: most moving objects
  — projectiles, characters — are leaves).
- **Rebuild pass**, run lazily on next query rather than eagerly on
  every change: walk the set of dirty mesh-cell ids accumulated since the
  last rebuild, remove-and-reinsert each at its current
  `object::world_transform()`-derived AABB, then clear the dirty set.
  A layer with no dirty cells since its last query is a no-op.

**Clone independence.** Because the quad tree is a plain `layer` member
rather than `userdata`, `clone_into()` (the shared base `dynamic` cloning
logic every `cloneable_dynamic<T>` relies on) never touches it at all —
`clone_into()` only knows about `dynamic`'s own state
(`fields_`/`methods_`/`factory_`/`userdata_`). The inherited, unmodified
`cloneable_dynamic<layer>::clone_ptr()` therefore already does the right
thing with no override needed: it constructs a fresh `layer`, whose quad
tree member is default-constructed empty/dirty like any other new
`layer`, then `clone_into()` deep-clones `"objects"` on top. The clone
naturally rebuilds its own entries from its own (independently cloned)
objects on first query — there is no shared-tree aliasing hazard to guard
against, unlike the `userdata`-based design this replaced.

**Resolved** (see §8, item 1): marking cells dirty needs a write hook on
`pose_component`'s position/rotation/scale fields — and, per the
propagation rule above, that hook must reach the owning `layer` (to add
the changed object's own cells plus its subtree's cells to the dirty
set), not just flip a bool on the component itself. `bison::dynamic` has
no generic field-change callback, so `pose_component` gains dedicated
RMI setters (`set_position(x, y)`, `set_rotation(r)`, `set_scale(x, y)`)
that write the field(s) and then walk up to the owning `layer` via the
`userdata` parent back-pointer, marking the changed object's own mesh
cells plus its subtree's dirty. The underlying fields remain plain
`bison::field`s for persistence; callers that want dirty-tracking to fire
use the setters instead of writing fields directly. Plain field writes
(deserialization, direct test construction) don't dirty anything, but a
freshly loaded/cloned/constructed `layer`'s quad tree starts empty/dirty
and rebuilds lazily on first query, so this is safe.

### 7.4 Query + draw

`render_viewport` (`src/imgui/genie_ui_renderer.hpp/.cpp`), implemented in
Step 12:
1. Computes the camera's world-space visible rect from `camera_x/y/zoom` and
   the viewport's `width`/`height`.
2. Queries each visible layer's quad-tree for overlapping cells.
3. For each hit, builds the mesh cell's four world-space corners from
   `object::world_transform()` applied to `mesh_component::local_cell_rect()`
   (rotation-aware, unlike `transform_rect()`'s AABB), converts them to
   screen space by the camera transform, and calls
   `ImDrawList::AddImageQuad(tex, p1..p4, uv1..uv4, tint)` on a manually
   built `ImDrawList` — `uv1..uv4` are the cell's proportional slice of the
   shared material texture for a >1x1 mesh grid (`(col/cols, row/rows)` ..
   `((col+1)/cols, (row+1)/rows)`); `tint` is the resolved `material_asset`'s
   `r/g/b/a`.
4. Draws happen into that manually built `ImDrawList`, wrapped in
   `PushClipRect`/`PopClipRect` to the viewport rect, then submitted with
   `flush_draw_list()` (§7.1's addendum) while the offscreen target from
   `begin_render_target()` is still active — this is what actually lands
   them on the offscreen texture rather than the window backbuffer.
5. Layers are drawn back-to-front by `"order"`, via `scene::
   for_each_layer_ordered()` (§5's own reimplementation of `Element::
   refresh_children_order()`'s caching pattern, not a literal call into it).

Each hit's texture is resolved/GPU-uploaded lazily: `render_viewport` calls
`imgui_renderer::get_or_load_texture()` on the `texture_asset`'s `"path"`
field the first time it's drawn, caching the resulting `ImTextureID` on the
`texture_asset` instance itself (`texture_asset::set_texture_id()`) so
later frames skip the lookup — the synchronous-GPU-upload step
`texture_asset.hpp`'s doc comment describes as deferred past Step 4/5.

`render_viewport` also performs Step 13's two deferred dispatch points here
(not from a separate wish-level render-loop hook, since none exists for
this): `event_manager->dispatch({"scene_will_render"_key})` right after
`begin_render_target()` succeeds, before the draw loop, and
`dispatch({"scene_rendered"_key})` right after `end_render_target()`. A
session with more than one `Viewport` fires both channels once per
`Viewport` per frame, not once per frame session-wide — acceptable for this
iteration's scope (a single-viewport genie session), flagged here in case a
future multi-viewport use case wants a session-wide "one dispatch per frame"
guarantee instead.

### 7.5 Post-process + composite

**Resolved** (see §8, item 3): `render_viewport` applies `gamma` as the
composite's `ImGui::Image()`/`ImageWithBg()` tint color
(`ImVec4(gamma, gamma, gamma, 1.0)`) rather than a literal
`SDL_SetTextureColorMod()` call — `imgui_renderer`'s public API has no
backend-specific texture handle for genie to call `SDL_SetTextureColorMod`
on, and ImGui's own tint parameter is itself a per-vertex color multiply
over the sampled texture, the identical effect that call would have had.
This keeps `render_viewport` backend-agnostic (no SDL dependency) while
still landing on the same "flat per-channel brightness multiply"
approximation the open item accepted, rather than true per-pixel gamma
correction (still future work if genie ever adopts SDL3's GPU API).

### 7.6 Text overlay (shared, mode-agnostic — all render modes)

`text_component`s (§5) are drawn by one function,
`render_text_overlay()` (`genie_ui_renderer.cpp`), called from **both**
`render_viewport_forward()` and `render_viewport_deferred()` right after
each one's own composite `ImGui::Image()`/`ImGui::ImageWithBg()` call — not
from `render_viewport()`'s dispatcher itself, since neither mode function
has any other way to report back where its composite landed on screen
except by the caller reading `ImGui::GetItemRectMin()` immediately
afterward (the same thing `draw_and_handle_gizmo()`, called right after
text in both functions, already does for its own gizmo overlay). This one-
function-called-twice shape is the concrete instance of §1's render-mode
parity policy: there is no separate "deferred text" implementation to keep
in sync, and a third render mode added later only needs the same one call
added after its own composite.

**Why an overlay, not baked into either path's offscreen texture.** The
forward path's mesh quads and the deferred path's lit result are each
their own offscreen render — genie's own manually-built `ImDrawList` (via
`imgui_renderer::begin_render_target()`/`flush_draw_list()`) for forward,
raw `SDL_GPU` passes through `deferred_capable_renderer` for deferred.
Baking text into *either* would mean either building a whole new font-
atlas-sampling GPU shader pipeline for the deferred path (glyph rendering
fundamentally needs ImGui's own font atlas, which the deferred path's
custom pipelines have no access to) or adding brand-new
`begin_render_target()`/`flush_draw_list()` support to `sdl3_gpu_renderer`
(§12.5) just for this. Instead, `render_text_overlay()` draws directly onto
the *current window's* draw list via `ImGui::GetWindowDrawList()` — the
same draw list every other wish widget already flows through at
`end_frame()` on every backend — so it needs no new render-target/flush
support anywhere and no new shader.

**Deliberate trade-off**: text drawn this way lands *after* each path's
composite, so it is not affected by the `"gamma"` post-process tint (§7.5)
and is never lit by the deferred lighting pass (§12.6) — it is effectively
an unlit, always-crisp overlay in both modes alike. This is a consistent
simplification (identical in both modes, not an asymmetry between them),
accepted for the same reason §7.5's gamma approximation was: it avoids a
disproportionate amount of new GPU work for a cosmetic difference. Revisit
if a scene ever specifically wants text affected by scene lighting/post-
process.

**Per-object algorithm**, run once per visible layer via
`layer::for_each_descendant()` (no quad-tree — see §5's `text_component`
entry for why):
1. Skip if the object has no `TextComponent`, or its `"text"` field is
   empty.
2. `resolved_font(asset_manager&)` (§5) → skip if null (no `font_name`, or
   the name doesn't resolve to a loaded `font_asset`).
3. `resolve_font()` (mirrors §7.4's `resolve_texture()` exactly) → calls
   `imgui_renderer::get_or_load_font(path, size)` → skip if null (not
   uploaded to the GPU yet this frame — the same first-load contract
   `resolve_texture()` already has for images, and every `get_or_load_font()`
   implementation documents explicitly).
4. `text_component::local_rect()` (§5) → `object::world_transform()` →
   `transform2d::transform_rect()` for a rotation-aware world AABB, exactly
   like `layer::rebuild_quad_tree()` uses for mesh cells (§7.3).
5. **Cull**: skip if that world AABB doesn't intersect the viewport's
   current camera rect (a direct per-object `rect::intersects()` call — no
   spatial index, since layers only index mesh cells).
6. Convert the AABB's corners to screen space via the same `to_screen()`
   math the mesh loop uses, then offset by `ImGui::GetItemRectMin()` (the
   composited image's on-screen position) to get absolute screen
   coordinates.
7. **Font pixel size**: `font_asset::size` (its base pixel size) times the
   ratio of the box's on-screen height to its local height. This single
   ratio folds in camera zoom, the object's own `pose_component` scale, and
   rotation-driven AABB growth all at once — text visually scales with the
   camera and the object's transform, per the chosen design (as opposed to
   a fixed on-screen pixel size).
8. Tint via `ImGui::ColorConvertFloat4ToU32` from the component's
   `r`/`g`/`b`/`a` fields, same call `material_asset`'s tint already uses.
9. `ImDrawList::PushClipRect()` to the box's absolute screen rect
   (**not** intersected with whatever clip rect the enclosing window/layout
   currently has active — passing `intersect_with_current_clip_rect=false`
   is required, not cosmetic: an ancestor's unrelated, possibly much
   smaller or differently-positioned clip rect would otherwise silently AND
   away this box and discard the text entirely, which is exactly what
   happened during development until this was caught by a vertex-count
   assertion in `test_genie_ui_renderer.cpp`), then `AddText(font, px,
   abs_min, tint, text, nullptr, wrap_width)` with `wrap_width` = the box's
   screen width, then `PopClipRect()`. `AddText`'s `wrap_width` handles
   horizontal word-wrap; the pushed clip rect is what keeps text inside the
   box on the height axis, since ImGui has no built-in vertical
   line-count cutoff.

---

## 8. Open items (flagged for explicit review before/while implementing)

1. ~~**Quad-tree dirty-tracking mechanism**~~ — **resolved** (Step 11):
   `pose_component` gains dedicated RMI setters (`set_position(x, y)`,
   `set_rotation(r)`, `set_scale(x, y)`) that write the underlying
   field(s) and then walk up via the `userdata` parent back-pointer to
   mark the owning `layer`'s affected mesh cells dirty (the changed
   object's own cells plus its subtree's, per §7.3's propagation rule).
   Plain field writes (e.g. during deserialization/`scene::load`) do not
   trigger dirtying — a freshly loaded/cloned `layer` is dirty by
   construction and rebuilds lazily on first query, so this is safe (§7.3).
2. ~~**Web backend's offscreen scene rendering**~~ — deprioritized/stubbed
   as of Step 10 (`web_renderer` used the base
   `imgui_renderer::begin_render_target()`'s null-returning default rather
   than a CPU software rasterizer); **actually implemented** in a follow-up
   change to wish itself (see §7.1): the offscreen target is created and
   owned by the browser (a WebGL framebuffer/texture keyed by a new
   `target_id` field on the `FRAME` message), not a CPU rasterizer, so
   `web_renderer` needed no software rendering path after all.
3. ~~**SDL backend's gamma post-process**~~ — **resolved** (Step 12): a flat
   per-channel brightness multiply, applied as the composite `ImGui::Image()`
   call's tint color rather than a literal `SDL_SetTextureColorMod()` call
   (keeps `render_viewport` backend-agnostic — see §7.5). True per-pixel
   gamma via SDL3's GPU API remains future work if ever needed.
4. ~~**Quad-tree sharing across `layer::clone_ptr()`**~~ — **resolved**:
   storing the quad tree as `userdata` would have made `clone_into()`'s
   shallow copy leave a cloned layer pointing at its source's quad tree;
   storing it as a plain `layer` member instead sidesteps the hazard
   entirely — `clone_into()` never touches it, so the clone's
   default-constructed (empty/dirty) member is already correct with no
   custom `clone_ptr()` override needed (§5, §7.3).

(The namespace/inheritance question and the render-dispatch-table extension
point that were open during design are resolved in §6, not left open here.)

**Addendum (discovered during Step 12, resolved in Step 14): `genie::standalone`
could not produce a `genie::context`.** `render_viewport` reaches
`scene_manager`/`asset_manager`/`event_manager` through `genie::context`
(§2), which only `genie::server` constructed — `genie::server::
on_create_context()` overrides a virtual hook `wish::server` already
exposed for this. `wish::standalone` had no equivalent hook: its private,
`final` `on_session_created(bison::rmi::context&)` hard-constructed a plain
`wish::context` with no factory seam, so `genie::standalone` (used by the
`genie` app, `app/main.cpp`) couldn't attach its own services to a
standalone session. `render_viewport` itself, and its automated test,
don't depend on this — they're exercised directly against a `genie::server`
session (mirroring `src/server/tests/test_genie_context.cpp`'s fixture) —
but a real windowed `genie` app run with a loaded scene needed it fixed
first.

**Resolved** (Step 14): `wish::standalone` (`extern/wish`) gained a
protected virtual `on_create_context(bison::key_t) -> std::unique_ptr<
bison::rmi::context>` hook, called from `on_session_created(bison::rmi::
context&)` instead of a hard-coded `std::make_unique<context>(...)`, plus a
`session_context_ptr()` accessor (mirroring `wish::server::
session_contexts()`, simplified for standalone's single session) and
`on_create_object()` moving from `private final` to `protected`
(overridable) — the same un-sealing Step 8 did for `wish::server::
on_create_object()`. `genie::standalone` overrides all three: `
on_create_context()` returns a `genie::context`; `on_session_created()`
attaches `asset_manager`/`scene_manager`/`event_manager` via `
session_context_ptr()`; `on_create_object()` special-cases genie's three
session singletons via `wish::detail::current_context` (the same
thread-local `wish::standalone::on_create_object()` already used
internally), falling back to `wish::standalone::on_create_object()`.
`app/main.cpp` now builds a real demo scene and a Window+Viewport showing
it once the session exists, closing the loop end-to-end.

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
  `src/server/genie_registry.*`, `src/events/*`.
- `genie_math_tests` (GoogleTest) — transform composition, rect
  intersection.
- `genie_scene_tests` (GoogleTest) — class registration doesn't throw;
  `scene::save`/`load` round-trip (including verifying concrete
  `pose_component` type survives via the §9 fix); transform composition
  across parent/child objects; quad-tree query returns expected cells for a
  small synthetic scene.
- `genie_events_tests` (GoogleTest) — see §11 for coverage.
- `GENIE_ENABLE_SDL3_GPU` (CMake option, default `ON`, §1, §12) — genie's
  main SDL3 renderer; when on, compiles `src/render/sdl3_gpu_renderer.*`,
  `src/imgui/genie_shaders.*`, and wish's vendored-but-normally-unbuilt
  `imgui_impl_sdlgpu3.cpp` (`extern/wish/extern/imgui/backends/`) into
  `genie_server`; compiles `src/imgui/shaders/*.glsl` to embedded SPIR-V
  byte-array headers via `cmake/CompileShader.cmake`/`cmake/bin2header.cmake`
  (requires `glslc` on `PATH`); and registers `genie_ui_renderer_deferred_tests`
  (GoogleTest) — see §12.9 for coverage.
- `GENIE_ENABLE_WEB_DEFERRED` (CMake option, default `ON`, §1, §12.10) —
  genie's main web renderer; when on, compiles `src/render/web_deferred_renderer.*`,
  `src/render/web_gbuffer_protocol.*`, embeds `resources/embedded/web_deferred/*`
  as byte-array headers, and registers `genie_web_gbuffer_protocol_tests`/
  `genie_web_deferred_renderer_tests` (GoogleTest, `src/render/tests/`).
  Requires `WISH_ENABLE_WEB=ON`, which this project's top-level
  `CMakeLists.txt` seeds to `ON` by default (wish's own default is `OFF`).
- `genie_toolchains` (§17, unconditional, no CMake option) — the
  wish/SDL3/box2d/miniaudio-free asset-baking library (`src/toolchains/*`),
  linked into the new `tools/asset_processor` (`genie_asset_processor` CLI)
  and tested directly as `genie_toolchains_tests` (`src/toolchains/tests/`).
  The top-level `CMakeLists.txt`'s always-run `genie_assets` `ALL` target
  runs `genie_asset_processor` against `assets/` -> `resources/` on every
  build; `app`'s `genie` target depends on it.

---

## 11. Event system (`src/events/`)

**Goal:** decouple publishers from subscribers via channel-based pub/sub —
e.g. a `Viewport` notifying interested objects that its scene is about to
render, without either side knowing about the other. Session-scoped
singleton, mirroring `asset_manager`/`scene_manager` (§2/§4/§8): reachable
as `genie::context::event_manager`, special-cased in `on_create_object`
alongside the other two.

### Core types (`src/events/event.hpp`)

- `bison::key_t channel` identifies a channel (e.g. `"scene_will_render"_key`).
  There is no central channel registry — any key works, the same way RMI
  method names aren't centrally registered either; a channel exists purely
  by convention between whoever calls `send()` and whoever `subscribe()`s.
- `struct event { bison::key_t channel; bison::key_t source_id; dynamic_ptr params; };`
  — `source_id` identifies the publishing object *by id*, never by pointer
  (see "Identifying a source by id, not by pointer" below); a default/zero
  `bison::key_t` means a global event with no single owner. `params` is a
  free-form payload `dynamic`, with its field layout agreed by convention
  between that specific publisher and its subscribers, the same way RMI
  method parameter shapes are.
- `using event_handler = std::function<void(const event&)>;`
- `using subscription_id = uint64_t;` — opaque handle returned by
  `subscribe()`, passed back to `unsubscribe()`.

### Identifying a source by id, not by pointer

A channel+source subscription (below) has to keep *something* identifying
"that one object" alive in the subscriber table for as long as the
subscription itself lives — which, for a persistent subscription (as
opposed to `params`, which only lives for one queued event's lifetime), can
be an arbitrarily long time. Storing a `dynamic_ptr` there would either keep
the source object alive forever just because something once subscribed to
its events (a silent, hard-to-diagnose leak), or, if a raw pointer were
stored instead to avoid that, risk comparing against a dangling pointer, or
worse, one a new, unrelated object has since been reallocated at — a
false-positive match. Both hazards are the exact reason §5 ("Referencing
assets from the scene tree") already forbids a `dynamic_ptr` field where a
lookup id/name will do: `material_component` stores `material_name`, not a
pointer to the `material_asset`, and resolves it lazily through
`asset_manager` only when actually needed.

The event system applies the same rule: `source_id` is a plain
`bison::key_t` value — not owning, not dereferenceable, and cheap to compare
— that the publisher already uses to identify itself elsewhere (e.g. an
`object`'s `"name"` field hashed to a key, or any other stable id the
publishing subsystem maintains). `event_manager` never stores or resolves an
actual object; it only ever compares `source_id` values. If a subscriber's
handler needs the object's actual data, the publisher includes it in
`params` for that specific event (bounded lifetime, cleared once the queued
event is delivered) rather than the subscriber reaching back through
`source_id` to fetch it.

### `class event_manager : public bison::dynamic` (`src/events/event_manager.hpp/.cpp`)

Session-scoped singleton, empty-fields prototype (like `asset_manager`/
`scene_manager`), registered `"__GenieEventManager"`.

- `void send(bison::key_t channel, bison::key_t source_id, dynamic_ptr params)`
  — enqueues the event onto a pending queue
  (`bison::synchronized<std::vector<event>>`) and returns immediately;
  **never blocks and never invokes a handler on the calling thread.** Safe
  to call from any thread — e.g. `asset_manager`'s background loader thread
  (§4) publishing an `"asset_loaded"` event when an asset's `state` flips, or
  `render_viewport` publishing `"scene_will_render"` from the render thread
  right before it starts drawing.
- `subscription_id subscribe(bison::key_t channel, event_handler handler)`
  — receives every event sent to `channel`, regardless of `source_id`.
- `subscription_id subscribe(bison::key_t channel, bison::key_t source_id, event_handler handler)`
  — receives only events on `channel` whose `source_id` equals this one
  (plain value equality on `bison::key_t`, never object identity).
- `void unsubscribe(subscription_id id)` — no-op if already unsubscribed;
  must be safe to call twice (see "Lifetime" below).
- `void dispatch(const channel_set& channels = {})` — `channel_set` is
  `std::unordered_set<bison::key_t, bison::key_t, bison::key_t>`, matching
  the `Hash`/`KeyEqual` functor pair `asset_manager`'s per-class collections
  already use `key_t` for (§4) -- `bison::key_t` has no `operator<`, so a
  plain `std::set<bison::key_t>` will not compile. Under the
  pending queue's lock, **partitions** it in place into events whose
  `channel` is in `channels` (or, when `channels` is empty, every event) and
  everything else; the matched subset is taken out for delivery and the
  remainder is left in the queue exactly as before, unaffected. Handler
  invocation then happens **outside the lock**, so a handler is free to call
  `send()`/`subscribe()`/`unsubscribe()` without deadlocking on the same
  mutex. For each matched event, invokes every subscriber on that channel
  whose source filter is null or matches, **synchronously, on the calling
  thread** — there is no dispatch thread of its own, matching "events are
  dispatched from the thread that calls `dispatch()`" exactly. Never called
  implicitly by `send()`.

  The `channels` filter is what lets one frame have several distinct
  dispatch *points* instead of one dump-everything call: e.g. genie's frame
  tick calls `dispatch({"scene_will_render"_key})` right before
  `render_viewport` draws, `dispatch({"scene_rendered"_key})` right after,
  and a (future) physics step calls `dispatch({"before_physics"_key})` ahead
  of integrating — each call only drains and delivers *its own* channel(s);
  events on any other channel already queued (or sent explicitly during
  another dispatch's handlers) simply wait in the pending queue until a
  matching `dispatch()` call comes along, whichever frame that ends up
  being. Calling `dispatch()` with no argument (or an empty set) drains and
  delivers everything at once, for callers that don't need per-channel
  ordering.

Subscriber storage is a second, independent lock: `bison::synchronized<
std::unordered_map<bison::hash_t, std::vector<subscriber>>>` keyed by
channel id, `struct subscriber { subscription_id id; std::optional<bison::key_t>
source_filter; event_handler handler; };` (`source_filter == std::nullopt`
means "whole channel" — `std::optional` rather than a sentinel `key_t` value,
since every `bison::key_t` value, including a default-constructed one, is a
legitimate id some publisher might actually use). Kept separate from the
pending-event queue's lock so subscribing/unsubscribing never blocks a
concurrent `send()`, and vice versa.

**Who calls `dispatch()`.** Not automatic. genie's per-session frame tick
(wherever the render loop walks that session's `Viewport`s, §7/§12) calls
`dispatch({"scene_will_render"_key})` before `render_viewport` draws and
`dispatch({"scene_rendered"_key})` right after (see the `channels` filter
above) — so a `"scene_will_render"` event sent earlier that frame, or queued
from a background thread since the previous frame, is delivered before
drawing starts, without also draining unrelated channels at that point. A
handler that calls `send()` from inside `dispatch()` only sees its own event
delivered on a *later* `dispatch()` call (the matched batch it's running
inside of has already been taken out of the queue), keeping one `dispatch()`
call's work bounded instead of looping until the queue is empty.

**Not exposed over RMI.** `event_handler` is a `std::function`; neither it
nor a live C++ subscription can cross the wire. `event_manager` is a pure
server-side C++ service, in the same sense `asset_manager::load()`'s optional
`on_complete` callback (§4) is C++-only even though `asset_manager` itself
also exposes RMI methods. A future iteration could add an RMI-facing "forward
this channel's events to my client" method if a concrete use case needs it;
out of scope here.

**Lifetime.** A subscriber's `handler` closure will often capture `this` of
the subscribing object (e.g. a `component` subscribing to
`"scene_will_render"` from its constructor). Subscribers **must** call
`unsubscribe()` in their destructor — `event_manager` has no way to know a
captured `this` has been destroyed, and invoking a dangling handler is a
use-after-free. This is why `asset_manager`'s `on_complete` (§4) is a
one-shot callback tied to a single `load()` call rather than a persistent
subscription: a persistent subscription needs an explicit unregister step,
which a one-shot callback avoids entirely.

### Example

```cpp
// Publisher (e.g. render_viewport), once per frame, before drawing.
// scene_id is the scene's own stable id (e.g. its "name" field hashed to a
// key), not a pointer to the scene object.
s.event_manager->send("scene_will_render"_key, scene_id, scene_dp);

// Subscriber interested in every scene's render:
auto sub = s.event_manager->subscribe(
    "scene_will_render"_key,
    [](const event& e) { /* ... */ });

// Subscriber interested in one specific scene only, identified by id:
auto sub2 = s.event_manager->subscribe(
    "scene_will_render"_key, scene_id,
    [](const event& e) { /* ... */ });

// Frame tick: dispatch only the render-related channels at each point,
// leaving e.g. "before_physics" events queued for the physics step.
s.event_manager->dispatch({"scene_will_render"_key});
// ... render_viewport draws ...
s.event_manager->dispatch({"scene_rendered"_key});
```

`register_engine_classes()` (§2) registers `event_manager` alongside
`asset_manager`/`scene_manager`; `genie::context::on_create_object`
special-cases its class key the same way.

---

## 12. Deferred rendering pipeline

Originally SDL3-only (§12.1-§12.9); §12.10 adds a second backend,
`web_deferred_renderer`, bringing deferred rendering to `--renderer
web_deferred` (and, by extension, to the automation module -- see that
subsection).

### 12.1 Motivation & scope

§7's forward path draws each visible mesh cell as one alpha-blended
textured quad via `ImDrawList::AddImageQuad`, into an offscreen target from
`imgui_renderer::begin_render_target()`. That primitive — and the
`sdl3_renderer` backend behind it — is built entirely on SDL3's classic,
fixed-function `SDL_Renderer` 2D API: one render target at a time, no
programmable shader stage, no multi-render-target (MRT) output, no depth
test. It cannot express two things this iteration adds:

- **Dynamic per-scene lighting** (`light_component`s combining with a
  material's albedo/normal), which needs a shader actually computing
  `N·L` per pixel — `AddImageQuad`'s per-vertex tint is a flat multiply,
  not a lighting model.
- **Real per-pixel depth-based overlap resolution** — two quads that
  overlap in world XY (e.g. a character partly behind a tree) should
  interleave correctly based on depth, not simply draw in scene-traversal
  order. `SDL_Renderer` has no depth buffer/depth test at all.

Both need a real GPU shader pipeline with a depth-stencil target and
multiple simultaneous color outputs — i.e., an actual deferred-shading
G-buffer (albedo, normal, depth) plus a lighting pass combining them. SDL3
does have an API for this — `SDL_GPU`, its newer explicit graphics API
(`SDL_GPUDevice`, `SDL_GPUShader`, MRT color attachments, a real
depth-stencil target) — but nothing in wish exposes it.

**Scope for this iteration**: SDL3 only, via a brand-new backend
(`sdl3_gpu_renderer`, §12.5) built on `SDL_GPU`. The existing
`sdl3_renderer` (forward, `SDL_Renderer`-based) is untouched and remains
the default — deferred rendering is opt-in per `Viewport` (§12.3) and per
process (`--renderer sdl3_gpu` instead of `--renderer sdl3`). wish's own
`web_renderer` (forward rendering only) is likewise untouched and remains
the default `--renderer web` backend; §12.4's `deferred_capable_renderer`
interface was deliberately kept generic enough that a second backend could
implement it later with no change to genie's own render code — §12.10
does exactly that: `web_deferred_renderer`, a WebGL2-MRT-based backend
(not WebGPU, as this section originally speculated — see §12.10 for why).

*(Historical note, superseded by §1's renderer consolidation policy: once
both `sdl3_gpu_renderer` and `web_deferred_renderer` existed and stabilized,
they were promoted to genie's default/main renderers and wish's
`sdl3_renderer`/`web_renderer` demoted to compatibility-only — see §1 and
§12.10's closing note for the current policy and defaults.)*

**Non-goals**: shadows, physically-based shading, multi-pass post effects
(bloom, SSAO, ...), a per-material shader-variant system (`material_asset`'s
`"shader"` field stays an inert placeholder — every material still goes
through one fixed pair of geometry/lighting shaders), and a real world-space
near/far depth normalization (§12.8 has the concrete gap this leaves).

### 12.2 Scene-graph additions

- **`light_component`** (`src/scene/light_component.hpp/.cpp`) — see §5 for
  the field list. World position/direction come from the owning `object`'s
  pose, not stored redundantly — the same "derive, don't duplicate"
  principle §5's `object::world_transform()` already establishes for every
  other component. Lights are **not** inserted into `layer`'s
  `quad_tree<mesh_cell_ref>` (that index is mesh-cell-shaped, and a light
  has no mesh) and have no spatial index of their own: the lighting pass
  (§12.6) walks every light in the scene's visible layers each frame via
  the new `layer::for_each_descendant()` (below). A deliberate v1 scope
  limit — the same "reusable but not yet needed" posture §7.2 already
  takes toward `layer` someday holding a second `quad_tree` for collision.
- **`material_asset::"image"`** (§18.3) — a single atlas-image reference
  resolving to up to three textures (albedo/normal/depth), resolved by the
  geometry pass (§12.6). A material whose image (or atlas) has no
  normal/depth channel gets a shared flat-normal/zero-depth-offset
  placeholder (`deferred_capable_renderer::create_solid_texture()`, §12.4)
  instead of a shader branch, so the fragment shader always samples three
  textures unconditionally.
- **`pose_component::depth`** (§5) — the geometry pass's base depth for an
  object's quad. No dedicated setter (see §5's rationale).
- **`layer::for_each_descendant()`** (new) — visits every object in a
  layer's subtree regardless of whether it carries a mesh cell, mirroring
  `insert_subtree()`/`mark_subtree_dirty()`'s recursion shape but kept as
  its own method rather than a shared refactor of those (existing, tested
  code) — needed because `light_component` objects have no mesh cell to
  hang a quad-tree entry off of.

### 12.3 Viewport `render_mode` and the dispatch split

`Viewport` gained `"render_mode"` (§6). `render_viewport()` — the one
function actually registered in the `render_fn_map` (`{"Viewport"_key.id,
render_viewport}}`, unchanged since §6) — is now a thin dispatcher:

```cpp
void render_viewport(imgui_renderer& r, const ui_element& node, const context& s) {
  auto mode = node.get_as<key_t>("render_mode"_key, "Forward"_key);
  if (mode.id == "Deferred"_key.id) {
    render_viewport_deferred(r, node, s);
    return;
  }
  render_viewport_forward(r, node, s);
}
```

`render_viewport_forward()` is §7's function, renamed verbatim — no logic
changes, confirmed by the existing `test_genie_ui_renderer.cpp` suite
passing unmodified against it. `render_viewport_deferred()` is new (§12.6).
Both are declared in `genie_ui_renderer.hpp` (not just reachable through
the dispatcher) so tests can call either directly without depending on a
`Viewport` node's field.

### 12.4 `deferred_capable_renderer` — a genie-owned interface, not a wish change

The obvious design would add generic GPU-pass primitives to wish's
`imgui_renderer` (mirroring how `begin_render_target()`/`flush_draw_list()`
were added there in §7.1) and build `sdl3_gpu_renderer` inside the wish
submodule. That turned out to be unnecessary: direct inspection of wish's
actual source shows `wish::renderer` (`src/server/renderer.hpp`) is already
a genuinely abstract, fully public-virtual base — `imgui_renderer` is one
concrete implementation of it, `sdl3_renderer`/`web_renderer` are ordinary
subclasses with zero special-casing anywhere in `wish::server`/
`wish::standalone` (both accept a plain `std::unique_ptr<renderer>`), the
`imgui_renderer` constructor does no SDL-specific work at all (every
backend's own `setup()` does that), SDL3 is linked `PUBLIC` in wish's CMake
(so genie already gets it transitively), and wish's vendored ImGui
submodule already ships `imgui_impl_sdlgpu3.h/.cpp` — just never compiled
by wish, since no wish-level backend needs it. wish's own README documents
implementing `wish::renderer`'s interface as the intended way to add a new
backend.

**Conclusion: the whole deferred backend is 100% genie-side code.** No
changes to `extern/wish` were needed, and there is no separate wish-review/
submodule-bump cycle for this feature (contrast with §9's bison change,
which *did* need one).

`src/render/deferred_renderer.hpp` defines a small, pure-abstract,
genie-owned interface:

```cpp
using gpu_target_group = void*;   // opaque: a bound set of color+depth attachments
using gpu_pipeline_id  = void*;   // opaque: a compiled graphics pipeline

struct gpu_vertex_attr { enum class format { float2, float3, float4 } fmt; uint32_t offset; };
struct gpu_shader_desc {
  enum class shader_stage { vertex, fragment } stage;
  std::vector<uint8_t> bytecode;      // SPIR-V, for sdl3_gpu_renderer (§12.7)
  std::string entry_point = "main";
  uint32_t sampler_count = 0;
  uint32_t uniform_buffer_size = 0;
};
struct gpu_pipeline_desc {
  gpu_shader_desc vertex_shader, fragment_shader;
  std::vector<gpu_vertex_attr> vertex_layout;
  uint32_t vertex_stride = 0;
  int color_target_count = 1;
  bool depth_test = false, depth_write = false;
};
struct gpu_pass_desc { int width, height, color_count = 1; bool depth_stencil = false; };

class deferred_capable_renderer {
 public:
  virtual ~deferred_capable_renderer() = default;
  virtual gpu_target_group begin_gpu_pass(const gpu_pass_desc&) = 0;
  virtual void end_gpu_pass() = 0;
  virtual gpu_pipeline_id create_gpu_pipeline(const gpu_pipeline_desc&) = 0;
  virtual void draw_gpu(gpu_pipeline_id, const void* vertex_data, int vertex_count,
      const uint16_t* indices, int index_count, const std::vector<ImTextureID>& textures,
      const void* uniform_data = nullptr, size_t uniform_bytes = 0) = 0;
  virtual ImTextureID gpu_target_texture(gpu_target_group, int color_index) = 0;
  virtual ImTextureID create_solid_texture(uint8_t r, uint8_t g, uint8_t b, uint8_t a) = 0;
};
```

This mirrors the wish/genie split in spirit even though it's not a wish
class: it knows nothing about "albedo," "normal," or "light" — only "N
color attachments," "a compiled pipeline for these bytes/layout," "draw
this vertex data." All scene-specific meaning lives in
`render_viewport_deferred()` (§12.6). `render_viewport_deferred()`
`dynamic_cast`s the `wish::imgui_renderer&` it's handed to this interface;
a null result (the active renderer doesn't implement it) is the same
safe-no-op §7's forward path already has for a headless renderer, per §6.
This is genie's own extension seam for a future web/WebGPU deferred
backend — that backend would implement this same interface alongside
`wish::web_renderer`, with no change to this file.

### 12.5 `sdl3_gpu_renderer` (`src/render/sdl3_gpu_renderer.hpp/.cpp`)

`class sdl3_gpu_renderer : public wish::imgui_renderer, public
deferred_capable_renderer` — a fully generic `wish::renderer` (constructible
and handed to `wish::standalone`/`wish::server` exactly like
`wish::sdl3_renderer`) that additionally implements the five GPU-pass
primitives above. Implements the base `renderer`/`imgui_renderer` contract
precisely (this needed real-build verification to get right — the
constructor-time-authored version had several mismatches against the
actual base signatures, since it was written before `extern/wish`'s
submodules were available; see §12.8's "what a real build caught"):

- `setup()`/`teardown()`: `SDL_Init`, `SDL_CreateWindow`,
  `SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, ...)`,
  `SDL_ClaimWindowForGPUDevice`, a default linear-filtering
  `SDL_GPUSampler`, `ImGui::CreateContext()`, `ImGui_ImplSDL3_InitForSDLGPU()`,
  `ImGui_ImplSDLGPU3_Init()`.
- `bool should_quit() const` / `bool poll_events()`: track a `quit_` atomic
  flag set on `SDL_EVENT_QUIT`, same shape as `sdl3_renderer`'s.
- `begin_frame()`: acquires the frame's `SDL_GPUCommandBuffer`, then
  forwards to `imgui_renderer::begin_frame()` for `ImGui::NewFrame()` —
  matching `sdl3_renderer::begin_frame()`'s own "backend-specific
  new-frame calls, then delegate to the base" pattern.
- `end_frame()`: `ImGui::Render()`, `SDL_WaitAndAcquireGPUSwapchainTexture()`
  (note: returns `bool`, writes the acquired texture through an
  `SDL_GPUTexture**` out-parameter — not a direct return value),
  `ImGui_ImplSDLGPU3_PrepareDrawData()`/`RenderDrawData()` into one
  `SDL_GPURenderPass` targeting the swapchain texture, then submits the
  command buffer once.
- `get_or_load_texture()`: stb_image decode + `SDL_GPU` texture upload via
  a transfer buffer (a different `ImTextureID` handle shape than
  `sdl3_renderer`'s `SDL_Texture*`).
- `get_or_load_font()` (added for §7.6's text overlay): unlike
  `sdl3_renderer::get_or_load_font()`, needs **no** `Clear()`/`Build()`/
  device-object-recreate cycle. The vendored `imgui_impl_sdlgpu3` backend
  already implements ImGui's dynamic-texture model —
  `ImGui_ImplSDLGPU3_Init()` sets `ImGuiBackendFlags_RendererHasTextures`
  itself, and the older `ImGui_ImplSDLGPU3_CreateFontsTexture()`/
  `DestroyFontsTexture()` functions were removed when that support was
  added — so `io.Fonts->AddFontFromFileTTF()` is valid to call directly at
  any time, and the new font atlas texture is uploaded automatically the
  next time `end_frame()`'s existing `ImGui_ImplSDLGPU3_PrepareDrawData()`
  call walks `ImDrawData::Textures`; no extra call needed anywhere in this
  class. Still returns `nullptr` on the call that adds the font, matching
  every other backend's "ready next frame" contract.
- `begin_render_target()`/`end_render_target()`/`flush_draw_list()` (the
  old forward-only virtuals): left at `imgui_renderer`'s base no-op —
  not required for deferred rendering; only needed if a `Forward`-mode
  `Viewport` is ever pointed at this backend.
- The five `deferred_capable_renderer` methods: implemented against
  `SDL_CreateGPUShader`/`SDL_CreateGPUGraphicsPipeline`/
  `SDL_BeginGPURenderPass` (N `SDL_GPUColorTargetInfo` + an
  `SDL_GPUDepthStencilTargetInfo`)/`SDL_DrawGPUIndexedPrimitives`, with
  `create_gpu_pipeline()`/`begin_gpu_pass()` each keyed by an FNV-1a
  content hash (of the shader bytecode + vertex layout, and of the pass
  shape, respectively) so repeated per-frame calls reuse cached
  `SDL_GPUGraphicsPipeline*`/render-target textures instead of recreating
  them. G-buffer color targets use `SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM`;
  the depth-stencil target uses `SDL_GPU_TEXTUREFORMAT_D32_FLOAT`.

**Build wiring** (`src/CMakeLists.txt`, gated behind
`GENIE_ENABLE_SDL3_GPU`, default `ON` -- §1): compiles
`src/render/sdl3_gpu_renderer.cpp` plus wish's vendored-but-normally-unbuilt
`imgui_impl_sdlgpu3.cpp` directly from `extern/wish/extern/imgui/backends/`
(its header is already reachable via `imgui_core`'s existing `PUBLIC`
`backends/` include dir, transitively public through `wish_server` — only
the `.cpp` needed adding as a source). `app/main.cpp`'s `make_renderer()`
gains a `--renderer sdl3_gpu` branch constructing `genie::sdl3_gpu_renderer`
directly (no `render_fn_map` change — `{"Viewport"_key.id,
render_viewport}}` is identical across all three backends, since
`render_viewport()` is the one dispatcher reading `render_mode` at draw
time, §12.3).

### 12.6 genie's deferred passes (`render_viewport_deferred()`, `genie_ui_renderer.cpp`)

Shares §7's early-out checks (width/height, scene lookup) and the same
`resolve_texture()`/`layer::query()`/`mesh_component::local_cell_rect()`/
`material_component::resolved_material()` helpers the forward path uses —
only the draw step differs.

**Geometry pass**: `begin_gpu_pass({width, height, color_count=3,
depth_stencil=true})` — three color attachments (albedo, normal,
depth-as-color) plus a real depth-stencil target. For each visible mesh
cell (same `layer::query(camera_rect)` traversal as §7.4): resolves the
material's atlas image (§18.3, falling back to a shared flat-normal/zero-
depth placeholder via `create_solid_texture()` for a channel the image
doesn't have), reads `pose_component::"depth"` as the quad's base depth,
builds 4 `{clip_x, clip_y, u, v, base_depth}` vertices (world → screen, the
same math `render_viewport_forward`'s `to_screen()` lambda uses, then
screen → clip-space NDC, with `u`/`v` lerped within the resolved image's
atlas sub-rect), and appends them into a batch grouped by GPU state instead
of issuing `draw_gpu()` per cell — §18.5 covers the batching itself. The
geometry fragment shader (§12.7) writes albedo·tint / normal / `base_depth +
depth_offset` to the three color targets *and* that same summed value as
the real fragment depth output (`gl_FragDepth`) — this is the mechanism
that makes two overlapping quads interleave by actual depth instead of
draw order (subject to §12.8's normalization caveat).

**Lighting pass**: `begin_gpu_pass({width, height, color_count=1,
depth_stencil=false})`. Lights are collected via
`for_each_layer_ordered()` + the new `layer::for_each_descendant()`,
picking out objects with a `LightComponent`; each light's world position
comes from `object::world_transform()`, and a directional light's
direction from applying that same transform to `{0, -1}`
(`transform2d::apply_vector()`). Packed into a capped array (16 — same
"don't build for hypothetical scale" reasoning as `light_component`'s own
lack of a spatial index) inside a uniform struct also carrying the
camera's position/zoom/viewport size (so the lighting fragment shader can
reconstruct each pixel's world XY from screen UV — the inverse of the
geometry pass's world→screen mapping). A full-screen quad
(`draw_gpu()` with 4 hardcoded clip-space vertices) samples the geometry
pass's three G-buffer textures (`gpu_target_texture(gbuffer, 0/1/2)`) plus
this uniform buffer; the fragment shader (§12.7) sums each light's
`N·L`-weighted, range-attenuated contribution.

**Composite**: identical tail to the forward path —
`ImGui::ImageWithBg(lit_tex, ..., tint_col=(gamma,gamma,gamma,1))`, reusing
the existing gamma post-process unchanged. `"scene_will_render"` dispatches
before the geometry pass; `"scene_rendered"` dispatches after *both* passes
complete (not just geometry) — for a two-pass pipeline, "rendered" should
mean fully lit, not just geometry-drawn.

### 12.7 Shaders (`src/imgui/shaders/*.glsl`, `cmake/CompileShader.cmake`)

Four GLSL sources, `#version 450`: `geometry.vert/frag.glsl` (the geometry
pass above) and `lighting.vert/frag.glsl` (the lighting pass above).
Compiled to SPIR-V at build time via `glslc` (Ubuntu/Debian: `apt-get
install glslc`, part of the `shaderc` package — confirmed available and
sufficient; no Vulkan SDK install needed) and embedded as C++ byte arrays
via `cmake/bin2header.cmake` (a standalone `cmake -P` script using
`file(READ ... HEX)` + a regex substitution, run as a build-time custom
command since the `.spv` input doesn't exist at configure time).
`genie_shaders.hpp/.cpp` wraps the generated headers as
`std::vector<uint8_t>` accessors so `genie_ui_renderer.cpp` never
references the generated headers' build-directory paths directly.

**A real naming bug this caught**: `get_filename_component(... NAME_WE)`
strips the *longest* extension, so `geometry.vert.glsl` and
`geometry.frag.glsl` both collapsed to the intermediate name `geometry`,
colliding on the same `.spv` output path (and likewise for the lighting
pair) — `cmake/CompileShader.cmake`'s intermediate filenames now fold in
the shader stage to stay unique.

### 12.8 Open items

- **No world-space near/far depth normalization.** The geometry fragment
  shader writes `pose_component::depth + depth-channel offset` directly to
  `gl_FragDepth`, with no remapping step. SDL_GPU's Vulkan backend clamps
  an out-of-`[0,1]` depth output before the depth test runs — a value that
  clamps to `1.0` (the depth-stencil target's clear value) fails a strict
  `LESS` comparison against that same `1.0` and is silently discarded (this
  was hit and diagnosed during manual verification, §12.9). Every
  `pose_component::depth` feeding this pipeline must currently stay within
  roughly `[0, 1]` minus the depth channel's own maximum sampled offset.
  A real fix would normalize world/scene depth into `[0,1]` via a
  configured near/far range (e.g. a per-`Viewport` or per-scene setting)
  before the fragment shader's final write — not implemented yet.
- **A flat surface's default normal effectively faces "away from the
  camera" given the depth convention above.** The placeholder normal
  `(0,0,1)` combines with "smaller depth = closer to camera" such that a
  light needs a *larger* depth value than the surfaces it illuminates to
  get a positive `N·L` at all (a light "level with" a flat, unlit surface
  in the depth axis gets exactly `N·L ≈ 0`). This is mathematically
  consistent with treating depth as a real spatial axis (which is what
  makes real depth-varying relief via the depth channel meaningful) but is a
  non-obvious authoring constraint for scene builders — worth revisiting
  if it proves confusing in practice, but not changed here since it's a
  legitimate consequence of §12.6's design, not a bug.
- **Uniform buffer alignment.** `gpu_light_uniform`/`gpu_lighting_uniforms`
  (`genie_ui_renderer.cpp`) are hand-packed into 16-byte groups to match
  `lighting.frag.glsl`'s `std140` uniform block layout by construction
  (verified via `static_assert(sizeof(gpu_light_uniform) == 64, ...)` and
  the shaders' matching field comments) — this held up under the real
  build in §12.9, but there's no automated cross-check between the two
  independently-maintained layouts; keep them in sync by hand if either
  changes.
- **CI/build-machine GPU availability.** `sdl3_gpu_renderer` needs a real
  Vulkan device (or a software one — `mesa-vulkan-drivers`/lavapipe worked
  fine for §12.9's manual verification) to actually run; most CI runners
  have neither by default. The mocked `test_genie_ui_renderer_deferred.cpp`
  suite (§12.9) is the always-run correctness net and needs neither a GPU
  nor even `sdl3_gpu_renderer` itself — only `GENIE_ENABLE_SDL3_GPU=ON`
  (i.e. `glslc`) to compile the deferred code path it exercises.
- **Batching** — done, see §18.5. Cells sharing a pipeline/texture-set/
  uniform state now accumulate into one shared vertex/index buffer and one
  `draw_gpu()` call per batch instead of per cell.
- **Web deferred backend** — done, see §12.10. As predicted here,
  `deferred_capable_renderer` (§12.4) needed no change: `web_deferred_renderer`
  implements the same five methods alongside `wish::web_renderer`. It turned
  out to need one small, additive extension to a *different* genie-owned
  struct (`gpu_shader_desc::glsl_es300_source`, §12.10) that this note didn't
  anticipate, and WebGL2 MRT instead of WebGPU (§12.10 explains why).
- **Text is never lit, and ignores `"gamma"`, under `Deferred` too** —
  §7.6's text overlay draws after this pipeline's lit-result composite, so
  it never goes through the lighting pass. Deliberate (§7.6 has the
  rationale) and identical to the forward path's own text handling, not a
  deferred-specific gap — listed here only because someone debugging
  "why doesn't my light affect this label" would otherwise look here first.

### 12.9 Verification

Unlike most of this document's sections, this one was verified against a
**real local build**, not just written and reviewed: `extern/wish`'s full
submodule tree was initialized (including working around one unrelated,
pre-existing bug — a stale `extern/asio` gitlink in the pinned `bison`
commit with no matching `.gitmodules` entry, genuinely unreferenced by any
bison source/CMake file, safely skipped), `glslc` and
`mesa-vulkan-drivers` (a software Vulkan/lavapipe implementation) were
installed, and:

- The full test suite (314 tests, including the new
  `test_genie_ui_renderer_deferred.cpp` mocked suite) passes with
  `GENIE_ENABLE_SDL3_GPU=ON`.
- `./build/app/genie --renderer sdl3_gpu`, run under Xvfb and screenshotted
  via ImageMagick, actually renders: the demo's classic 2x2 texture grid is
  visibly lit by the scene's point light, and a demo-only overlapping
  "Tree"/"Character" quad pair (added to `app/main.cpp` specifically to
  exercise this) renders as a smoothly-shaded, visibly domed surface —
  direct visual proof the per-pixel `normal_texture` and `depth_texture`
  are actually sampled and affect the output (a flat-quad overlap
  resolved only by draw order would show a hard rectangular edge, not a
  radial shading gradient).
- This real-build pass caught and fixed several bugs no amount of
  read-through review had: the `should_quit()`/`poll_events()` signature
  mismatches against `wish::renderer`'s actual contract (§12.5), the
  `SDL_WaitAndAcquireGPUSwapchainTexture()` return-value/out-parameter
  mismatch (§12.5), a missing `create_gpu_transfer_buffer_and_fill()`
  helper that was called but never implemented, the shader-filename
  collision (§12.7), and the depth-clamping issue (§12.8's first item) —
  underscoring why this section exists separately from the rest: a
  deferred GPU pipeline authored without a working build against the real
  headers is a plausible-looking sketch, not a verified design.

### 12.10 Web backend: `web_deferred_renderer` (WebGL2 MRT, not WebGPU)

**Motivation.** wish's web renderer — the backend the automation module
(`AutomationClient`, `wish/src/automation/DESIGN.md`) talks to — only ever
implements forward rendering (§12.1). A `Deferred`-mode `Viewport` driven or
screenshotted through automation therefore renders nothing: `dynamic_cast<
deferred_capable_renderer*>` on `wish::web_renderer` is always null, and
`render_viewport_deferred()`'s documented safe-no-op contract (§12.3/§12.4)
kicks in. This closes that gap with a second backend, `web_deferred_renderer`
(`src/render/web_deferred_renderer.hpp/.cpp`), selected via
`--renderer web_deferred`, so automation can exercise deferred `Viewport`s
the same way it already exercises forward ones.

**WebGL2 MRT instead of WebGPU.** §12.1 originally speculated a "future
WebGPU-based web backend." WebGL2 turned out to already have everything
needed — real multiple render targets (`gl.drawBuffers`) and a real
depth-stencil renderbuffer — `resources/embedded/web/client.js` simply never
exercises that path (it explicitly `gl.disable(gl.DEPTH_TEST)`s and only
ever binds one `COLOR_ATTACHMENT0`). Given a choice, WebGL2 was preferred
over WebGPU: it's the same API family the existing forward/ordinary-widget
path already depends on (no second browser GPU API to support side by side),
and it needs no verification that the target browser (the pre-installed
headless Chromium automation drives) actually exposes WebGPU with hardware
or software acceleration.

**Lives entirely in genie, mirroring `sdl3_gpu_renderer`'s precedent.**
`web_deferred_renderer` subclasses `wish::imgui_renderer` (not
`wish::web_renderer` — that class's frame/texture-streaming orchestration is
private to `web_renderer.cpp`, with no protected/virtual seam to extend) and
`deferred_capable_renderer`. It reuses two of wish's ordinary *public*
headers directly, unmodified: `web/civetweb_server.hpp` (generic HTTP/
WebSocket wrapper) for its own listener, and `web/draw_protocol.hpp` for
ordinary widget frame/texture streaming (so buttons, labels, etc. inside the
same session still render normally). No wish-level change was needed for
either — same conclusion §12.4 already reached for `sdl3_gpu_renderer`.

**New protocol extension, not a wish change.** Deferred G-buffer passes need
messages wish's `draw_protocol` has no concept of. `src/render/
web_gbuffer_protocol.hpp/.cpp` adds two, in a disjoint byte range (`0x30`+,
wish's own `web_msg_type` uses `0x01`-`0x22`) layered on the *same*
WebSocket connection: `GEOMETRY_DRAW` and `LIGHTING_DRAW`. Deliberately no
"begin pass" message — mirrors `draw_protocol`'s own existing "id + shape
carried on every message, lazily created/resized client-side" idiom already
established by `begin_render_target()`/`flush_draw_list()` (`FRAME`'s
`target_id`): each `GEOMETRY_DRAW`/`LIGHTING_DRAW` carries its target
group's id, width, and height; the browser (`resources/embedded/
web_deferred/client.js`) allocates or resizes that group's framebuffer on
first reference or a shape change, generalizing `renderToTarget()`'s
existing single-target FBO lazy-create to N color attachments (`gl.drawBuffers`)
plus an optional depth-stencil renderbuffer.

**No shader source ever crosses the wire.** Only two pipelines ever exist
(§12.1's "one fixed pair of geometry/lighting shaders" scope limit, shared
with `sdl3_gpu_renderer`), so `web_deferred_renderer::create_gpu_pipeline()`
does no real compilation — it just returns a stable id tagged `geometry` or
`lighting` (disambiguated by `desc.color_target_count`), and `draw_gpu()`
picks the matching wire message type. `client.js` hardcodes both GLSL ES 300
programs directly (mirroring how it already hardcodes the ordinary-widget
shader pair) rather than receiving them from the server.

**One small, additive interface extension.** `create_gpu_pipeline()`'s
`gpu_pipeline_desc`/`gpu_shader_desc` (`deferred_renderer.hpp`) previously
carried only `bytecode` (SPIR-V, for `sdl3_gpu_renderer`). It gained one new
field, `glsl_es300_source` — empty for `sdl3_gpu_renderer`, populated for
`web_deferred_renderer`. `genie_ui_renderer.cpp`'s `geometry_pipeline_desc()`/
`lighting_pipeline_desc()` now populate whichever field(s) the enabled
backend(s) need (each guarded by its own `#ifdef`), so **one** function still
serves every backend — `render_viewport_deferred()` itself needed zero
logic changes, only its compile guard widened from `GENIE_SDL3_GPU_ENABLED`
alone to `GENIE_SDL3_GPU_ENABLED || GENIE_WEB_DEFERRED_ENABLED`.

**Texture id spaces share one 32-bit namespace.** `gpu_target_texture()`
(exposing a G-buffer color attachment as an ordinary `ImTextureID`, so the
lighting pass — and the final `ImGui::ImageWithBg(lit_tex, ...)` composite,
an *ordinary* draw command, not a `GEOMETRY_DRAW`/`LIGHTING_DRAW`) can
sample it like any other texture — encodes `(group_id, color_index)` into a
synthetic id with the top bit set (`0x80000000 | (group_id << 8) |
color_index`), disambiguating it from an ordinary uploaded texture id
(always small, from `next_texture_id_`, which never remotely approaches
2^31). `client.js` registers each G-buffer color attachment into its
*ordinary* `textures` map under this same synthetic id at creation time, so
`_drawCmdLists()`'s existing `this.textures.get(cmd.textureId)` lookup
resolves it identically to any other texture, no special-casing needed —
the same "register the render target under the id an ordinary draw command
already samples it by" idea `renderToTarget()` already established for a
single offscreen target, generalized to N attachments.

**Deliberate scope cuts relative to `wish::web_renderer`** (this is a
debugging/automation-focused backend, not a production interactive one —
see `web_deferred_renderer.hpp`'s doc comment for the full rationale):
- No persistent browser resource cache (`TEX_CHECK`/`CACHE_RESPONSE`) — every
  texture is always fully (re)uploaded. Pure performance optimization, not
  correctness.
- No OS clipboard bridging — ImGui falls back to its own session-local
  clipboard.
- No ordinary (`begin_render_target`/`end_render_target`/`flush_draw_list`)
  offscreen-target support — left at `imgui_renderer`'s base no-op, mirroring
  `sdl3_gpu_renderer`'s identical choice ("only needed if a Forward-mode
  `Viewport` is ever pointed at this backend").

**Automation parity.** `web_deferred_renderer` carries the same
`#ifdef WISH_AUTOMATION_ENABLED`-gated hooks `wish::web_renderer` has —
`render_node()` capturing hit-test rects, `service_automation_queries()`
answering `QUERY_TREE`/pushing `LOG_EVENT` — reusing wish's public, pure
`automation::build_tree_snapshot()`/`hit_test_map` (`automation_query.hpp`)
unmodified. `AutomationClient.get_tree()`/`screenshot()`/`click()` work
against a `Deferred`-mode `Viewport` exactly as they already do against a
`Forward`-mode one.

**Build integration** mirrors `GENIE_ENABLE_SDL3_GPU` exactly: a new
`GENIE_ENABLE_WEB_DEFERRED` option (default `ON` -- §1 --, top-level
`CMakeLists.txt`, requires `WISH_ENABLE_WEB=ON`, which genie now seeds to
`ON` by default itself), a gated block in `src/CMakeLists.txt` adding
`render/web_gbuffer_protocol.*`, `render/web_deferred_renderer.*`,
`render/web_gbuffer_shaders.hpp` (inline GLSL ES 300 source constants —
`client.js` must be kept byte-identical to these by hand, no automated
cross-check, the same caveat §12.8 already notes for the SPIR-V/
`gpu_light_uniform` pairing), and three `cmake/bin2header.cmake`-embedded
headers for `resources/embedded/web_deferred/{index.html,client.js,style.css}`
(no `glslc`/shader-compile step needed here, unlike `GENIE_ENABLE_SDL3_GPU`
— the browser compiles GLSL ES 300 source text itself at runtime). A new
`--renderer web_deferred` branch in `app/main.cpp`'s `make_renderer()`, and
`build_demo_window()`'s `render_mode: Deferred` opt-in now also triggers for
`--renderer web_deferred`, not just `sdl3_gpu`.

**Tests:** `src/render/tests/test_web_gbuffer_protocol.cpp` (pure codec
round-trips, no networking) and `src/render/tests/test_web_deferred_renderer.cpp`
(lifecycle tests against a real `civetweb_server` listener, plus
`deferred_capable_renderer` interface tests — pass shape reuse, pipeline
kind disambiguation, texture id encoding — against a manually-created ImGui
context with no live server). Deliberately not covered by a raw-socket unit
test (unlike wish's own `tests/test_web_renderer.cpp`, which duplicates a
minimal WS handshake/frame helper for exactly this): actually receiving and
decoding a `GEOMETRY_DRAW`/`LIGHTING_DRAW` client-side is instead covered by
the manual `--renderer web_deferred` + `AutomationClient` verification pass
below, matching §12.9's own "a real build/run is the actual verification"
philosophy for the parts a mock can't reach.

#### 12.10.1 Verification

Like §12.9, this was verified against a real local build, not just written
and reviewed:

- `cmake -DGENIE_ENABLE_WEB_DEFERRED=ON -DWISH_ENABLE_AUTOMATION=ON
  -DWISH_ENABLE_SDL3=OFF` (SDL3 skipped here only because this environment
  lacked its X11/xcursor system dependency — unrelated to this backend)
  configures and builds cleanly. The real build caught two bugs no
  read-through review had: `web_deferred_renderer.hpp` used
  `bdg::wish::web_input_event`/`web_resize_event` without including
  `web/draw_protocol.hpp` (only `civetweb_server.hpp`, which doesn't declare
  them), and `draw_gpu()`'s texture-id narrowing used
  `reinterpret_cast<uintptr_t>(ImTextureID)` — ill-formed, since this
  vendored ImGui's `ImTextureID` is already a 64-bit integer (`ImU64`), not
  a pointer type; fixed to a plain `static_cast<uint32_t>`.
- The full test suite passes, including the 16 new tests here (9 in
  `test_web_gbuffer_protocol.cpp`, 7 in `test_web_deferred_renderer.cpp`);
  4 unrelated, pre-existing tests (`SceneSerializationTest`,
  `asset_manager_fixture`) fail only under `ctest -j4`'s parallel ordering
  and pass individually — a pre-existing test-isolation issue, not a
  regression from this work.
- `./build/app/genie --renderer web_deferred`, driven by
  `wish.automation.AutomationClient` (Playwright/headless Chromium, the
  `--use-gl=angle --use-angle=swiftshader` software-rasterizer flags
  `AutomationClient.launch()` already passes for exactly this reason) against
  the same demo scene §12.9 used:
  - `get_tree()` returns all 63 ordinary widgets (Hierarchy/Inspector/
    TransformToolbar/AssetWindow forms), and `click()` on a real button
    (`AssetWindow`'s Refresh) round-trips a real DOM mouse event through
    `web_deferred_renderer`'s `draw_protocol`-based input path exactly like
    `wish::web_renderer` — confirming the ordinary-widget half of this class
    (ImGui dispatch, texture streaming, input, automation hit-testing) works
    end-to-end, not just compiles.
  - A `screenshot()` of the deferred `Viewport` shows real per-pixel lit
    output, not a blank canvas or flat forward-mode textures: the demo's 2x2
    texture grid renders visibly dim and warm-tinted (matching the scene's
    warm point light color, `(1.0, 0.85, 0.6)`) rather than at flat full
    brightness — direct visual evidence the G-buffer geometry pass and
    lighting pass are both actually executing in the browser's WebGL2
    context and producing real shading, the same category of evidence
    §12.9's SDL3 screenshot gave for its backend.
  - One known gap surfaced by this pass: `__genie_demo_window` (the
    `Window`/`Viewport` pair `app/main.cpp`'s `build_demo_window()` inserts
    directly into `s.top_level_objects`, bypassing the normal `wish::form`/
    RMI instantiation path every other demo window goes through) never gets
    a `__wish_id` assigned, so it — unlike the Hierarchy/Inspector/
    TransformToolbar/AssetWindow forms — never appears in `get_tree()` at
    all, under either `--renderer web` or `--renderer web_deferred`. This is
    a pre-existing property of how `app/main.cpp`'s demo scaffolds its main
    window, not something introduced by this backend; the screenshot above
    is how its content was verified instead.

**Renderer consolidation (closing note).** With this backend verified
alongside `sdl3_gpu_renderer`, genie now has one main renderer per platform
family (SDL3, web) that is entirely genie's own code, rather than depending
on wish's forward-only `sdl3_renderer`/`web_renderer` for either. Per §1's
renderer consolidation policy, `sdl3_gpu_renderer` and `web_deferred_renderer`
became genie's default/main renderers (`GENIE_ENABLE_SDL3_GPU`/
`GENIE_ENABLE_WEB_DEFERRED` flipped `ON`, `--renderer` defaults to
`sdl3_gpu`), and wish's two renderers were demoted to compatibility-only,
still selectable but no longer a testing requirement for new scene-graph
features. This is what the consolidation was for: one render-mode
(`Deferred`) and two backends (SDL3, web) to keep in parity, not two
render-modes across four backends.

---

## 13. Audio (`src/audio/`, plus `sound_asset`/`audio_source`/`audio_listener`)

### 13.1 Scope and library choice

genie's audio is built on [miniaudio](https://github.com/mackron/miniaudio)
(`extern/miniaudio`, genie's own submodule — genie has no other third-party
dependency of its own; it otherwise only reuses wish's targets, e.g.
`stb_image`), a single-header, public-domain/MIT-0 C library. Unlike
`stb_image`, miniaudio ships a real upstream `CMakeLists.txt` (the same
integration shape wish uses for `sdl3`/`civetweb`), so it is vendored via
`add_subdirectory(extern/miniaudio)` in the root `CMakeLists.txt` — not a
hand-rolled header-only `INTERFACE` target — which also picks up that
build's own Linux `pthread`/`m`/`dl` linking for free; `ole32`/`user32`/
`winmm` are linked explicitly for native Windows (`src/CMakeLists.txt`,
unverified against a real MSVC/MSYS2 build — flagged in §13.7). Its
high-level `ma_engine`/`ma_sound` API supplies everything this iteration
needs directly: 3D spatialization (position, direction, attenuation model,
distance range), a mixing graph with bus-style `ma_sound_group`s, built-in
WAV/MP3/FLAC decoding (no extra codec dependency), and time-based volume
fades (`ma_sound_set_fade_in_milliseconds`) applied continuously by
miniaudio's own internal mixing thread — genie's own code never manually
interpolates a fade.

**Scope for this iteration**: the `sdl3`/`sdl3_gpu` renderer backends only.
`--renderer web` is an explicit non-goal (mirroring how this root DESIGN.md
originally listed "Audio" itself as an Iteration-1 non-goal, §1) —
`audio_manager` is constructed identically regardless of renderer, but is
never wired to a browser client's own speakers; see 13.5's device-less
degradation, which happens to also cover this case with no renderer-specific
code at all.

### 13.2 `sound_asset` (`src/assets/sound_asset.hpp/.cpp`)

Follows `texture_asset`'s exact two-phase load shape (§4): a `"path"`
field, and a background-thread `load_contents()` that does a **cheap
magic-bytes validation only** (`"RIFF"`/`"WAVE"`, an MP3 frame-sync/`"ID3"`
tag, or `"fLaC"`) — not a real miniaudio decode, for the same reason
`font_asset::load_contents()` only checks SFNT signatures rather than a full
parse: the real, expensive resource (an actual `ma_sound`) is created later,
lazily, by whichever thread actually plays it (`audio_manager`'s tick),
never on `asset_manager`'s background worker. Deliberately **no**
`is_music`/default-volume fields: whether a given `sound_asset` is played
spatially (`audio_source`) or as background music (`audio_manager::
play_music()`) is determined purely by which API plays it, not an
asset-level property — the same sound can be used either way.

### 13.3 `audio_source` (`src/scene/audio_source.hpp/.cpp`)

References a `sound_asset` by name (`"sound_name"`, resolved/cached via
`resolved_sound(asset_manager&)` — line-for-line `material_component::
resolved_material()`'s pattern, never a `dynamic_ptr`, per §5's
asset-reference rule). Fields: `volume`, `loop`, `autoplay`,
`attenuation_model` (`"None"`/`"Inverse"`/`"Linear"`/`"Exponential"`,
mapping to `ma_attenuation_model`), `min_distance`/`max_distance`. No
position/orientation fields -- world position comes from the owning
`object`'s `world_transform()`, the same rule every other component follows
(§5).

**Holds zero engine state.** Playback is driven entirely through two
fields, `"play_state"` (`stopped`/`playing`/`paused`) and
`"play_request_id"` (a monotonic counter bumped by every `play()` call),
written only by this component's own `play()`/`pause()`/`stop()` RMI
methods (mirroring `pose_component`'s `set_position`/`set_rotation`/
`set_scale`, §7.3) or by `audio_manager`'s tick itself when a non-looping
sound naturally finishes. `audio_manager` -- not the component -- owns the
map from a scene object to its live `ma_sound`, keyed by the owning
`object`'s stable `"id"` field (§5): a live `ma_sound` is mutable,
time-varying, per-session runtime state, not a re-derivable cache like
`resolved_material_`, so it cannot safely live as a component member the
way that pattern works for read-only asset lookups -- storing it on the
manager instead means cloning an object never has to think about engine
state at all (the clone simply isn't in the manager's map until it's first
ticked and, if `play_state` says so, played fresh).

### 13.4 `audio_listener` (`src/scene/audio_listener.hpp/.cpp`)

Near-empty: one field, `"master_volume"`, applied to the "spatial"
`ma_sound_group` (13.5) so it scales every `audio_source`-driven sound at
once without affecting the independent music/crossfade bus. Like
`light_component`'s direction, "forward" (needed for stereo panning) is
derived, not stored: the owning object's `world_transform()` applied to the
canonical local vector `{0, -1}` (`audio_listener::forward()`, a `static`
helper taking a `transform2d` directly so it's independently unit-testable
without a live scene).

**Discovery.** `audio_manager`'s tick walks the ticked scene's layers
(`for_each_layer_ordered()` + `layer::for_each_descendant()`, the same
traversal `light_component` discovery already uses, §12.2) looking for
`AudioListenerComponent`; the first one found is the tick's listener.
Genie has no prior "one scene-graph component acts as a session-relevant
singleton" precedent to build on here -- `Viewport`'s camera is a plain
field on the UI element, entirely outside the scene graph, not a
scene-graph object -- so this is a new pattern, not a reuse of an existing
one. A second `AudioListenerComponent` in the same scene is silently
ignored (extras are simply skipped -- genie has no established
server-internal diagnostic-logging convention to hook a warning into, so
none was invented for this); zero means sources still play, positioned
relative to the engine's own default listener at the origin, rather than
being silenced.

### 13.5 `audio_manager` (`src/audio/audio_manager.hpp/.cpp`)

Per-session singleton (mirrors `asset_manager`/`scene_manager`/
`event_manager`/`editor_manager`), registered `"__GenieAudioManager"`,
reachable as `genie::context::audio_manager`. Constructed via
`audio_manager::instantiate(asset_manager_ptr, resource_dir)` -- taking the
session's `asset_manager` and sandbox directory as constructor dependencies
(mirroring `editor_manager::instantiate(scene_manager, event_manager)`'s
sibling-manager-dependency shape), since resolving a sound by name needs
`asset_manager::find()` and resolving its `"path"` field to a real
filesystem path needs `resource_dir`, the same way `resolve_texture()`
re-resolves `texture_asset::"path"`. Needs no `sync_context_ptr` -- unlike
`asset_manager`, its only background-thread-adjacent work is miniaudio's
own internal engine/job-queue threads, which never touch genie's bison
object tree; this makes it architecturally closer to `event_manager` than
to `asset_manager`.

Owns exactly one `ma_engine` and two `ma_sound_group`s (a "spatial" bus for
every `audio_source`, a "music" bus for `play_music`/`crossfade_to`, below)
-- kept as an opaque `engine_impl` behind a `unique_ptr` (pimpl): no
miniaudio type is ever named in `audio_manager.hpp`, so nothing downstream
of `genie_server` needs miniaudio visible. `audio_manager.cpp` is the sole
translation unit that includes `<miniaudio.h>` -- since miniaudio is linked
as a real upstream-built static library (13.1), this file does **not**
define `MINIAUDIO_IMPLEMENTATION` (that already lives inside
`extern/miniaudio/miniaudio.c`, built by the vendored `CMakeLists.txt`);
defining it a second time here was tried and immediately produced duplicate-
symbol link errors, confirming the two libraries must stay mutually
exclusive.

**Address stability.** A live `ma_sound`'s address is wired into miniaudio's
own engine node graph at `ma_sound_init_from_file()` time -- relocating the
struct afterward (a move, a copy, or reallocating its owning container)
corrupts that wiring. Every live sound is therefore constructed **in
place**, directly inside its final, permanent storage, never in a local
temporary later moved in: per-`audio_source` sounds live inside
`std::unordered_map<key_t, live_sound>` nodes (node-based, so `try_emplace()`
followed by `ma_sound_init_from_file(..., &node.sound)` never relocates
across a rehash), and the music bus's current/fading-out tracks are each a
separately heap-allocated `music_slot` behind its own `std::unique_ptr` --
"handing off" the old track during a crossfade is a pointer move
(`std::move` of the `unique_ptr`), never a move of the `ma_sound` struct
itself.

**Device-less degradation.** If opening a real playback device fails,
`audio_manager` re-initializes the engine with `ma_engine_config::
noDevice = MA_TRUE` instead of throwing -- mixing still runs internally
(every `ma_sound`/`ma_engine` call still succeeds), it's simply never
audible. This one mechanism is deliberately both genie's headless-CI test
fixture and its `--renderer web`/no-audio-hardware safe-no-op contract:
`audio_manager` never inspects which renderer is active at all, it just
degrades automatically whenever no real device is available, which is the
condition that actually matters.

**Per-frame tick.** `render_viewport_forward()`/`render_viewport_deferred()`
each call `gs.audio_manager->tick(*sc)` right after resolving their own
`scene_ptr` -- the identical call-site shape `render_text_overlay()`/
`draw_and_handle_gizmo()` already use, "one function called from both,"
per §1's render-mode-parity policy. This is genie's only real per-frame
hook: tracing `wish::server::render_loop()`/`wish::standalone::render_loop()`
confirms there is no separate per-session tick outside rendering, and
`event_manager`'s `"scene_will_render"`/`"scene_rendered"` channels are not
usable as a substitute -- nothing in this codebase currently `send()`s an
event on either channel; `render_viewport` only ever `dispatch()`es them (a
drain point, not a data-carrying event), so subscribing `audio_manager`
there would never fire. Same accepted per-Viewport-per-frame limitation as
that dispatch call already has for a multi-viewport session (§7.4) -- out
of scope this iteration (single-viewport target topology, §1).

Each tick: discovers the listener (13.4) and pushes its position/direction/
`master_volume`; walks every `AudioSourceComponent`, driving a
`{stopped, playing, paused} x {request-id-changed}` state machine against
its own id-keyed live-`ma_sound` map (13.3) -- creating, restarting,
pausing/resuming, or tearing down sounds as needed, and evicting any
previously-tracked id absent from this tick's fresh walk (self-healing:
requires zero cooperation from any object-removal code path anywhere in
genie, unlike `layer::remove_subtree()`'s pattern). `ma_sound_init_from_file`
is always called with `MA_SOUND_FLAG_ASYNC | MA_SOUND_FLAG_STREAM`, since it
loads synchronously by default and `tick()` runs on the shared render thread
-- loading it any other way would stall every session's rendering, not just
the one playing the sound.

**Music/crossfade bus.** `play_music`/`crossfade_to`/`stop_music` are RMI
methods (mirroring `asset_manager::load`/`unload`/`find`'s registration
shape) resolving the same `sound_asset` class as `audio_source` -- not a
separate asset kind -- via `MA_SOUND_FLAG_NO_SPATIALIZATION`. Volume fades
are applied once, at call time, via `ma_sound_set_fade_in_milliseconds()`;
miniaudio's own mixing thread ramps the volume continuously and
sample-accurately with no further per-frame work from genie. One correction
worth recording: `ma_sound_set_fade_in_milliseconds()` has **no** "negative
`volumeBeg` means use the current volume" special case -- that shorthand
only exists in the lower-level `ma_fader_set_fade_ex()` miniaudio uses
internally; a fade-out must read the actual current volume explicitly via
`ma_sound_get_current_fade_volume()` first. The only thing `tick()` still
has to do for an in-progress crossfade is **cleanup**: once a fading-out
track's duration has elapsed, stop and free it (`ma_sound_uninit()`), since
miniaudio does not auto-free a sound just because its volume reached zero.
A crossfade started while a previous one's fade-out is still in progress
tears down the still-fading track immediately rather than queuing it -- a
deliberate simplification, not a limitation this design couldn't otherwise
meet.

**Threading.** `tick()` always runs on the single render thread every
session's rendering shares. `play_music()`/`crossfade_to()`/`stop_music()`
may run concurrently on the RMI dispatch thread instead (they're registered
RMI methods) -- this needs no additional locking of genie's own: miniaudio's
own "7.2. Thread Safety and Locking" section (`extern/miniaudio/miniaudio.h`)
documents that attaching/detaching/uninitializing a node (which is what
starting/stopping/reconfiguring a sound ultimately does under the hood) is
protected by an internal spinlock specifically so it's safe concurrently
with the audio thread's own lock-free read path -- every miniaudio call
`audio_manager` makes falls into that already-thread-safe category.

### 13.6 Wiring

`genie::context` gains `audio_manager_ptr audio_manager`; both
`genie::server::on_session_created()`/`on_create_object()` **and**
`genie::standalone`'s equivalents (genie maintains these as two parallel,
hand-duplicated call sites for every session service today) construct/
special-case it exactly like the other four services; `register_engine_classes()`
registers `sound_asset` in the asset block, `audio_source`/`audio_listener`
in the component block, and `audio_manager` in the manager block, each in
the same dependency order the existing registrations already establish.

### 13.7 Open items

1. **`object::clone_ptr()`'s interaction with an id-keyed live-sound map is
   unresolved.** `object` has no custom `clone_ptr()` override (unlike
   `layer`/`pose_component`/every asset subclass), so it inherits
   `cloneable_dynamic<object>::clone_ptr()`'s default, which copies the
   `"id"` field verbatim -- cloning an object currently duplicates its
   stable id. This predates audio and is not fixed here, but it means
   `audio_manager`'s id-keyed live-sound map (13.3) could theoretically
   collide across an object and a clone of it that both carry an
   `AudioSourceComponent` and are simultaneously loaded. Flagged for human
   review, not silently patched as a side effect of this feature.
2. **Native Windows/MSYS2 link flags are unverified.** `ole32`/`user32`/
   `winmm` (§13.1) are the commonly-documented requirement for miniaudio's
   WASAPI/WinMM backends on native Windows, added defensively, but this
   iteration was built and tested on Linux only (see 13.8) -- confirm on a
   real MSVC/MSYS2 build before relying on it.
3. **Zero vs. multiple `audio_listener`s and multiple simultaneous sessions
   each opening a real playback device** are both given a defined,
   non-crashing default behavior (13.4, 13.5) but are product-level
   decisions, not purely technical ones -- flagged for explicit confirmation
   rather than treated as settled by this document alone.

### 13.8 Verification

Like §12.9, this section was verified against a **real local build**, not
just written and reviewed -- the same pre-existing, unrelated submodule
gaps §12.9 already documents (a stale `extern/asio` gitlink with no
`.gitmodules` entry; several of wish's own nested submodules, e.g.
`extern/stb`/`extern/miniz`/`extern/implot`, registered but never actually
checked out in this environment) had to be worked around the same way
before any build -- genuinely pre-existing, not introduced by this feature.
With those resolved:

- The full test suite passes, including `genie_audio_tests` (miniaudio
  smoke tests against a `noDevice` engine; `sound_asset`/`audio_source`/
  `audio_listener` registration, defaults, cloning, and magic-bytes
  validation; `audio_manager` behavioral tests covering autoplay/self-stop,
  explicit play/pause/stop/restart, position updates, self-healing eviction
  on object removal, zero/two-listener degenerate cases, and music
  play/stop/crossfade), the extended `genie_context_tests` (service
  non-null/per-session-distinct/RMI-reachable), and the extended
  `genie_ui_renderer_tests` (a real `render_viewport()` call, not just a
  direct `tick()` call, actually pushes a moved object's new position into
  the engine).
- This real-build pass caught two bugs no amount of read-through review
  had: linking `miniaudio`'s own upstream-built static library *and*
  separately defining `MINIAUDIO_IMPLEMENTATION` in `audio_manager.cpp`
  (duplicate-symbol link errors across every `ma_dr_wav_*`/`ma_dr_flac_*`/
  `ma_dr_mp3_*` decoder symbol -- resolved by keeping the implementation in
  exactly one place, §13.5), and `ma_sound_set_fade_in_milliseconds()`'s
  `volumeBeg` having no "negative means current volume" behavior (unlike
  the lower-level fader API) -- both are the kind of thing a plausible-
  looking read of the header alone would not have surfaced.

---

## 14. Physics (`src/physics/`, plus `rigidbody_component`)

### 14.1 Scope and library choice

genie's physics is built on [Box2D v3](https://box2d.org)
(`extern/box2d`, genie's own submodule -- like miniaudio, wish has no use
for it). Box2D v3 replaced v2's pointer-based `b2World`/`b2Body*` C++ API
with an id-based C API (`b2WorldId`/`b2BodyId`/`b2ShapeId` opaque handles),
which is what every reference in this section means by "Box2D." Box2D ships
a real upstream `CMakeLists.txt` (the same integration shape wish uses for
`sdl3`/`civetweb`, and genie itself already uses for `miniaudio`), vendored
via `add_subdirectory(extern/box2d)` in the root `CMakeLists.txt`. Unlike
miniaudio, no `CACHE FORCE` overrides are needed to keep Box2D's own
samples/unit-tests/benchmarks/docs out of genie's build: its own
`CMakeLists.txt` already guards all four behind `if(PROJECT_IS_TOP_LEVEL)`,
which is false here since genie pulls it in via `add_subdirectory()`.

**Every genie CMake target** touching Box2D links it `PRIVATE` — no
`<box2d/...>` header is ever included outside `src/physics/physics_manager.cpp`
(the pimpl discipline `audio_manager` established for miniaudio, §13.5).

### 14.2 `rigidbody_component` (`src/scene/rigidbody_component.hpp/.cpp`)

Configures a Box2D body + shape for the owning `object`: `"body_type"`
(`"Static"`/`"Dynamic"`/`"Kinematic"`, mapped to `b2BodyType`), `"shape"`
(`"Box"`/`"Circle"`), box `"width"`/`"height"` or `"radius"`, material
fields `"density"`/`"friction"`/`"restitution"` (defaulted to match Box2D's
own `b2DefaultShapeDef()` values -- `1.0`/`0.6`/`0.0` -- rather than
inventing new defaults), `"fixed_rotation"`, `"gravity_scale"`,
`"linear_damping"`/`"angular_damping"`.

**Holds zero live engine state**, the same principle `audio_source`
established for its live `ma_sound` (§13.3): no `b2BodyId` is ever stored
on the component. `physics_manager` owns the id-keyed (`object::"id"`) map
from object to live body, exactly like `audio_manager::engine_impl::live_sources`.
This also sidesteps §13.7 open item 1's clone-id hazard for the same reason
it doesn't affect audio: a component holding no handle has nothing for a
duplicated id to corrupt.

**Commands, not direct calls.** `set_linear_velocity(x, y)`/
`apply_linear_impulse(x, y)` only write plain fields
(`"pending_velocity_x"/"pending_velocity_y"` + `"velocity_request_id"`,
`"pending_impulse_x"/"pending_impulse_y"` + `"impulse_request_id"`) and bump
a monotonic request id -- mirroring `audio_source::"play_request_id"`
exactly -- rather than touching Box2D directly. This is a hard requirement
here, not just style consistency: **Box2D is not internally thread-safe**
(unlike miniaudio, which `audio_manager` relies on for genuinely concurrent
render-thread/RMI-dispatch-thread access, §13.5's "Threading" section), so
no `b2*` call may ever happen outside `physics_manager`'s own stepping.
`"velocity_x"/"velocity_y"` are the read-only counterpart: overwritten every
tick from `b2Body_GetLinearVelocity()`, for observability/scripting, not a
command path.

### 14.3 `physics_manager` (`src/physics/physics_manager.hpp/.cpp`)

Per-session singleton (mirrors `asset_manager`/`scene_manager`/
`event_manager`/`editor_manager`/`audio_manager`), registered
`"__GeniePhysicsManager"`, reachable as `genie::context::physics_manager`.
Constructed via `physics_manager::instantiate(event_manager_ptr)` --
taking the session's `event_manager` as a constructor dependency (mirroring
`editor_manager::instantiate(scene_manager, event_manager)`'s
sibling-manager-dependency shape) so collision-touch events can be
published as they're discovered (14.5).

**One `b2WorldId` per scene, not per session.** `scene_manager` can hold
several independent scenes at once; unlike audio's single mixed output,
there's no reason to co-simulate unrelated scenes in one Box2D world. Each
scene gets its own world, created lazily on first `tick()`/`debug_step()`
for that scene name. A scene never rendered by any `Viewport` is simply
never simulated, consistent with the rest of the render-loop-driven engine;
a scene rendered by two `Viewport`s is stepped twice per frame, the same
accepted per-Viewport-per-frame limitation `audio_manager` already has
(§13.5/§13.7 item 3) -- see 14.7 item 2.

**Fixed timestep, decoupled from the render framerate.** Like audio,
tracing the render loop confirms there is no separate per-session tick
outside rendering (§13.5), so `physics_manager` keeps its own
`std::chrono::steady_clock`-based accumulator per scene and steps Box2D in
fixed `1/60s` sub-steps (`b2World_Step(world, 1.0f/60.0f, 4)`, matching
[hello.html](https://box2d.org/documentation/hello.html)'s own recommended
`timeStep`/`subStepCount`), capped at 5 steps per `tick()` call to avoid a
stall turning into a catch-up spiral. `tick()` is the real per-frame hook,
called from both `render_viewport_forward()`/`render_viewport_deferred()`
right before `audio_manager->tick()` (so a body that moved this frame is
already at its post-step position by the time audio reads
`world_transform()` for spatialization) -- the identical "one function,
called from both render modes" shape every other per-frame hook here uses.
`debug_step(scene&, float dt_seconds)` is a test-only entry point that
steps once, immediately, by an exact `dt_seconds`, bypassing the
accumulator entirely -- every behavioral test in `genie_physics_tests` uses
this instead of real sleeping, the same motivation `audio_manager`'s
`debug_*` introspection hooks have.

**Body lifecycle**, once per fixed sub-step, mirroring
`audio_manager::tick()`'s shape almost exactly:
1. Walk the scene (`for_each_layer_ordered()` + `for_each_descendant()`,
   skipping invisible layers) looking for `RigidbodyComponent`. A
   newly-seen object gets a body created from its **current world
   transform** (position + rotation extracted from `world_transform()`,
   not `pose_component`'s local fields -- Box2D bodies are top-level, not
   parented) and its `rigidbody_component` fields; an already-tracked one
   gets its material/body fields re-applied unconditionally (cheap and
   simple -- 14.7 item 4) and any new velocity/impulse command applied via
   the request-id comparison (14.2).
2. Dispatch `"before_physics"_key` (§11's already-anticipated channel) --
   immediately before stepping, giving other systems a defined checkpoint
   to react right before this exact sub-step.
3. `b2World_Step()`.
4. Walk the scene again (same traversal, mirroring `audio_manager::tick()`'s
   own two-walks-per-tick shape for listener discovery vs. sources) writing
   each **non-Static** body's post-step position/rotation back into
   `pose_component` via its dirty-tracking setters (so quad-tree culling
   stays correct) and velocity into `rigidbody_component::"velocity_x"/"velocity_y"`.
   Deliberately *not* resolved via `scene::find_object()` -- that index is
   only populated by an explicit `reindex_objects()` call a hand-built
   scene may never have made, so this walks the tree directly instead, the
   same way step 1 does.
5. Evict any previously-tracked object this walk's step-1 pass didn't
   visit -- self-healing, mirroring `audio_manager`'s identical eviction of
   stale `live_sources`, no cooperation needed from any object-removal code
   path.
6. Publish collision events (14.5).

**Coordinate conventions.** genie's world is Y-down, matching screen space
(`render_viewport_forward()`'s `to_screen()` comment,
`src/imgui/genie_ui_renderer.cpp`) -- the opposite of Box2D's own
`b2DefaultWorldDef()` gravity assumption, `{0, -10}` (Y-up: "down" is `-y`
in Box2D's own hello-world example). `physics_manager` overrides this to
`{0, +10}` per world so a `Dynamic` body actually falls down the screen.
Rotation needs no such correction: both `transform2d::from_trs()`/`compose()`
and Box2D's `b2Rot`/`b2MakeRot` build the same standard `[[c,-s],[s,c]]`
matrix, so `b2Body_GetRotation()` → `b2Rot_GetAngle()` (radians) feeds
directly into `pose_component::set_rotation()` with no sign flip. A body's
initial rotation is recovered from its world transform the same way:
`atan2(m10, m00)`.

**Scale is baked into the shape at body-creation time, not tracked live.**
Box2D bodies are rigid (position + rotation only, no live non-uniform
scale). At creation, `physics_manager` extracts the object's current world
scale as the two composite-matrix column lengths
(`sqrt(m00² + m10²)`, `sqrt(m01² + m11²)`) -- exact for the rotation+scale
compositions `from_trs()`/`compose()` ever produce -- and pre-multiplies it
into the box half-extents / circle radius passed to `b2MakeBox()`/
`b2CreateCircleShape()`. See 14.7 item 1.

**Body → object-id resolution via Box2D's own `userData`.** Both
`b2BodyDef`/`b2ShapeDef` carry a `void* userData`, expressly for this
purpose. `object::"id"` (a `bison::key_t`, i.e. a `uint32_t` hash) is
packed directly into that pointer at creation
(`reinterpret_cast<void*>(static_cast<std::uintptr_t>(id.id))`) -- safe on
every genie target (all 64-bit) -- giving contact-event resolution (14.5)
an O(1) lookup with no separate reverse map to maintain.

### 14.4 Test-only introspection

`debug_live_body_count(scene&)`, `debug_body_position(scene&, key_t)`,
`debug_body_rotation(scene&, key_t)` -- mirror `audio_manager`'s `debug_*`
hooks exactly, same "test-only, not part of the real gameplay API"
contract.

### 14.5 Collision events

Box2D computes contact begin/end-touch events internally
(`b2ShapeDef::enableContactEvents`, set unconditionally `true` for every
shape this iteration creates -- there is no per-rigidbody opt-out field
yet). After each `b2World_Step()`, `physics_manager` drains
`b2World_GetContactEvents()`'s begin/end arrays and, for each, resolves
both shapes' object ids (14.3's `userData` mechanism) and publishes a
`"collision_begin"_key`/`"collision_end"_key` event **per side** through
`event_manager::send()` -- `source_id` = one object's id,
`params["other_id"]` = the other's -- so each object's own subscribers see
the collision from their own point of view. This is what makes collision
detection a genie-level, script-visible feature rather than an internal
solver detail, and is the whole reason to integrate a physics *engine*
here rather than just a bare broad-phase query.

`event_manager::dispatch()` is caller-driven and never invoked implicitly
by `send()` (§11) -- and no other genie call site dispatches a
physics-specific channel -- so `physics_manager` also dispatches
`{"collision_begin"_key, "collision_end"_key}` itself, immediately after
sending, right within the same `tick()`/`debug_step()` call. Without this,
a queued collision event would sit undelivered forever.

### 14.6 Wiring

`genie::context` gains `physics_manager_ptr physics_manager`; both
`genie::server::on_session_created()`/`on_create_object()` **and**
`genie::standalone`'s equivalents (genie maintains these as two parallel,
hand-duplicated call sites for every session service today, §13.6) construct/
special-case it exactly like the other five services, right after
`audio_manager` (so it can take the already-constructed `event_manager` as
a dependency). `register_engine_classes()` registers `rigidbody_component`
in the component block (after the other components, before `object`) and
`physics_manager` in the manager block (after `audio_manager`).

### 14.7 Open items

1. **Runtime `pose_component` scale changes after body creation don't
   affect an already-created collider.** Scale is baked into the shape
   once, at creation (14.3) -- Box2D has no live non-uniform-scale concept
   for a rigid body. A script that rescales an object with an existing
   live body will see its render quad resize but its collider stay the
   original size. Flagged for human review, not silently patched.
2. **A scene rendered by more than one `Viewport` is stepped once per
   `Viewport` per frame** (simulated faster than real time), the same
   accepted limitation `audio_manager` already has for a multi-viewport
   session ticking audio multiple times per frame.
3. **Only `"Box"`/`"Circle"` shapes this iteration** -- Box2D's polygon/
   capsule/segment/chain shapes are real capabilities not exposed yet.
4. **`rigidbody_component`'s material fields are re-applied unconditionally
   every sub-step rather than change-detected.** Cheap and simple, but
   means a script mutating `"friction"` (etc.) takes effect on the very
   next sub-step, not necessarily the same render frame it was written in
   -- the same category of latency `audio_source`'s field-driven design
   already accepts elsewhere.
5. **Runtime `"body_type"` changes are not applied to an existing body.**
   Changing `"Static"`↔`"Dynamic"`↔`"Kinematic"` after a body already
   exists has no effect until the object is removed and re-added to the
   scene (which recreates the body from scratch).
6. **`bison::key_t`'s width vs. `void*`** for the `userData`-packing trick
   (14.3) was confirmed against the real definition (`hash_t = uint32_t`)
   during implementation -- safe on every current genie target, but a
   future 64-bit-hash `key_t` would need a fallback (an explicit reverse
   map) to keep working.

### 14.8 Verification

Like §12.9/§13.8, this section was verified against a **real local build**,
not just written and reviewed. In addition to the pre-existing, unrelated
submodule gaps those sections already document, this pass also hit (and
fixed the same way -- `git reset --hard HEAD` inside the affected
submodule checkout) three of wish's nested submodules
(`extern/miniz`/`extern/stb`/`extern/implot`) whose *index* had been
cleared while `HEAD` still pointed at a real commit, leaving an empty
working tree despite `git submodule status` reporting them as checked out
-- a variant of the same "registered but not actually present" class of
gap, just with a different underlying cause than a missing `.gitmodules`
entry. `libx11-dev`/`libxext-dev`/`libxrandr-dev`/`libxcursor-dev`/
`libxi-dev`/`libwayland-dev`/`libxkbcommon-dev`/`libgl1-mesa-dev`/
`libgles2-mesa-dev` (wish's own documented SDL3 Linux build dependencies)
were installed, and:

- `genie_physics_tests` passes: `test_box2d_smoke.cpp` reproduces
  [hello.html](https://box2d.org/documentation/hello.html)'s ground +
  falling box example directly against the vendored headers (Box2D's own
  Y-up convention, unmodified); `test_physics_manager.cpp` covers a dynamic
  box falling onto a static ground and converging to its expected resting
  position, a static body's `pose_component` position never being
  overwritten, `set_linear_velocity()`/`apply_linear_impulse()` visibly
  countering gravity within a single `debug_step()`, `"collision_begin"`
  firing for both sides of a contact with the correct `"other_id"`, and
  self-healing eviction when an object is removed between ticks.
- `genie_scene_tests` gains `rigidbody_component` field-default,
  request-id-bumping, and clone-preserves-type coverage alongside the
  existing per-component tests.
- The **full** test suite (`ctest`, 492 tests across every genie target)
  passes except one: `HierarchyWindowTest.ReparentGoesThroughEditorManagersUndoStack`,
  confirmed genuinely flaky (fails roughly 1 run in 3) and unrelated to this
  feature -- it exercises the editor's reparent/undo stack, nothing in
  `src/editor/` was touched here, and rerunning it in isolation both passes
  and fails independently of any physics code being involved.

### 14.9 Trigger volumes (`trigger_component`)

**Goal.** A trigger is a shape that detects overlap without ever producing
a collision *response* -- the classic "invisible pickup zone" / "damage
hitbox" / "level-transition volume" pattern every 2D engine has. Box2D v3
already has the primitive this needs: a **sensor shape**
(`b2ShapeDef::isSensor`), which generates its own begin/end-touch overlap
events (`b2World_GetSensorEvents()`) completely separate from the ordinary
contact/collision-response system §14.5 already wires up. This section adds
`trigger_component` (`src/scene/trigger_component.hpp/.cpp`) and teaches
`physics_manager` to create/track/simulate a dedicated sensor body for it,
alongside (not instead of) `rigidbody_component`'s existing bodies.

**`trigger_component` fields**, mirroring `rigidbody_component`'s own
shape fields exactly (`"shape"` -- `"Box"_key`/`"Circle"_key`,
`"width"`/`"height"`, `"radius"`) but with no `"body_type"` or material
fields: a trigger is always a sensor, never something the solver applies
forces to, so density/friction/restitution/gravity_scale/damping are all
meaningless for it. Like `rigidbody_component`, it holds zero live engine
state -- no `b2BodyId` on the component itself.

**A trigger's dedicated body is always `b2_staticBody`, and position sync
runs the *opposite* direction from a rigidbody's.** A `Dynamic`/`Kinematic`
rigidbody's body is simulated by Box2D and synced *back* into
`pose_component` every sub-step (§14.3 step 4). A trigger has no mass and
is never something Box2D computes a position for -- its owning object's
`pose_component` (itself possibly script/animation-driven, not
physics-driven) is always the authority, so `physics_manager` instead calls
`b2Body_SetTransform()` to push the object's *current*
`object::world_transform()` onto the trigger's Box2D body, every sub-step.
`b2Body_SetTransform()` is documented as "fairly expensive" (a teleport,
re-scanning the broad-phase), so this is skipped whenever the transform
hasn't changed since the last sub-step (a plain float comparison, no Box2D
call) -- most triggers in a typical scene are stationary zones, not moving
objects, unlike `rigidbody_component`'s material fields, which
unconditionally reapply every sub-step regardless of whether they changed
(§14.7 item 4's accepted cost -- cheap Box2D setters, not a documented-expensive
teleport, so that tradeoff doesn't carry over here).

**An object needs no `RigidbodyComponent` to have a trigger** -- the two
are tracked in physics_manager's own independent maps
(`world_state::bodies`/`::triggers`), both keyed by `object::"id"`, so a
pure "zone" object with only a `TriggerComponent` works exactly like the
common "pickup/level-transition volume with nothing to physically collide
with" case, and an object may carry *both* components at once (their own
independent bodies, e.g. a player's solid rigidbody plus a separate
"hurtbox" trigger) without either interfering with the other.

**Both sides of an overlap are notified through two independent,
complementary paths** -- this is what makes a trigger different from a
plain `"collision_begin"`/`"collision_end"` contact (§14.5), which only
ever goes through `event_manager`:

1. **Direct bison method calls**, in-process, no RMI/event_manager
   involved: `physics_manager` calls `on_enter"_key`/`"on_exit"_key`
   (params: `"other_id"` (`key_t`)) on *both* the object carrying the
   `TriggerComponent` and the object whose shape entered/exited it, via
   plain `bison::dynamic::call()`. Neither object is required to define
   these methods -- `physics_manager` checks `findMethod()` first and
   silently skips the call if absent, so this is opt-in per object, not a
   contract every `object` must implement. An object "registers" for the
   callback the same way any bison object gains a method: a scripted
   `object` subclass adding `on_enter`/`on_exit` via `addMethod()` in its
   own `register_*()` function (the class-level pattern `object.hpp`'s
   "Subclassing for scripting/extension" section already documents), or a
   one-off per-instance `obj.addMethod("on_enter"_key, method{...})` call
   with no subclass at all.
2. **`event_manager` channels** -- `"trigger_enter"_key`/`"trigger_exit"_key`,
   one event per side (`source_id` = one object's id, `params["other_id"]`
   = the other's), published and dispatched by `physics_manager` the same
   way (and at the same point) `"collision_begin"`/`"collision_end"` are
   (§14.5). For code that isn't either object itself (a HUD, a quest
   tracker) but still wants to react to one specific object entering/exiting
   a trigger.

Both paths fire from the same resolved pair of object ids, computed once
per overlap -- neither is "the" source of truth over the other; an object
can use either, both, or neither.

**Both shapes of an overlap must have `enableSensorEvents` set**, Box2D's
own requirement (not just the sensor side) -- so `create_body()`'s
rigidbody shapes now set `shape_def.enableSensorEvents = true`
unconditionally, the same way `enableContactEvents` is already always on
(§14.3): otherwise an ordinary rigidbody shape would be invisible to any
trigger's sensor query, silently.

**Resolving a sensor/visitor shape id back to an `object&`** (needed for
the bison method call, not just the event's `source_id`/`other_id` key_t
values) reuses the exact pattern §14.3's `sync_pre_step()`/
`sync_post_step()` already established for avoiding a `scene::find_object()`
dependency: `world_state` gained a `current_objects` map (`key_t ->
object*`), rebuilt every `sync_pre_step()` call from the same tree walk
that creates/resyncs bodies and triggers, and consulted once, later in the
same step, when sensor events are drained. This sidesteps the same
`reindex_objects()`-may-never-have-been-called hazard §14.3 already
documents for the direct-tree-walk choice there.

**Sensor-vs-sensor overlap deduplication.** Box2D's sensor system runs
each registered sensor shape's own independent query
(`sensor.c`'s "sensors don't detect shapes on the same body" comment, and
the query loop's lack of any `otherShape->isSensor` check) -- so two
overlapping `TriggerComponent`s each report the *same* physical overlap
from their own side: one `b2SensorBeginTouchEvent` with
`(sensor=A, visitor=B)`, a second with `(sensor=B, visitor=A)`. Naively
processing both would call `on_enter`/send `"trigger_enter"` **twice** per
side instead of once. `publish_sensor_events()` deduplicates by unordered
object-id pair (a combined `uint64_t` key, min id in the low 32 bits, max
in the high 32) within one step's batch, separately for begin and end, so
each overlap -- trigger-vs-trigger or trigger-vs-ordinary-rigidbody alike
-- notifies each side exactly once. A trigger overlapping an ordinary
(non-sensor) shape only ever produces the one event Box2D's sensor system
generates for it in the first place, so the dedup set is a no-op there;
it only actually collapses anything in the trigger-vs-trigger case.

**Not covered by this iteration**: no per-trigger opt-out for which
specific shapes it should notice (Box2D's collision filter fields exist on
`b2ShapeDef` but aren't exposed as `trigger_component` fields yet, mirroring
§14.7 item 3's "not every Box2D capability is exposed" acknowledgment for
rigidbody shapes); the same runtime-scale-change limitation §14.7 item 1
already documents for rigidbody colliders applies identically to a
trigger's shape (baked in at creation).

---

## 15. Input (`src/input/`)

### 15.1 Scope and library choice

genie's input system resolves raw device state (keyboard, mouse, gamepad)
into named, semantic **actions** -- modeled on Unity's Input System
(Action Maps → Actions → Bindings). No new vendored dependency: raw device
state is read via SDL3's global-query APIs (`SDL_GetKeyboardState()`,
`SDL_GetMouseState()`, `SDL_GetGamepad*()`), and SDL3 is already a
`genie_server` dependency (transitively `PUBLIC` through `wish_server`,
which links `SDL3::SDL3` for its own `sdl3_renderer`, §1's `WISH_ENABLE_SDL3`
default-ON baseline). Scoped to the `sdl3`/`sdl3_gpu` renderer backends,
mirroring audio's own precedent (§13.1): under `--renderer web`/
`web_deferred`, no SDL events subsystem is available, so `input_manager`
still exists and ticks without error, but every control samples as
false/zero -- a safe no-op, not a crash. Wiring `web_deferred_renderer`'s
own `web_input_event` queue (§12.10) through to a session's `input_manager`
is a real, currently-unbuilt piece of plumbing (renderer → per-session
manager, which no existing genie code does), left as a follow-up (15.7).

### 15.2 Data model (`src/input/input_action_map.hpp/.cpp`)

Three `bison::dynamic` classes, all registered in the `"genie"` namespace,
deliberately bundled in one file pair rather than one class per file (the
convention `object`/`component` subclasses follow) -- unlike scene-graph
entities, none of these three is ever addressed independently outside a
config asset:

- **`input_binding`** (`"InputBinding"`): `"device"` (`key_t`, default
  `"keyboard"_key`: `"keyboard"`/`"mouse"`/`"gamepad"`), `"control"`
  (`key_t`, e.g. `"w"_key`, `"space"_key`, `"mouse_left"_key`,
  `"left_stick_x"_key`, `"button_south"_key` -- validated against
  `input_controls.hpp`'s canonical per-device name tables, resolved to real
  SDL scancode/button/axis enum values only inside `input_manager.cpp`'s
  pimpl'd backend), `"axis_role"` (`key_t`, default `"none"_key`:
  `"none"` for a Button or a whole analog axis passed straight through,
  `"positive"`/`"negative"` for an Axis1D composite half,
  `"positive_x"`/`"negative_x"`/`"positive_y"`/`"negative_y"` for an Axis2D
  4-way composite half (e.g. WASD), or `"x"`/`"y"` for a whole analog axis
  feeding one Axis2D component (e.g. a gamepad stick)), `"scale"` (`float`,
  default `1.0f`).
- **`input_action`** (`"InputAction"`): `"name"` (`std::string`), `"kind"`
  (`key_t`, default `"button"_key`: `"button"`/`"axis1d"`/`"axis2d"`),
  `"bindings"` (`dynamic_ptr` named collection of `input_binding`, via
  `add_binding()`), `"channels"` (`dynamic_ptr` index-keyed collection of
  plain `key_t` values -- mirrors `scene`'s `"__layers_order__"` cache
  pattern of storing bare `key_t`s at numeric indices -- via `add_channel()`;
  the `event_manager` channels this action's resolved-state changes are
  sent to), `"deadzone"` (`float`, default `0.15f`, axis kinds only).
- **`input_action_map`** (`"InputActionMap"`): `"name"` (`std::string`),
  `"actions"` (`dynamic_ptr` named collection of `input_action`, keyed by
  the action's own name, via `add_action()`).

Every collection field reuses the existing generic `bdg::genie::set_collection_entry()`/
`remove_collection_entry()` helpers (`src/scene/object.hpp/.cpp`, already
generic over any `bison::dynamic`) -- this is what represents both "the
same control drives many different actions/maps" (a control name simply
appears in bindings across as many actions as needed, nothing here tracks
or limits reuse) and "one action fans out to many channels" (the
`"channels"` collection), with zero new bison capability. No bison change
was needed or proposed for this iteration.

### 15.3 Config format and loading (`src/input/input_config.hpp/.cpp`)

Both JSON and YAML are supported, dispatched by file extension
(`.json` vs `.yaml`/`.yml`) -- `bison::extensions::from_json()`/`from_yaml()`
already exist symmetrically, so supporting both cost little extra code.
JSON is the canonical/documented format (mirrors Unity's own
`.inputactions` JSON); YAML is there for hand-editing convenience. This is
the first genie subsystem to use bison's JSON/YAML text interop.

Root shape: `{"action_maps": [ {"name": ..., "actions": [...]}, ... ]}`,
each action `{"name": ..., "kind": ..., "bindings": [...], "channels": [...],
"deadzone": ...}`, each binding `{"device": ..., "control": ..., "axis_role": ...,
"scale": ...}`. Parsing (`parse_action_map()`/`parse_action_maps_json()`/
`parse_action_maps_yaml()`) is pure -- no file I/O, no SDL -- and validates
every field with explicit `findField<T>()`/`get_as<T>()` checks (bison has
no schema-enforcement layer, §9's "no formal schema-validation subsystem"),
throwing a descriptive `std::runtime_error` naming the offending map/
action/binding and field on any structural problem or unrecognized
`"kind"`/`"device"`/`"control"`/`"axis_role"` value (validated against
`input_controls.hpp`'s canonical tables) -- mirrors `scene::load()`'s error
style. `input_manager::load_action_maps(path)` is the thin I/O wrapper:
resolves @p path against the session's `resource_dir` the same way
`asset_manager`/`scene` do (`wish::file_service::resolve_path`, sandboxed),
reads the file text, dispatches to the JSON/YAML parser by extension, and
`add_action_map()`s every parsed map.

`input_controls.hpp/.cpp` is a small, deliberately SDL-free fourth file
(a refinement beyond the initial three-file plan, added during
implementation): it holds the canonical device/control/axis-role/kind name
tables as plain string sets, shared by `input_config.cpp` (parse-time
validation) and `input_manager.cpp` (runtime SDL mapping) -- a single
source of truth guaranteeing nothing config validation accepts is left
unmapped by the SDL backend.

### 15.4 `input_manager` (`src/input/input_manager.hpp/.cpp`)

Per-session singleton (mirrors `asset_manager`/`scene_manager`/
`event_manager`/`editor_manager`/`audio_manager`/`physics_manager`),
registered `"__GenieInputManager"`, reachable as
`genie::context::input_manager`. Constructed via
`input_manager::instantiate(event_manager_ptr, resource_dir)` -- the same
sibling-manager-dependency shape `audio_manager`/`physics_manager` use.
**Pimpl**, same discipline as audio/physics: `impl` is opaque, forward-declared
in the header, defined only in `input_manager.cpp`, the sole translation
unit that includes `<SDL3/SDL.h>` for keyboard/mouse/gamepad state --
purely an isolation choice, not a new dependency (SDL3 is already public
through `wish_server`).

Any number of action maps may be loaded (`load_action_maps()`/
`add_action_map()`); any subset may be **enabled concurrently**
(`enable_action_map()`/`disable_action_map()`/`is_action_map_enabled()`) --
e.g. a "Player" map and a "Menu" map both enabled at once. Nothing enforces
exclusivity or even action-name uniqueness across maps: a polling query for
a name present in more than one enabled map resolves to whichever enabled
map is visited first, an accepted v1 ambiguity (mirrors Unity's own
willingness to reuse action names across maps). Alongside the event-driven
path (15.5), a direct polling API (`action_pressed()`/`action_value()`/
`action_value2d()`) reads each action's most-recently-resolved state
without needing a subscription -- useful for per-frame gameplay code that
doesn't want to round-trip through `event_manager` every tick.

### 15.5 Runtime resolution algorithm

**Sampling** (`tick()` only, never `debug_tick()` -- 15.4's test-only
bypass, below): `SDL_GetKeyboardState()`, `SDL_GetMouseState()`,
`SDL_GetGamepads()`/`SDL_GetGamepadButton()`/`SDL_GetGamepadAxis()` --
SDL3's *global-query* APIs, not push-based `SDL_Event` forwarding. This
needs **no renderer-level plumbing change**: `sdl3_gpu_renderer::poll_events()`
(and wish's own `sdl3_renderer::poll_events()`) already calls
`SDL_PollEvent()` in a loop once per frame, which pumps the queue these
global-query functions read from -- `input_manager` simply reads state that
already exists by the time it ticks. Only the **first connected gamepad**
is sampled in v1 (no per-device `source_id`/local-multiplayer scoping,
15.7).

**Resolution**, once per `tick()`/`debug_tick()`, over every enabled map's
every action:
- **Button**: `true` if any bound control is digitally active, or (for a
  button bound to an analog control, e.g. a trigger) its analog value is
  `≥ 0.5`. Edge-detected against the action's last resolved state; emits
  only on change (`"phase"`: `"started"`/`"canceled"`).
- **Axis1D**: sums each binding's contribution (`±1 × scale` for a digital
  `"positive"`/`"negative"` role while held, raw sampled value `× scale`
  for an analog `"none"`-role control), clamps to `[-1,1]`, zeroes below
  `"deadzone"`.
- **Axis2D**: the same per-axis summation, independently for `x`
  (`"positive_x"`/`"negative_x"`/`"x"` roles) and `y`
  (`"positive_y"`/`"negative_y"`/`"y"` roles), each clamped to `[-1,1]`;
  `"deadzone"` applied to the resulting vector's *length* (matches Unity's
  2D-composite deadzone behavior), not per axis. **No diagonal-magnitude
  normalization** -- a WASD diagonal press resolves to `(±1,±1)`, length
  `≈1.41`, not a unit vector (15.7).
- Y-sign convention: genie's world is Y-down (14.3's identical note), so
  "W = up" must bind `"axis_role": "negative_y"`.

**Emission** payload fields: `"action"` (string, the action's own name),
`"phase"` (`key_t`: `"started"`/`"canceled"`/`"performed"`, vocabulary
borrowed from Unity's `InputAction.CallbackContext.phase`), `"pressed"`
(`bool`, Button only), `"value"` (`float`, Axis1D only), `"value_x"`/
`"value_y"` (`float`, Axis2D only). `source_id` is always `key_t{0U}`
(global -- no per-entity scoping in v1, 15.7).

**Self-dispatch, with a dynamic channel set.** `event_manager::send()` only
enqueues; `dispatch()` is never invoked implicitly (§11) and no other
genie call site dispatches an input-specific channel, so `tick()`/
`debug_tick()` must dispatch its own channels -- but unlike physics's fixed
two-channel set (`{"collision_begin","collision_end"}`, §14.5), input's
channel set is **dynamic** (user-configured per action). Each resolution
pass accumulates exactly the channels it actually sent to, and dispatches
only that set -- never a bare `dispatch()`, which would over-eagerly drain
unrelated pending events from other subsystems.

**Idempotent across multiple same-frame `tick()` calls** (the same
"once per Viewport" limitation audio/physics already accept, §13.5/§14.3)
with no extra guard needed: resolution diffs freshly-sampled state against
the *previous `tick()` call's* resolved state, not a frame-boundary
snapshot. A second same-frame `tick()` call (no `SDL_PollEvent()` ran
between them, so sampled state is identical) naturally resolves to "no
change" and emits nothing.

**Disable/re-enable while held.** `disable_action_map()` drops the
disabled map's resolved-state baseline (every `"<map>/<action>"` entry in
`last_resolved`), not just its enabled-set membership -- otherwise
re-enabling a map with a control still physically held would resolve
against the stale pre-disable baseline and see "no change," silently
swallowing the button's `"started"` phase. With the baseline dropped, a
re-enabled map's next resolution always diffs against a fresh
default-constructed state, so a still-held button correctly reports a new
`"started"` event.

**Test-only bypass**, mirroring `physics_manager::debug_step()`:
`debug_set_key_down(key_t, bool)`/`debug_set_axis_value(key_t, float)`
inject digital/analog control state directly (control names are unique
across every device family, so no device qualifier is needed);
`debug_tick()` resolves + emits against only that injected state, never
touching SDL.

### 15.6 Wiring

`genie::context` gains `input_manager_ptr input_manager`. Both
`genie::server::on_session_created()`/`on_create_object()` **and**
`genie::standalone`'s equivalents (§14.6's identical "two parallel,
hand-duplicated call sites" note -- easy to forget one, both were updated
here) construct/special-case it exactly like the other six services, right
after `physics_manager`. `register_engine_classes()` registers
`input_binding`/`input_action`/`input_action_map`/`input_manager` right
after `event_manager` (input's classes depend on nothing scene-related,
unlike audio/physics's component dependencies, so placement is flexible --
grouping with the event system keeps "event producers" together).

`input_manager::tick()` -- unlike `physics_manager::tick(scene&)`/
`audio_manager::tick(scene&)` -- takes **no `scene&`**: device input isn't
scoped to any one scene, it's session-global. It is still called from both
`render_viewport_forward()`/`render_viewport_deferred()`
(`src/imgui/genie_ui_renderer.cpp`), the only per-frame hook genie has
today, **before** `physics_manager->tick(*sc)` (not after, unlike audio) --
`input_manager::tick()`'s `dispatch()` runs subscriber handlers
*synchronously*, so a script reacting to input this frame (e.g. calling
`rigidbody_component::set_linear_velocity()` from an `"on_player_jump"`
handler) needs that call to land before physics steps this same frame, not
one frame late.

### 15.7 Open items

1. **Web input is a no-op** (15.1) -- wiring `web_deferred_renderer`'s
   `web_input_event` queue through to a session's `input_manager` is a
   real, unbuilt piece of plumbing (renderer → per-session manager),
   flagged as a follow-up iteration, not built here.
2. **No per-entity/local-multiplayer scoping** -- `source_id` is always
   `key_t{0U}` (global). Split-screen/local co-op (per-gamepad `source_id`,
   or N independent `input_manager` instances) has two plausible future
   directions, neither designed here.
3. **Only the first connected gamepad is sampled** (15.5) -- no
   multi-gamepad support.
4. **No mouse relative/locked mode.** Mouse position/delta as a plain
   analog control is in scope; window-relative capture is not -- no
   per-session manager currently has access to the renderer's
   `SDL_Window*` (owned by the renderer, not session state).
5. **No diagonal-magnitude normalization for Axis2D** (15.5) -- a WASD
   diagonal press resolves to `(±1,±1)`, not a unit vector.
6. **Cross-map action-name collisions**: the polling API's "first enabled
   map wins" behavior is an accepted v1 ambiguity, not resolved by
   enforcing global name uniqueness.
7. **No runtime rebinding/persistence API** -- plausible later via
   `to_json()`/`to_yaml()` round-tripping a live `input_action_map`
   (`extensions::to_json`/`to_yaml` already exist), not built now.
8. Inherited, not new: like audio/physics, input only ticks while at least
   one `Viewport` is actively rendering a valid scene -- genie still has no
   separate game-tick hook independent of `Viewport` rendering.

### 15.8 Verification

Like §12.9/§13.8/§14.8, verified against a **real local build**, not just
written and reviewed -- and it hit its own version of §14.8's "missing
Linux build deps" gap: `libxcursor-dev`/`libxi-dev`/`libxrandr-dev`/
`libxfixes-dev`/`libxinerama-dev`/`libxss-dev`/`libxkbcommon-dev`/
`libwayland-dev` (SDL3's X11 build deps) needed installing, and several of
`extern/wish`'s own nested submodules (`extern/bison`, and within it
`extern/googletest`/`extern/json`/`extern/yaml`/`extern/libuv`/`extern/gflags`)
needed `git submodule update --init` beyond the top-level
`--recursive` pass this session's environment could reach unauthenticated.

This pass also caught two real bugs a plain code-review pass had missed:

1. **`disable_action_map()` didn't drop the disabled map's resolved-state
   baseline** -- re-enabling a map with a control still physically held
   would diff against the stale pre-disable `resolved_state` and see "no
   change," silently swallowing the button's `"started"` phase. Fixed by
   clearing every `"<map>/<action>"` entry in `last_resolved` on disable
   (15.5's "Disable/re-enable while held" paragraph documents the fixed
   behavior).
2. **`input_action::channels()`/`add_channel()` miscounted entries** --
   both were written using `forEach()` + `f.is<key_t>()` filtering (the
   pattern `scene::refresh_layers_order()`'s `"__layers_order__"` cache
   uses for its own bare-`int32_t`-valued collection), but every `dynamic`
   auto-carries a `CLASS` field whose *value* also happens to be a
   `key_t` -- so the type-only filter wrongly counted it as a channel
   entry too. Fixed by switching to numeric-index-only access
   (`dynamic::size()`/`operator[](size_t)`, scoped to the numeric-index
   subset of `fields_` by bison's own documented contract, which a named
   key like `CLASS` is never part of) -- `scene.cpp`'s own pattern happened
   to dodge this by filtering on `int32_t` instead, a type `CLASS` never
   holds, not because forEach+type-filter is safe in general.

`genie_input_tests` (28 tests) passes: `test_sdl_input_smoke.cpp` confirms
SDL3's keyboard/mouse/gamepad global-query APIs work headlessly with no
real device attached; `test_input_config.cpp` covers valid JSON/YAML
parsing (a Button and a composite Axis2D action, multiple maps in one
file) and every validation error path (missing/wrong-typed required
fields, unknown `kind`/`device`/`control`/`axis_role`, malformed JSON);
`test_input_manager.cpp` covers button edge detection (press/no-change/
release), the WASD Axis2D composite's Y-down resolution and its
undocumented-until-tested diagonal non-normalization, the same control
driving different actions in different concurrently-enabled maps, one
action fanning out to multiple channels, several maps enabled at once
resolving independently, the polling API, disable/re-enable-while-held,
and an end-to-end `load_action_maps()` run against a real file.

The full project (`genie_server`, `genie_client`, `genie_standalone`, the
`genie` app, and every other test target) builds clean against real
`sdl3_gpu`-disabled/`web_deferred`-disabled config
(`GENIE_ENABLE_SDL3_GPU=OFF`, `GENIE_ENABLE_WEB_DEFERRED=OFF` -- avoiding
this pass's need for a `glslc`/Vulkan software-rasterizer setup, since
verifying those two renderer backends' own build path is orthogonal to
this feature). The **full** test suite (`ctest`, 520 tests -- 492 from
§14.8's run plus this iteration's 28) passes except the same one §14.8
already documents: `HierarchyWindowTest.ReparentGoesThroughEditorManagersUndoStack`,
reconfirmed genuinely flaky here too (3 of 4 isolated re-runs passed) and
unrelated to input -- nothing in `src/editor/` was touched by this
iteration either.

## 16. Material shader system

### 16.1 Motivation & scope

`material_asset`'s `"shader"` field was an explicitly-documented inert
placeholder (§4/§12.1): every material rendered as an alpha-blended
textured quad in the forward path, or through one fixed pair of geometry/
lighting shaders in the deferred path, with no way to customize either.
This section wires up a real per-material shader system: a material can
reference a `shader_asset` whose declared parameters and textures are
bound to the material's own fields via **reflection** -- two new bison
attributes (`ShaderParam`/`ShaderTexture`) mark which fields on a
`material_asset` instance are shader inputs, the same `bison::attribute`/
`attr<T>()` extension point `DisplayName`/`Description`/`Category` already
use (no `extern/bison`/`extern/wish` change needed).

**Scope**: customizes only the deferred geometry pass's **fragment**
stage (§12) -- the vertex shader, vertex layout, and 3-color-target +
depth-stencil output contract stay fixed and shared by every material, so
a material shader's fragment source is compiled against (and must match
the varying interface of) the same built-in vertex shader every material
already uses. The shared lighting pass is unchanged. The forward render
path is unaffected (texture + tint only, same as today) -- `SDL_Renderer`'s
classic 2D API has no programmable shader stage at all (§12.1), the same
reason `normal_texture`/`depth_texture` were already deferred-only.

SDL3 GPU backend shaders ship as **pre-compiled SPIR-V** (the content
author runs `glslc` offline, exactly like the built-in geometry/lighting
shaders are compiled -- just per-asset instead of baked into the binary).
`web_deferred` backend shaders are hand-authored GLSL ES 300 source,
matching how the built-in `web_gbuffer_shaders.hpp` sources already work.
Neither path adds a new runtime dependency: genie never invokes a shader
compiler itself, at any point.

### 16.2 New bison attributes (`src/assets/shader_asset.hpp`)

`ShaderParam`/`ShaderTexture` -- pure-marker `bison::attribute` subclasses,
attached (`attr<ShaderParam>()`/`attr<ShaderTexture>()`) to every field
`material_asset::set_shader_name()` synthesizes onto a material instance
for the currently assigned shader's declared slots. Let render/tooling
code reflect "which fields on this object are shader inputs" without
hardcoding field names.

### 16.3 `shader_asset` + descriptors (`src/assets/shader_asset.hpp/.cpp`)

- `shader_param_desc` (`"ShaderParamDesc"`, no parent -- a plain data
  record, not an `asset`): `"name"` (string, also the field key synthesized
  on a material's `"shader_params"`), `"component_count"` (int32, 1-4 ->
  float/vec2/vec3/vec4), `"default_value"` (`vector<float>`, sized
  `component_count`), `"usage"` (int32 `ShaderParamUsage`, with an
  `attr<Enum>()` for display): `Custom` (authored on the material) or one
  of `Time`/`CameraPosition`/`ViewportSize`/`PrimaryLightPosition`/
  `PrimaryLightColor`/`PrimaryLightIntensity` (computed fresh each frame by
  the renderer from current scene/render state -- no material field is
  synthesized for these).
- `shader_texture_desc` (`"ShaderTextureDesc"`, no parent): `"name"` only.
  Every declared texture slot is an *additional* sampler, appended after a
  material's fixed `"texture"`/`"normal_texture"`/`"depth_texture"`
  (bindings 0-2, always sampled first, unconditionally -- see §16.6 for
  why this fixed-then-custom split is not just simplicity).
- `shader_asset` (`"ShaderAsset"`, parent `"Asset"_key`):
  `"fragment_spv_path"`/`"fragment_es300_path"` (string, paths relative to
  the manifest's own directory) plus `"params"`/`"textures"` (numeric-
  indexed arrays of the descriptors above, in binding order).
  `load_contents()` parses a small JSON manifest via bison's
  `extensions::from_json()`, resolving each referenced sub-path relative to
  the manifest's own containing directory (this asset kind has no access to
  the session's `wish::file_service`/resource_dir from within
  `load_contents()`'s single-resolved-path contract -- a local `".."`/
  absolute-path rejection substitutes for the full sandbox resolver other
  asset kinds get from `asset_manager`).

Example manifest:
```json
{
  "fragment_spv": "shaders/toon.frag.spv",
  "fragment_es300": "shaders/toon.frag.es300.glsl",
  "params": [
    {"name": "rim_power", "component_count": 1, "default_value": [2.0], "usage": "Custom"},
    {"name": "light_pos", "component_count": 3, "default_value": [0,0,0], "usage": "PrimaryLightPosition"}
  ],
  "textures": [
    {"name": "mask_tex"}
  ]
}
```

### 16.4 `material_asset` changes

`"shader"` (the inert `key_t` placeholder) became `"shader_name"` (string,
default `""`), resolved the same way `material_component::"material_name"`
resolves to a `material_asset` (`resolved_shader(asset_manager&)`,
find()-based, cached). `set_shader_name(name, asset_manager&)` -- unlike
`material_component::set_material_name()` -- resolves and rebuilds
synchronously, since the Inspector needs the new field shape immediately,
not lazily next frame.

Two further instance-only fields, deliberately **not** declared on the
registered class prototype, are synthesized/kept in sync by
`resolved_shader()`/`set_shader_name()` -> `rebuild_shader_bindings()`:
- `"shader_params"` (`dynamic_ptr` to an anonymous `dynamic`) -- one field
  per `Custom`-usage `shader_param_desc` slot, tagged `attr<ShaderParam>()`.
- `"shader_textures"` (`dynamic_ptr` to an anonymous `dynamic`) -- one
  `dynamic_ptr` field per declared `shader_texture_desc` slot, tagged
  `attr<ShaderTexture>()`.

`rebuild_shader_bindings()` replaces both **wholesale** on every shader
change (or when a still-loading shader's `"state"` transitions to
`"loaded"`, picking up its now-parsed `"params"`/`"textures"`) rather than
patching individual fields -- bison has no named-field erase (`dynamic`
only exposes numeric-index `erase(size_t)`), so removing stale fields from
a previous shader isn't otherwise possible. Same-named, same-shaped values
are carried forward from the old sub-object into the new one, so both a
user picking a different shader in the editor and a scene freshly
deserialized from disk (whose `"shader_params"` already holds saved
authored values) land on the same code path.

### 16.5 Rendering (`src/imgui/genie_ui_renderer.cpp`)

`render_viewport_deferred()`'s light-collection walk (`gpu_lighting_uniforms`)
moved earlier, before the geometry pass, so a `PrimaryLight*`-usage shader
parameter can read the scene's first light while building each object's
uniform buffer -- the same walk still feeds the lighting pass afterward
unchanged, just computed once instead of twice.

Per mesh cell: `material_asset::resolved_shader()` resolves the material's
shader (`nullptr` falls straight back to the untouched built-in fixed
pipeline/3-texture binding, zero behavior change for every scene predating
this feature). If present:
- `material_geometry_pipeline_desc(shader)` = `geometry_pipeline_desc()`
  with its fragment stage swapped for the shader's (only for whichever
  backend the shader actually supplies a usable stage for -- a web-only or
  sdl3-only shader falls back to the built-in fragment shader on the
  backend it doesn't cover), plus `sampler_count`/`uniform_buffer_size` set
  from the shader's declared textures/params. `create_gpu_pipeline()` on
  both `sdl3_gpu_renderer`/`web_deferred_renderer` already content-hashes
  the shader bytecode for its cache key (§12.5) -- no cache-layer change
  needed on either backend.
- `build_geometry_textures()` builds `draw_gpu()`'s `textures` vector:
  albedo/normal/depth first (bindings 0-2, always, identical to the
  no-shader path), then one entry per declared `shader_texture_desc`
  (bindings 3+), resolved from `"shader_textures"`.
- `pack_geometry_uniforms()` packs the shader's declared `"params"` into a
  std140-layout byte buffer (`Custom` reads `"shader_params"`; every other
  usage computed fresh from camera/viewport/the collected primary light) --
  a material's fragment shader source is expected to declare its uniform
  block members in the same order/types as this list, the same hand-kept-
  in-sync std140 contract §12.8 already documents for the existing
  lighting uniform struct.

**No interface changes** to `deferred_renderer.hpp`, `sdl3_gpu_renderer.*`,
or `web_deferred_renderer.*` -- `create_gpu_pipeline()`/`draw_gpu()`
already accepted arbitrary per-call shader bytecode/source and uniform
bytes; only `genie_ui_renderer.cpp`'s call sites changed.

### 16.6 `web_deferred_renderer` is fixed-function -- a real, documented limit

Direct inspection of `web_deferred_renderer.cpp` and its browser client
(`resources/embedded/web_deferred/client.js`) found that `create_gpu_pipeline()`
there disambiguates pipelines only by `pipeline_kind` (`geometry` vs
`lighting`, from `color_target_count`), **ignoring the actual shader
bytecode/source entirely** -- the JS client compiles exactly one
`geometryProgram`/`lightingProgram` at startup and always uses it,
regardless of what `gpu_shader_desc` a given `create_gpu_pipeline()` call
carried. There is no dynamic per-material shader compilation on the web
backend today.

Consequence: **a material's custom fragment logic (and any `"params"`
values -- the wire protocol doesn't even carry uniform bytes for a
`GEOMETRY_DRAW` message, only `LIGHTING_DRAW`) has no visual effect on
`web_deferred`**; it always renders through the built-in fixed geometry
shader there. This is why §16.3's texture model is "fixed three, then
appended" rather than letting a shader freely reorder/omit
albedo/normal/depth: the JS client always binds `texture_ids[0..2]` as
albedo/normal/depth no matter what a pipeline was created with, so
reordering or dropping them would silently corrupt rendering on web,
whereas appending strictly after them keeps every material's baseline
appearance correct on both backends even where the shader itself only
takes effect on `sdl3_gpu_renderer`. Bringing genuine per-material shaders
to `web_deferred` needs real JS-side work (dynamic WebGL2 program
compilation, a wire-protocol extension to carry shader source and geometry-
pass uniform bytes) -- not implemented this iteration, flagged here rather
than silently shipping a backend-inconsistent feature.

### 16.7 Editor: materials become actually editable

Closes a gap §12.3 left open: "the Inspector never drills into a
referenced asset" -- `material_asset::"texture"` (and everything else on a
material) had no reachable editing UI in the shipped app, confirmed there
by a real build/run pass, because `inspector_window::build_component_section()`
only ever enumerated fields on the *attached component's own* class
prototype, and `MaterialComponent` itself only has a plain string
`"material_name"` field (no `dynamic_ptr` for the existing drag-and-drop
machinery to hang off of).

`build_component_section()` now special-cases a `MaterialComponent`
section: after its `"material_name"` field, if the name resolves to a
`material_asset` via `asset_manager`, `build_material_fields()` renders
that asset's own fields inline -- its fixed `MaterialAsset`-prototype
fields (`texture`/`normal_texture`/`depth_texture`/`r`/`g`/`b`/`a`/
`shader_name`, via the same `proto->forEach` pattern components use) *and*
its `"shader_params"`/`"shader_textures"` instance fields (instance-level
`forEach`, since those are anonymous non-schema objects with no
prototype). A `shader_params` entry (`std::vector<float>`) has no
dedicated `wish` widget, so it's edited as a comma-separated string
(`floats_to_text()`/`text_to_floats()`) in a plain `InputText`.

Two new `editor_command` subclasses back these edits:
- `set_asset_field_command` -- parallels `set_field_command`, but
  addresses its target by `(asset_class, asset_name)` resolved through
  `asset_manager::find()` each time, not by `object_ref` (an asset is not
  part of any one object's tree -- it may be referenced by several
  `material_component`s at once). An optional `nested_field` drills into
  `"shader_params"`/`"shader_textures"` for a param/texture edit.
- `set_material_shader_command` -- specifically for `"shader_name"`: a raw
  `set_asset_field_command` write would leave `material_asset`'s resolved-
  shader cache pointed at the old shader and never rebuild
  `"shader_params"`/`"shader_textures"`, so this calls
  `material_asset::set_shader_name()` instead (mirrors why the transform
  gizmo's own drag commands call `PoseComponent`'s dedicated setters rather
  than `set_field_command`, §11).

Both are exercised through the same undo/redo `editor_manager::execute()`
path every other command uses; drag-and-drop asset assignment onto a
material's texture fields (and its shader's custom texture slots) reuses
the existing `"GenieAsset"` drag/drop convention (§12's Asset window work)
unchanged, just routed to `set_asset_field_command` instead of
`set_field_command`.

---

## 17. Asset toolchains & processor

### 17.1 Motivation & scope

§16.1 flagged the shader system's own bootstrap as manual: a content
author runs `glslc` offline and hand-checks-in the compiled `.spv` plus a
hand-written `.shader.json` manifest next to it (exactly what
`resources/shaders/demo_tint.frag.spv`/`demo_tint.shader.json` were before
this section). This section replaces that manual step with a general,
extensible **build-time asset pipeline**: source content lives under a new
top-level `assets/` directory (sibling of `resources/`, `src/` -- *not*
`src/assets`, which is already genie's engine source directory for the
asset-*loading* system, `asset.hpp`/`asset_manager.cpp`/`shader_asset.cpp`;
this collision was caught and resolved with the project owner before
implementation), each asset carries a `.meta` JSON file naming which
**toolchain** bakes it and its source file(s), and a new **asset
processor** (`src/toolchains/`, exposed as the `genie_asset_processor` CLI
tool) scans that tree, bakes anything stale via a thread pool, and writes
the result into `resources/` -- the same directory the engine already
reads from at runtime (`asset_manager`, `install_demo_shaders()` in
`app/main.cpp`), completely unchanged from the engine's point of view.

CMake runs the processor automatically on every `cmake --build` (a `genie_assets`
`ALL` target `genie` depends on); it's equally usable by hand
(`genie_asset_processor --assets_dir=assets --output_dir=resources`) while
iterating on asset content without a full engine rebuild. As a proof of
concept, this section ships exactly one toolchain -- `"shader"`, replacing
§16's manual `glslc` step -- but the interface is intentionally
asset-kind-agnostic; a future texture/mesh/audio toolchain is just another
registered `toolchain` implementation.

### 17.2 `.meta` schema (`src/toolchains/asset_meta.hpp/.cpp`)

Plain JSON, parsed via `bison::extensions::from_json` -- the same helper
`shader_asset.cpp` already uses, so this pipeline adds no new JSON
dependency:

```json
{
  "toolchain": "shader",
  "sources": [
    { "role": "fragment", "path": "demo_tint.frag.glsl" }
  ],
  "output_name": "demo_tint",
  "shader_params": [
    { "name": "rim_power", "component_count": 1, "default_value": [0.6], "usage": "Custom" }
  ],
  "shader_textures": []
}
```

- `"toolchain"` (string, required) -- the registered `toolchain::name()`
  that bakes this asset.
- `"sources"` (array of `{"role", "path"}` objects, required, >=1 entry) --
  `path` is relative to the `.meta` file's own directory. **Deliberately an
  array of role-tagged objects, not a JSON object keyed by role name**:
  `bison::key_t` is a one-way FNV hash (`bison_common.hpp`'s `_key_t`), so a
  JSON *object key* read at parse time can't be turned back into a string
  later without registering it via the `_rkey` literal -- but a JSON
  *string value* (`"role": "fragment"`) round-trips through a bison field
  exactly, no registration needed. This mirrors `shader_asset.cpp`'s own
  `"params"`/`"textures"` arrays-of-descriptor-objects, and the same reason
  drives the cache format in §17.4 below.
- `"output_name"` (string, optional) -- base filename baked outputs are
  named after; defaults to the `.meta` file's own stem (`demo_tint.meta` ->
  `demo_tint`).
- Everything else is toolchain-specific and passed through untouched as the
  full parsed `bison::dynamic_ptr` (`asset_meta::raw`) -- e.g. the shader
  toolchain's own `"shader_params"`/`"shader_textures"`, read directly by
  `get_as<T>()`/`findField<T>()` the same way `shader_asset.cpp` already
  reads arbitrary named fields off a parsed manifest. No generic
  schema is needed for toolchain-specific data.

### 17.3 `toolchain` interface (`src/toolchains/toolchain.hpp/.cpp`)

```cpp
struct toolchain_input {
  std::string output_name;
  bison::dynamic_ptr meta;                                          // full parsed .meta
  std::unordered_map<std::string, std::filesystem::path> sources;   // role -> resolved absolute path
  std::filesystem::path output_dir;                                 // already exists
};

class toolchain {
 public:
  virtual std::string name() const = 0;
  virtual bool process(const toolchain_input&, std::vector<std::filesystem::path>& outputs,
                        std::string& error) const = 0;
};
```

`asset_processor` resolves and validates every declared source path (same
absolute/`".."` sandboxing `shader_asset.cpp`'s own
`is_safe_relative_path()` does) *before* building `toolchain_input`, so a
`toolchain` only ever sees existing, already-safe paths -- it never touches
`.meta` parsing or path resolution itself. `process()` is `const` and must
be safe to call concurrently on the same instance from multiple threads:
`asset_processor` dispatches every stale asset's `process()` call onto its
own `thread_pool`, and two unrelated assets using the same registered
toolchain (e.g. two `.meta` files both naming `"shader"`) run genuinely in
parallel. `toolchain_registry` (`toolchain_registry.hpp/.cpp`) is a plain
`std::unordered_map<std::string, toolchain_ptr>` -- registration happens
once, single-threaded, at startup (CLI `main()`, or a test) before
`asset_processor::run()`'s single-threaded scanning loop ever calls
`find()`, so it needs no lock of its own.

### 17.4 `asset_processor` (`src/toolchains/asset_processor.hpp/.cpp`) -- staleness & caching

The task's explicit requirement -- decide whether an asset needs
reprocessing by considering *both* the `.meta` file and every source file
it references -- is implemented as a persisted, per-`.meta` **signature**:
an FNV-1a hash combining every tracked file's `last_write_time` + size, the
`.meta` file first then each declared source in declaration order. The
signature (plus the list of output files that bake produced) is persisted
at `<output_dir>/.genie_asset_cache.json`:

```json
{
  "entries": [
    {"meta_path": "shaders/demo_tint.meta", "signature": "b2aaed31bcd5796e",
     "outputs": ["shaders/demo_tint.frag.spv", "shaders/demo_tint.shader.json"]}
  ]
}
```

Two deliberate departures from "just serialize a `dynamic` with
`bison::extensions::to_json()`", both discovered while implementing this
cache (and the shader toolchain's own output manifest, §17.5):

- **Array of objects, not an object keyed by path** -- same reasoning as
  `"sources"` in §17.2: a cache key is an arbitrary file path string, so it
  has to be a field *value* (`"meta_path"`), not a *key*.
- **`signature` is a string, not a JSON number** -- `bison.cpp`'s
  `from_json_object()` always narrows a JSON integer to `int32_t`
  regardless of the source value's actual width (the same pitfall
  `shader_asset.cpp`'s `read_float_array()` comment flags for
  all-integer-valued float arrays), so a 64-bit signature would silently
  truncate on read-back if stored as a number. Encoding it as a hex string
  sidesteps the truncation entirely.
- A third, related discovery: `bison::extensions::to_json()` **always**
  renders a `dynamic` as a JSON *object*, even one built numeric-indexed
  like an array (`bison.cpp`'s `dynamic_to_json()` doc comment: "numeric-
  indexed fields are keyed by their resolved index name, not rendered as a
  JSON array"), and resolves field names through the global `_rkey`/
  `DisplayName` registry (`build_display_dict()`) -- entirely wrong for a
  fixed on-disk schema a later run needs to parse back byte-for-byte the
  same way. Both the cache file and the shader toolchain's manifest
  (§17.5) are therefore **hand-written JSON text** (`json_write.hpp`'s
  `json_escape()`/`json_string()`, the only piece small and duplicated
  enough between the two to share), with values still read out of the
  parsed `.meta`'s `bison::dynamic` via ordinary hash-keyed `get_as<T>()`/
  `findField<T>()` -- reading was never the problem, only writing back out
  as JSON *text* was.

A cached entry is stale (and the asset reprocessed) when: no entry exists
for this `.meta`, the signature differs, `--force` was passed, or any of
the entry's own previously-recorded output files no longer exists on disk
(covers a baked file being deleted or edited by hand out from under the
cache).

`run()`: create `output_dir`, load the cache (a missing/corrupt cache is
silently treated as empty -- safe, everything just reprocesses once),
recursively scan `assets_dir` for `*.meta` files (sorted, for a
deterministic result order), then for each one: parse + resolve + validate
sources on the calling thread, decide staleness against a
`bison::synchronized<cache_map>` (see §17.5 on why `synchronized<T>` here,
not a raw mutex), and either record an immediate result (parse/validation
error, or already up to date -- no thread dispatch needed) or
`thread_pool::enqueue()` a task that calls `toolchain::process()` and
updates the shared cache. `results` (one `asset_process_result` slot per
discovered `.meta`, pre-sized before any dispatch) needs no lock at all:
each index is written by at most one task, so there is no shared memory
location for two threads to race on -- the same reasoning
`asset_manager.hpp`'s own comments already use for its lock-free-by-
construction members. After `thread_pool::wait_idle()`, cache entries for
`.meta` files that no longer exist are pruned and the cache is persisted.

### 17.5 `thread_pool` (`src/toolchains/thread_pool.hpp/.cpp`)

A fixed-size worker pool draining a shared task queue. Uses
`bison::synchronized<T>` (`bison_sync.hpp`) for its shared state (task
queue, pending-task count, stop flag) rather than a raw
`std::mutex`/`std::condition_variable` pair, per explicit project-owner
direction for this feature -- `synchronized<T>` makes every read/write of
that state go through an explicit `.rlock()`/`.wlock()`/`wait()`/
`withWLock()`, so the lock scope can't be accidentally widened or forgotten
the way it can with a bare mutex, and it comes with its own condition
variable (`wait(pred)`/`notify_one()`/`notify_all()`), so no separate one
is needed. The same `synchronized<T>` choice covers `asset_processor`'s
staleness cache (§17.4), the other genuinely-concurrently-mutated state in
this feature; `toolchain_registry`'s map is genuinely single-threaded-
access (§17.3) and needs no synchronization at all.

A worker's dequeue is folded directly into `synchronized::wait()`'s
predicate, so "check for a task" and "take it" are one atomic step (the
predicate always runs under `state_`'s lock):

```cpp
state_.wait([&](state& s) {
  if (!s.tasks.empty()) { task = std::move(s.tasks.front()); s.tasks.pop(); return true; }
  return s.stop; // only stop once the queue is drained -- queued work still runs first
});
```

`wait_idle()` (`asset_processor`'s dispatch barrier) is
`state_.wait([](state& s) { return s.pending == 0; })` -- workers and
`wait_idle()` callers share one `synchronized`'s condition variable, so
each side's own predicate is simply re-checked (and, if false, re-slept)
independently on every wake, the standard `wait(pred)` idiom for coexisting
predicates on one cv.

### 17.6 `shader_toolchain` (`src/toolchains/shader_toolchain.hpp/.cpp`) -- proof of concept

Registered as `"shader"`. Requires a `"fragment"` source role (GLSL source,
compiled via `glslc -fshader-stage=fragment ... -o <output_name>.frag.spv`
-- `std::system()`, quoted arguments, checked for a nonzero exit code or a
missing/empty output file); an optional `"fragment_es300"` role (hand-
authored GLSL ES 300 source for `web_deferred_renderer`) is copied through
verbatim, exactly like §16.1's browser-side story -- genie never compiles
that stage itself, at any point. Writes `<output_name>.shader.json` in
precisely the shape `shader_asset::load_contents()` already expects
(`"fragment_spv"`/`"fragment_es300"`/`"params"`/`"textures"`, the last two
copied straight from the `.meta`'s own `"shader_params"`/`"shader_textures"`
-- both already the same field shape `shader_asset.cpp`'s
`populate_params()`/`populate_textures()` parse, since both are produced by
the same generic `from_json` machinery). See §17.4's third bullet for why
this manifest is hand-written JSON text rather than routed through
`bison::extensions::to_json()`.

The existing demo shader (§16's `resources/shaders/demo_tint.*`) is this
toolchain's worked example: `assets/shaders/demo_tint.frag.glsl` (the
original GLSL source, moved) plus a new `assets/shaders/demo_tint.meta`
replace the hand-compiled, hand-checked-in
`demo_tint.frag.spv`/`demo_tint.shader.json` pair, which are now
build-generated (`.gitignore`d) instead of committed.
`app/main.cpp`'s `install_demo_shaders()` needed **no changes** -- it
already copies from the same `resources/shaders/demo_tint.{frag.spv,shader.json}`
paths the build now (re)generates in place of a human running `glslc` by
hand.

### 17.7 CLI & CMake integration

`genie_asset_processor` (`tools/asset_processor/main.cpp`, gflags-based
like `app/main.cpp`): `--assets_dir`/`--output_dir` (default `assets`/
`resources`), `--jobs` (default hardware concurrency), `--force`, `--glslc`
(defaults to a `GENIE_GLSLC_PATH` compile definition baked in from CMake's
own `find_program(glslc)`, mirroring `cmake/CompileShader.cmake`'s
identical call -- soft/optional here, unlike that file's `FATAL_ERROR`,
since this tool must still build on a machine with no shader assets and no
`glslc`). Prints one line per baked/failed asset plus a final summary and
exits nonzero on any failure, so a broken shader fails the build loudly
instead of silently shipping stale/missing `resources/`.

`genie_toolchains` (`src/CMakeLists.txt`) is a `STATIC` library
deliberately independent of `wish`/`genie_server` -- only linking `bison`
(for `.meta`/cache JSON, exactly like `shader_asset.cpp`'s own dependency),
matching how `genie_math`/`genie_math_dynamic` are already their own small
independent targets in the same file. Since it (unlike `genie_math_dynamic`,
an *interface*-only library whose one bison-dependent header is only ever
actually compiled from within a `genie_server` translation unit that
already has `wish_server`'s bison-root include path) compiles real
`.cpp` files of its own, it needs `extern/wish/extern/bison` on its *own*
public include path for `"src/bison/bison_object.hpp"`-style includes to
resolve, since it never links `wish_server`/`wish_client` to inherit that
path transitively. The top-level `CMakeLists.txt` adds an always-run
`genie_assets` `ALL` target (`genie_asset_processor --assets_dir=assets
--output_dir=resources`) that `app/CMakeLists.txt`'s `genie` target depends
on -- cheap on an unchanged tree since the processor's own cache (§17.4)
skips already-up-to-date assets.

### 17.8 Testing (`src/toolchains/tests/`, `genie_toolchains_tests`)

Wired in directly against `genie_toolchains` (like
`src/math/tests/CMakeLists.txt`'s `genie_math_tests`), not through
`tests/CMakeLists.txt`'s `genie_add_test` macro (which links
`genie_engine`, pulling in all of wish/SDL3/box2d/miniaudio --
unnecessary and undesired for a target that deliberately avoids that
dependency). `test_support.hpp`'s `fake_toolchain` (records a call count,
optionally configurable to fail, writes a marker file) lets
`asset_processor`/`toolchain_registry` tests exercise real scanning/
caching/thread-pool dispatch without needing `glslc` installed;
`test_shader_toolchain.cpp` is the one file that does need it, and
`GTEST_SKIP()`s cleanly when it isn't found on `PATH` rather than failing
CI on an environment without it. Coverage: `.meta` parsing (valid/every
required-field-missing shape); the thread pool (every task runs exactly
once, `wait_idle()` genuinely blocks until work is *done* not just
dequeued, the destructor drains a still-queued task before joining); the
registry (register/find/replace); the processor's full staleness matrix
(fresh asset, up-to-date skip, source-touch reprocess, meta-touch
reprocess, deleted-output reprocess despite an unchanged signature,
`--force`, unknown toolchain, missing source, two independent assets both
processed, empty/missing `assets_dir`); and the shader toolchain itself
against a real `glslc` (valid compile + manifest round-trip through the
same JSON parsing `shader_asset` uses, ES300 passthrough, missing-role and
invalid-GLSL failure paths leaving no partial `.spv` behind).

## 18. Texture atlases & draw-call batching

### 18.1 Motivation & scope

§12.6 flagged the deferred geometry pass's per-quad `draw_gpu()` call as "one
draw call per quad in v1 -- batching ... is a follow-on perf optimization,"
and the forward path has the same problem for a different reason: every
object with its own PNG forces its own texture-sampler bind, which also
defeats ImGui's own same-texture `ImDrawCmd` merging. Both are addressed
together, because the second only pays off once the first exists -- there's
nothing to batch across if every object legitimately uses a different
texture. This section adds a second toolchain (§17's pipeline, now proven
out by the shader toolchain) that packs many small per-object images into a
few large **texture atlas** pages, and changes both render paths to group
quads by resolved GPU state and submit one draw per group.

### 18.2 `"texture_atlas"` toolchain (`src/toolchains/texture_atlas_toolchain.hpp/.cpp`)

Registered alongside `"shader"`, same `toolchain::process()` shape. Its one
`"sources"` entry names a **directory** of loose source PNGs, not a single
file -- the one place this section extends the toolchain framework itself:
`asset_processor.cpp`'s `compute_signature()` now special-cases a tracked
path that `is_directory()`, hashing a sorted `(relative name, mtime, size)`
listing of everything inside instead of calling `file_size()` on the
directory itself (undefined behavior there) -- a generic extension any
future whole-folder-baking toolchain benefits from, not an atlas-specific
special case.

**Naming convention.** Each source file is named
`<base>_<channel>[_<anim>_<frame>]`, where `channel` is the first token
matching `{color, albedo, normal, depth}` (`color`/`albedo` are the same
channel) scanning left to right -- e.g. `chair_color.png`,
`chair_normal.png`, `enemy_color_attack_01.png`. `parse_atlas_image_name()`
is a small, independently unit-tested pure function; every source file
sharing a `(base, anim, frame)` tuple is one **logical image**, and only its
albedo/color file is required -- a logical image with no albedo is a
toolchain error, matching how a `material_asset` with no image behaves
already. `anim`/`frame` are recorded in the manifest but not yet played back
-- this section only needed the naming/manifest shape to not have to be
revisited when animated-texture playback is eventually built.

**Packing.** Vendors `stb_rect_pack.h`/`stb_image.h`/`stb_image_write.h`/
`stb_image_resize2.h` from `extern/wish/extern/stb` (no duplicate copy) via
one `src/toolchains/stb_impl.cpp` translation unit defining every
`STB_*_IMPLEMENTATION` macro once, linked `PRIVATE` into `genie_toolchains`.
`stbrp_pack_rects()` packs every logical image's pixel size (from its
albedo file) largest-first, opening additional `page_size × page_size`
pages as needed. **The same packed rect is reused for every channel of a
logical image** -- this is what makes albedo/normal/depth UV-identical per
material, and is the actual point of packing against albedo sizes once
rather than per-channel: a channel image whose own pixel dimensions don't
match its logical image's albedo size is resampled into that rect via
`stbir_resize_uint8_linear()` rather than rejected (the real demo content
this shipped with -- large albedo textures paired with small hand-authored
normal maps -- needed this; an exact-match requirement would have blocked
migrating it). A channel with no contributing image anywhere in the atlas
gets no page file at all.

Outputs, all `.gitignore`d like the shader toolchain's `.spv`s: `<name>
.albedo.<n>.png`/`.normal.<n>.png`/`.depth.<n>.png` (packed pages),
`<name>.thumbnails/<image>.png` (a small downscaled crop per logical image,
so the Asset window (§18.4) never has to sample a sub-rect out of a shared
page for a preview), and `<name>.atlas` -- hand-written JSON (not routed
through `bison::extensions::to_json()`, same rationale as §17.2's `.meta`
schema: pixel rects, not pre-divided UVs, so no float-precision choice gets
baked into the file format):

```json
{
  "page_size": 4096,
  "channels": { "albedo": 1, "normal": 1, "depth": 0 },
  "images": {
    "chair": { "page": 0, "x": 0, "y": 0, "w": 128, "h": 128 }
  }
}
```

### 18.3 Runtime: `atlas_asset` + `material_asset::"image"`

`atlas_asset` (`src/assets/atlas_asset.hpp/.cpp`) is a new `asset` subclass,
registered `"AtlasAsset"`. `load_contents()` parses the `.atlas` JSON on
`asset_manager`'s background worker (same "index only, no pixels touched
here" discipline `texture_asset::load_contents()` follows) into
`page_size`, a per-channel page count, and a `name -> {page, normalized uv}`
map -- UVs computed once at parse time from the manifest's pixel rects.
Page *textures* are resolved lazily on the render thread, exactly like
`resolve_texture()` already resolves a `texture_asset`'s single texture,
but keyed by `(channel, page index)` via a small per-instance cache on the
`atlas_asset` itself (`resolve_atlas_page_texture()`,
`genie_ui_renderer.cpp`) rather than through another `texture_asset`
wrapper -- an atlas page has no standalone on-disk asset identity a
material would reference directly.

`material_asset` (`src/assets/material_asset.hpp/.cpp`) had its
`"texture"`/`"normal_texture"`/`"depth_texture"` `dynamic_ptr` fields
**removed outright** (no backward-compat shim -- every construction site,
including `app/main.cpp`'s demo scene, was migrated in the same change) and
replaced with a single `"image"` `std::string` field:
`"<sandbox-relative atlas path>#<image name>"`
(`split_atlas_reference()`), the same "name, not a `dynamic_ptr`" shape
`"material_name"`/`"shader_name"` already use so that two materials
referencing the same atlas image share the *atlas's* one cached instance.
`resolved_atlas(asset_manager&)` follows `resolved_shader()`'s existing
lazy-cache-invalidate-on-name-change pattern (cache keyed by the `"image"`
string, torn down and re-`load()`ed when `set_image()` changes it); unlike
`resolved_shader()`, it calls `asset_manager::load()` rather than `find()`,
since (unlike a shader, which the material's own containing scene has
almost always already triggered a load for by the time a material needs
it) an atlas may never have been referenced by anything else yet.
`shader_textures`/`shader_params` (§16's per-shader custom slots) are
untouched -- they still reference plain `texture_asset`s; this section only
touches the fixed albedo/normal/depth path.

### 18.4 Editor integration

**Asset window** (`src/editor/asset_window.hpp/.cpp`): `refresh_from_disk()`
now runs a first pass that finds every `*.atlas` file, parses it, and turns
each contained logical image into its own tile -- `drag_class = "AtlasImage"`
(distinct from `"TextureAsset"`, so the Inspector's drop handler can tell
"assign a whole `texture_asset`" apart from "write an `atlas#name`
string"), payload `"<atlas path>#<image name>"`, thumbnail pointed at the
toolchain's own per-image crop (§18.2) rather than a shared page. The
atlas's own page/thumbnail files are excluded from the ordinary flat
listing -- they're atlas-internal data, not independently browsable assets.
No collapse/expand tree widget, mirroring §9's "flat list, not a real
tree" choice for component sections: a `Label` header row per atlas
followed inline by its image tiles in the same flat grid.

**Inspector** (`src/editor/inspector_window.hpp/.cpp`):
`build_material_fields()`'s three `is<dynamic_ptr>()` texture branches
disappeared for free (those fields no longer exist on the prototype). A new
`is_image_field` special case, parallel to the existing `is_shader_name`
one, renders the `"image"` field as a drop-target `Button` (not a plain
`InputText` -- a `#`-composite reference should be drag-assigned, not
hand-typed) showing `"Current: <ref or (none)>"`, tracked in
`material_image_widgets_`. Dropping an `"AtlasImage"`-class payload commits
through a new `set_material_image_command` (`editor_command.hpp/.cpp`,
mirrors `set_material_shader_command`) rather than the generic
`set_asset_field_command` used for other asset fields -- only
`material_asset::set_image()` invalidates the resolved-atlas cache, the
same reason `"shader_name"` gets its own dedicated command instead of the
generic one.

### 18.5 Draw-call batching (`genie_ui_renderer.cpp`)

**Forward path** (`render_viewport_forward()`). ImGui already merges
consecutive `AddImageQuad()` calls sharing one texture into a single
`ImDrawCmd` -- not a new assumption, confirmed existing behavior. Today's
per-layer quad-tree query order is arbitrary with respect to texture, so
merging rarely spanned more than a couple of adjacent cells. Fix: **within
each layer** (layer order itself stays back-to-front -- layers are still
the real compositing boundary here, no depth buffer exists in forward
mode), collect the query result into resolved per-cell draw data, UV
computed as a lerp *within* the resolved atlas image's sub-rect rather than
against the full `0..1` range, `std::stable_sort` by resolved albedo
texture id, then emit the existing `AddImageQuad()` calls in that order.
Objects within one layer already have "no particular guaranteed order" per
§5 -- reordering by texture is consistent with that existing contract.

**Deferred path** (`render_viewport_deferred()`) -- the real batching win,
and the one §12.6 called out by name, needing **no interface change**:
`deferred_capable_renderer::draw_gpu()` already accepted an arbitrary
vertex/index count, it was only ever *called* one quad at a time. A
`geometry_batch_key` (pipeline id + resolved texture ids + uniform bytes,
FNV-1a hashed the same way `sdl3_gpu_renderer.cpp`'s own pipeline cache
already hashes content) accumulates every visible quad's 4 vertices/6
indices into a shared `geometry_batch` instead of calling `draw_gpu()`
per-quad; `append_geometry_quad()` starts a new chunk of the same key once
appending would exceed the 16-bit index limit (`kMaxQuadsPerBatch =
16000`). Because the deferred path's overlap correctness comes from a real
depth test (`gl_FragDepth`, §12.6) rather than draw order, quads can be
freely reordered and merged **across layers**, not just within one -- a
strictly larger batching opportunity than the forward path gets. After the
full scene walk, one `draw_gpu()` call is issued per accumulated batch
instead of per quad. Since `web_deferred_renderer`'s `draw_gpu()` override
already forwards the same generic `vertices`/`indices` vectors straight
into `encode_geometry_draw()`, this collapses the web backend's per-quad
`GEOMETRY_DRAW` WebSocket messages into one-per-batch too, with no changes
needed in `web_deferred_renderer.cpp`/`web_gbuffer_protocol.*`.

Per-vertex tint in the deferred path and true GPU instancing
(`instance_count` stays `1`) remain out of scope, same as before this
section -- a shared vertex buffer per batch already collapses the
bottleneck this section targeted (draw-call count, i.e. distinct GPU
states), not per-vertex bandwidth.

### 18.6 Demo content migration

`app/main.cpp`'s demo scene builder moved its source images into
`assets/textures/demo/` (`_color`/`_normal`/`_depth` suffixes) plus a
`demo.meta` (`"toolchain": "texture_atlas"`), and now calls
`material_asset::set_image("textures/demo.atlas#<name>", ...)` instead of
constructing `texture_asset` instances by hand. The deferred-lighting demo
pair (tint/normal/depth showcase) was given its own dedicated atlas images
(`Tree`/`Character`/`Shaded`), decoupled from the flat grid icons
(`Genie`/`Bison`/`Wish`/`BinaryDice`, albedo-only) -- reusing one set of
images for both was tried first and produced a visually-black quad for one
grid icon, root-caused (via direct atlas-page pixel inspection and
per-quad-vs-batched A/B testing, ruling out both the atlas UV math and the
batching change itself) to the grid icon inheriting lighting-oriented
normal-map data never designed for its own world position, not a bug in
this section's atlas/batching code.

## 19. Animated mesh components (animated textures)

### 19.1 Motivation & scope

§18.2 already introduced the `<base>_<channel>[_<anim>_<frame>]` naming
convention and recorded each frame's `"anim"`/`"frame"` metadata in the
`.atlas` manifest, "not yet played back." This section closes that gap:
`animated_mesh_component` selects one of an atlas's animations and plays it
back frame-by-frame at an authored rate, looping or for a fixed number of
iterations, notifying both the owning object and `event_manager` when
playback starts and ends.

### 19.2 `atlas_asset` animation queries

`atlas_image_entry` gained two fields, populated from the manifest's
optional `"anim"`/`"frame"` per-image keys: `anim` (`"<base_name>_<anim
name>"`, e.g. `"enemy_attack"`) and `frame` (its numeric suffix). Two new
read-only queries built on top: `animation_names(base_name)` (every
distinct animation suffix found for a base image, e.g. `{"attack",
"walk"}`) and `animation_frame_names(base_name, animation_name)` (that
animation's frames, sorted by frame number ascending) -- the exact sequence
`animation_manager` plays back and the Inspector's dropdown lists.

### 19.3 `animated_mesh_component` + `animation_manager`

`animated_mesh_component` (`src/scene/animated_mesh_component.hpp/.cpp`)
attaches alongside a plain `mesh_component` the same way `material_component`
does (`"MeshComponent"` still supplies the quad/grid geometry), but is
otherwise self-contained: an `"image"` reference (`"<atlas path>#<base
name>"`, `atlas_asset.hpp`'s `split_atlas_reference()`), a selected
`"animation"`, `"frame_rate"`, `"loop"`/`"iterations"`, a `"playing"`
toggle, and its own `"r"`/`"g"`/`"b"`/`"a"` tint -- it resolves its own
`atlas_asset` (mirrors `material_asset::resolved_atlas()`) rather than
going through a shared, name-cached `material_asset`, since per-object
animation playback state can't be a property of an asset two unrelated
objects might legitimately share.

Following `physics_manager`/`trigger_component`'s "component holds zero
live engine state" convention, `animated_mesh_component` stores no current
frame index or elapsed time. `animation_manager` (`src/animation/
animation_manager.hpp/.cpp`, a new per-session singleton alongside
`asset_manager`/.../`physics_manager`, reachable as
`genie::context::animation_manager`) owns that live state instead, in an
id-keyed map exactly like `physics_manager`'s tracked bodies or
`audio_manager`'s live sources. `tick(scene&)` walks every
`AnimatedMeshComponent` in the scene once per `Viewport` render and, for
each: detects an `"animation"` change (or a freshly-tracked object) and
restarts from frame 0; if `"playing"`, advances an elapsed-time accumulator
by wall-clock dt and steps the frame index by however many
`1/"frame_rate"` periods elapsed, wrapping (loop) or counting towards
`"iterations"` (non-loop) each time it overruns the frame count. A
non-looping animation that completes its iterations holds its last frame
(`"finished"`) and stops advancing until `"animation"` changes again.
`debug_step(scene&, float dt_seconds)` bypasses the wall-clock accumulator
for deterministic tests, mirroring `physics_manager::debug_step()`.

**Notifications.** On both a (re)start and a non-looping finish,
`animation_manager` calls `on_animation_start`/`on_animation_end` directly
on the owning object (`params["animation"]`, plain `bison::dynamic::call()`,
an object "registers" purely by having a method of that name reachable
through `findMethod()`) *and* publishes `"animation_start"`/`"animation_end"`
through `event_manager` (`source_id` = the object's id, same
`params["animation"]`) -- mirroring `trigger_component`'s
`on_enter`/`on_exit` + `"trigger_enter"`/`"trigger_exit"` dual-notification
shape exactly (DESIGN.md §14.9).

**Tick ordering.** Unlike `physics_manager`/`audio_manager`/`input_manager`
(ticked *after* each frame's draw calls, applying with an accepted
one-frame lag -- §14.3/§13.5/§15.5), `animation_manager::tick()` is called
*before* the quad-drawing walk in both `render_viewport_forward()`/
`render_viewport_deferred()`: the current frame is read back the very same
frame it's computed (`current_frame_image_name()`), so it must already be
current by the time drawing happens, not one frame later.

### 19.4 Editor integration

The Inspector's generic per-field widget builder special-cases
`animated_mesh_component::"animation"`: instead of the plain `InputText`
every other `std::string` field gets, it renders a `Combo` populated from
`resolved_atlas()->animation_names(base_name())` (empty if the atlas hasn't
resolved yet), selecting whichever entry matches the field's current value.
A `Combo`'s `"changed"` event payload is `{value: index, text: string}`
(`wish::Combo`'s own doc comment) rather than the plain `{value: <field's
type>}` shape `on_field_changed()` expects, so it's routed through a
dedicated `animation_combo_widgets_`/`on_animation_combo_changed()` pair
instead -- `"text"` is the selected animation name directly, no
index-to-name lookup needed on the editor side.

### 19.5 Rendering integration & scope

`render_viewport_forward()`/`render_viewport_deferred()`'s per-cell texture
resolution now checks for an `AnimatedMeshComponent` before falling back to
the existing `MaterialComponent` path: if present (and `animation_manager`
is available), the quad's albedo texture/UV comes from a new
`resolve_animated_mesh_image()` helper (mirrors `resolve_material_image()`'s
exact shape -- resolves the component's own atlas, looks up
`animation_manager::current_frame_image_name()`'s frame by name) instead,
and forward-path tint comes from the component's own
`"r"`/`"g"`/`"b"`/`"a"` fields. `object_passes_alpha_test()`
(click-to-select picking, §11.4) gets the identical resolution-order
change, so picking always samples whatever frame is actually on screen.

An animated mesh has **no material/shader-system integration** (§16): the
deferred path's per-cell shader resolution (`material_asset::
resolved_shader()`, custom params/textures) only ever runs when a
`MaterialComponent` is what resolved the quad's image -- an
`AnimatedMeshComponent` always renders through the fixed 3-texture geometry
pipeline, with placeholder flat-normal/zero-depth channels (an atlas image
has no per-frame normal/depth channel requirement of its own). This also
means, like every other object today (§18.6), an animated mesh's tint isn't
applied in the deferred path's fixed pipeline -- only the forward path's
per-vertex tint uses it.

## 20. Coroutines (multi-frame game-logic scheduling)

### 20.1 Motivation & scope

Every genie subsystem so far models multi-frame behavior as its own
per-object state machine, owned by a manager: `animation_manager`'s
`anim_track` (frame index, elapsed time), `physics_manager`'s Box2D
bodies, `input_manager`'s held-button phases. That's the right shape for
built-in engine features, but it does not scale to *arbitrary game
logic*: "move to a position, then play an animation, then wait until the
player presses a button" is exactly the kind of sequencing that turns into
a hand-rolled `enum class state { moving, animating, waiting }` plus a
per-object switch statement the moment it needs to span more than one
frame -- brittle to extend, and unreadable once two or three such
sequences are interleaved.

This section adds `genie::coroutine` (`src/scripting/coroutine.hpp`) and
`genie::coroutine_manager` (`src/scripting/coroutine_manager.hpp/.cpp`):
a C++20-coroutine-backed (`co_await`/`co_return`) primitive that lets a
game script -- ordinary C++ code, e.g. an `object` subclass method or a
free function called from one -- express multi-frame logic as a single
straight-line function, modeled on Unity's `IEnumerator` coroutines
(`StartCoroutine()`, `yield return`) but built on real C++20 stackless
coroutines instead of an interpreted bytecode/iterator protocol. No new
vendored dependency and no bison capability was needed: `std::coroutine`
is part of the C++20 standard library genie already requires (top-level
`CMakeLists.txt`'s `CMAKE_CXX_STANDARD 20`), and a `coroutine` itself
never needs to be a `bison::dynamic` (it's a pure C++ control-flow
primitive, not scene-graph or RMI-visible state) -- only
`coroutine_manager`, the thing that *drives* coroutines, is one, for the
same reason every other per-session driver (`animation_manager`,
`physics_manager`, ...) is.

### 20.2 `coroutine` (`src/scripting/coroutine.hpp`)

`coroutine` is the return type of any C++20 coroutine function written
against this header -- a function whose body contains `co_await`/
`co_return` and whose declared return type is `genie::coroutine`. Calling
such a function does **not** run any of its body: per C++20 semantics,
the call allocates a heap frame, and `promise_type::initial_suspend()`
(`std::suspend_always`) immediately suspends before any user code runs,
so the caller gets back a `coroutine` object representing "not started
yet." The body only executes once something calls `resume_step()`
(private, `friend`ed to `coroutine_manager` -- application code never
resumes a handle directly).

**Yield instructions** (`yield_instruction`, a `std::variant`) are what a
suspended coroutine is currently waiting on, recorded into
`promise_type::pending` by an overload of `await_transform()`:

- `wait_frames{n}` -- resume after `n` further `coroutine_manager` ticks.
  `wait_frames(1)` is the coroutine equivalent of Unity's `yield return
  null`: wait for the next frame.
- `wait_seconds{s}` -- resume once `s` seconds of tick dt have
  accumulated (mirrors `animation_manager`'s wall-clock accumulator, same
  `kMaxDtSeconds` stall-clamp precedent).
- `wait_until{predicate}` -- resume once `predicate()` first returns
  `true`, re-tested once per tick (covers Unity's `WaitUntil`/`WaitWhile`
  pair; negate the predicate for "wait while").
- `wait_for_coroutine{nested}` -- composition: `co_await
  some_other_coroutine_function(...)` directly (not one of the three
  primitives above) is itself overloaded on `await_transform(coroutine)`,
  which wraps the awaited coroutine in this instruction. The outer
  coroutine stays suspended until the nested one runs to completion,
  exactly as if the nested body had been inlined at the `co_await` point
  -- this is what lets "move, then animate" be written as two small
  coroutine functions composed by a third, rather than one long one (see
  the worked example in §20.4).

Every `wait_*` primitive always suspends (`await_transform()` returns
`std::suspend_always`); it is `coroutine_manager`'s `tick()`, not the
awaiter itself, that decides when a pending instruction is satisfied and
calls `resume_step()` again. This keeps all scheduling policy (and all
knowledge of "what a tick's dt is") in one place instead of duplicated
across every awaiter type.

**Ownership.** `coroutine` is move-only: destroying an owning `coroutine`
destroys its underlying `std::coroutine_handle` (and, transitively, any
nested `coroutine` it was itself `co_await`-ing, since a `wait_for_
coroutine::nested` lives inside the outer's own promise/frame) -- the
same "cancel by dropping" semantics `coroutine_manager::stop()` relies
on: it just erases the `running_` entry, and the entry's `coroutine`
destructor does the rest.

### 20.3 `coroutine_manager` (`src/scripting/coroutine_manager.hpp/.cpp`)

Per-session singleton, registered `"__GenieCoroutineManager"`, reachable
as `genie::context::coroutine_manager` -- constructed and wired in
exactly where `animation_manager`/`input_manager`/... are (`genie_server.cpp`/
`genie_standalone.cpp`'s `on_session_created()`/`on_create_object()`,
`genie_registry.cpp`'s `register_coroutine_manager()`).

`start(coroutine)` resumes its argument synchronously, once, right there
in the `start()` call -- matching `StartCoroutine()`'s own "runs up to the
first yield immediately" contract -- then, if the coroutine is still
running, tracks it in `running_` (an id-keyed vector, not an id-keyed
map: coroutine counts are expected to stay small enough that linear
`stop()`/`is_running()` lookups are simpler than a hash map for no real
cost). `tick()` (wall-clock dt, the same `kMaxDtSeconds`-clamped
accumulator `animation_manager` uses) / `debug_step(dt_seconds)`
(deterministic, test-only, mirrors `physics_manager::debug_step()`) then
walk `running_` once per call: for each entry, `ready_to_resume()`
inspects the coroutine's current `yield_instruction` (advancing `wait_
frames`/`wait_seconds` bookkeeping stored *inside* the instruction itself
-- no separate per-entry timer struct needed), and `resume_step()` is
called only when it reports ready. A finished coroutine (`done()` true
after resuming) is erased from `running_` the same tick.

`wait_for_coroutine` is driven by the same `ready_to_resume()` function,
called recursively on `nested` -- so composition works to arbitrary
depth with no special-casing in `tick()`'s main loop. The very first tick
after a coroutine composes another one (`i.started_ == false`) always
resumes the nested coroutine once unconditionally (mirrors `start()`'s
own "begins immediately" contract for the top-level case -- `co_await
move_to(...)` should start moving the same tick the outer coroutine
reaches that line, not one tick later).

**Tick ordering** (`src/imgui/genie_ui_renderer.cpp`'s `render_viewport_
forward()`/`render_viewport_deferred()`): session-global, not per-scene
(`tick()` takes no `scene&`), mirroring `input_manager`'s own "not
inherently tied to any one scene" reasoning. Ticked *after* `input_
manager::tick()` (so a coroutine reacting to this frame's resolved input
via `action_pressed()` sees current state) and *before* `physics_
manager::tick()` (so anything a coroutine sets this frame -- e.g. a
position via `pose_component::set_position()` -- is already in place for
this same frame's physics step) -- the identical placement rationale
`input_manager` itself already uses relative to physics.

**Threading & exceptions.** Single-threaded, cooperative, no OS thread or
fiber: every resume runs synchronously to the next suspension point on
the calling thread (the same thread `render_viewport_*` already runs on),
matching the feature request's "in the main thread, no separate thread"
requirement exactly. A coroutine body's exception is captured by
`promise_type::unhandled_exception()` and rethrown from whichever
`resume_step()` call resumed it (`start()`/`tick()`/`debug_step()`) --
mirroring `physics_manager::call_trigger_method()`/`animation_manager::
fire_event()`'s existing precedent of not catching exceptions from
script-reachable calls internally. `coroutine_manager::step_all()` still
catches-and-rethrows around each `resume_step()` call, not to swallow the
exception, but to guarantee a finished (thrown) coroutine is erased from
`running_` before the exception reaches the caller -- otherwise a
throwing coroutine would leave a `done() == true` entry stuck in
`running_` forever. One misbehaving coroutine can still abort the rest of
that `tick()` call's iteration (remaining coroutines resume next tick, an
accepted v1 limitation).

### 20.4 Worked example: move, then animate

```cpp
genie::coroutine move_to(genie::pose_component& pose, float target_x, float target_y, float step) {
  while (true) {
    float x = pose.get_as<float>("position_x"_key, 0.0f);
    float y = pose.get_as<float>("position_y"_key, 0.0f);
    float dx = target_x - x, dy = target_y - y;
    float dist = std::sqrt(dx * dx + dy * dy);
    if (dist <= 0.01f) {
      pose.set_position(target_x, target_y);
      co_return;
    }
    float t = std::min(1.0f, step / dist);
    pose.set_position(x + dx * t, y + dy * t);
    co_await genie::wait_frames(1); // resume next tick
  }
}

genie::coroutine play_animation(genie::animated_mesh_component& anim, std::string name, float duration) {
  anim.as<std::string>("animation"_key) = name;
  co_await genie::wait_seconds(duration);
}

// One straight-line function, spanning as many frames as movement takes:
genie::coroutine attack_sequence(genie::pose_component& pose, genie::animated_mesh_component& anim, float tx, float ty) {
  co_await move_to(pose, tx, ty, /*step=*/5.0f);
  co_await play_animation(anim, "attack", /*duration=*/0.5f);
}

// Somewhere with access to the session's coroutine_manager (e.g. an
// object subclass method, reachable via wish::detail::current_context
// during RMI dispatch -- object.hpp's "Subclassing for scripting"):
gs.coroutine_manager->start(attack_sequence(*pose, *anim, 10.0f, 0.0f));
```

`src/scripting/tests/test_coroutine_manager.cpp`'s
`MoveThenPlayAnimationExample` test exercises this exact shape end to
end, deterministically, via `debug_step()`.

## 21. Video playback (`src/video/`, plus `video_asset`/`video_component`)

### 21.1 Motivation & scope

genie had no way to play video: materials only ever reference offline-baked
atlas pages (§18), and `audio_manager` (§13) only plays whole files through
miniaudio. `video_component` decodes a video file frame-by-frame onto its
owning object's mesh, with its audio track played back spatialized -- like
an `audio_source` -- in sync with the decoded frames, for playing back
pre-rendered animations inside the rendered scene. Supports play/pause/
stop, looping or holding the last frame at end-of-stream, and transparency
via a packed color+mask video convention.

Decoding uses **FFmpeg** (libavformat/avcodec/avutil/swscale/swresample)
directly, not libmpv or libvlc: libvlc is GPL-licensed, incompatible with
linking into this MIT-licensed engine; libmpv's LGPL build is overly
restrictive on available codecs, and its full build is GPLv2+. FFmpeg's own
LGPL build (no `--enable-gpl`, no nonfree codecs) is compatible via dynamic
linking, and both libmpv/libvlc are themselves built on FFmpeg -- using it
directly avoids a whole player/OSD/scripting layer this feature doesn't
need. Unlike miniaudio/box2d, FFmpeg ships no CMake build of its own, so it
isn't vendored as an `extern/` submodule the same way -- `GENIE_ENABLE_VIDEO`
(`src/CMakeLists.txt`) finds it as a system-installed dependency via
`pkg-config` instead, mirroring the Vulkan/`glslc` external-tool-prerequisite
precedent already documented in `docs/building.md`, and gracefully
downgrades to `OFF` (not a configure error) when it isn't found. Platform
scope stays whatever genie already supports (Linux, MSYS2, native Windows) --
no macOS/mobile.

### 21.2 `video_asset` + `video_component`

`video_asset` (`src/assets/video_asset.hpp/.cpp`) is a thin `asset`
subclass with one `"path"` field, mirroring `sound_asset` exactly:
`load_contents()` is cheap magic-bytes validation only (MP4/MOV `"ftyp"`
box, WebM/MKV EBML header, Ogg `"OggS"`, AVI's RIFF/`"AVI "` header), never
a real demux -- the actual
`AVFormatContext`/`AVCodecContext` are opened later, lazily, by whichever
decode thread actually plays the video (`video_manager`), never on
`asset_manager`'s background worker.

`video_component` (`src/scene/video_component.hpp/.cpp`) attaches alongside
a plain `mesh_component` (still supplies the quad/grid geometry) the same
way `animated_mesh_component` does, and is similarly self-contained -- it
does *not* need a `material_component`, since its texture is generated at
runtime from decoded frames, never resolved through a baked atlas. Fields:
`"video_name"` (lookup name, `audio_source::"sound_name"`'s convention),
`"loop"`/`"autoplay"`, `"volume"`/`"muted"`/`"attenuation_model"`/
`"min_distance"`/`"max_distance"` (audio track spatialization, identical
enum/defaults to `audio_source`'s own), `"channel_layout"` (`"None"`/
`"SideBySideRightIsMask"`/`"StackedBottomIsMask"`/`"Grid2x2"`, §21.4), and
`"play_state"`/`"play_request_id"` (identical stopped/playing/paused
state machine and bump-to-restart pattern as `audio_source`). `play()`/
`pause()`/`stop()` are line-for-line `audio_source`'s. **Holds zero engine
state** -- no decode handle, frame buffer, or thread -- following
`animated_mesh_component`'s/`audio_source`'s own convention;
`video_manager` owns all of it.

Registered as `"VideoAsset"`/`"VideoComponent"` unconditionally (both carry
no FFmpeg dependency of their own) -- only `video_manager` itself is gated
behind `GENIE_ENABLE_VIDEO`.

### 21.3 `video_manager` & the AV-sync algorithm

`video_manager` (`src/video/video_manager.hpp/.cpp`, pimpl'd like
`audio_manager` -- no libav* type is ever visible outside
`video_manager.cpp`, the sole translation unit that includes FFmpeg's
headers) is a per-session singleton, alongside `asset_manager`/.../
`animation_manager`, taking the session's `asset_manager` and
`audio_manager` as constructor dependencies. `tick(scene&)` walks every
`VideoComponent`, starting/stopping a decode thread per its `"play_state"`/
`"play_request_id"` (mirroring `audio_manager::start_or_update_source()`'s
exact "create on first playing observation" logic), and is called *before*
the draw walk in both `render_viewport_forward()`/`render_viewport_deferred()`
-- same reasoning as `animation_manager::tick()` (§19.3): this tick's chosen
frame must be visible this same frame.

**One decode thread per active track**, produced continuously via
demux → decode → `sws_scale` (video) or decode → `swr_convert` (audio,
converted to interleaved f32, same sample rate/channel count as the source
stream -- no resampling, only a format conversion, since the engine's own
mixer handles arbitrary sound formats). Decoded video frames land in a
small (`kMaxQueuedFrames = 4`) bounded queue the decode thread blocks on
once full, naturally throttling itself to roughly playback rate once
steady-state; decoded audio is pushed into `audio_manager`'s push-PCM ring
buffer (§21.3.1 below), retrying on backpressure rather than dropping
samples.

**Master clock**: `audio_manager::video_audio_cursor_pcm_frames()` (§21.3.1)
when an audio track exists, converted to seconds via sample rate; otherwise
a wall-clock accumulator, using the same dt-clamp idiom
`animation_manager::tick()` already uses. Each `tick()`, per active track:
read the master clock's current position `t`; pop every queued frame whose
`pts_seconds <= t` (draining stale ones so the newest due frame always
wins, bounding queue growth if decode briefly lags) into the track's
displayed frame; hold the previous frame if none qualify yet (decode still
catching up). **Both** the master wall-clock and every decoded frame's
`pts_seconds` are monotonically increasing *across loop restarts* -- a
loop-seek bumps a running `loop_pts_offset` by the stream's total duration
rather than resetting to 0 -- so frame selection needs no special-casing at
a loop boundary, since the audio cursor is *also* monotonic (PCM keeps
flowing into the same, never-recreated `ma_sound`/ring buffer across a
loop).

**Decoder flush.** Both decoders are internally allowed to reorder/buffer
frames, so `av_read_frame()` returning `AVERROR_EOF` does *not* mean every
frame has surfaced yet -- the tail frame(s) of any segment only appear
after a null-packet flush (`avcodec_send_packet(ctx, nullptr)` then drain
`avcodec_receive_frame()`). This flush runs on *every* `AVERROR_EOF`, not
just the final non-looping one -- skipping it at a loop boundary would
silently drop the last frame(s) of every single loop iteration, not just
the very end (caught by `test_ffmpeg_smoke.cpp` initially failing a
frame-count assertion by exactly the decoder's internal buffering depth).

**End of stream.** Non-looping: the decode thread exits once
`av_read_frame()` returns `AVERROR_EOF` (and both decoders are flushed);
once its queue drains, `tick()`
writes `"play_state" = "stopped"_key` (mirroring `audio_source`'s own
auto-stop write) but -- unlike `audio_source`, which has nothing left to
render once stopped -- **does not erase the track**: a "stopped" video
keeps its last decoded frame indefinitely (`current_frame()` keeps
returning it), matching "stop at the last frame." A track is only ever
fully torn down (decode thread joined, `audio_manager::stop_video_audio()`
called, GPU texture orphaned for the renderer to release) by scene eviction
(object removed) or a `"play_request_id"` bump (`play()` while already
`"stopped"`/`"playing"` tears down and starts a brand-new decode thread
from scratch -- simpler and more robust than seeking an already-exited
FFmpeg context, given `play()` is a rare, deliberate action rather than a
hot path). Looping: `av_seek_frame(..., 0, AVSEEK_FLAG_BACKWARD)` +
`avcodec_flush_buffers()` on both codecs, then continues decoding
uninterrupted.

Errors (missing file, unsupported codec, corrupt stream) are caught
entirely inside the decode thread and surfaced only as "this track never
produces a frame" (`current_frame()` returns a null view) -- never an
exception crossing into `tick()`, matching `audio_manager`'s equivalent
contract for a failed `ma_sound_init_from_file()`.

#### 21.3.1 `audio_manager`'s push-PCM extension

`audio_manager` (§13.5) gained a second, push-based sound lifecycle
alongside `AudioSourceComponent`'s file-based one: `start_video_audio(id,
format, channels, sample_rate)` creates a `ma_sound` from a custom
`ma_data_source` backed by miniaudio's own `ma_pcm_rb` (a ring buffer
designed for exactly this single-producer/single-consumer hand-off, so no
locking of genie's own is needed on either side); `push_video_audio_frames()`
is safe to call from the decode thread that owns the returned handle;
`video_audio_cursor_pcm_frames()` exposes the mixer's "frames consumed so
far" count (new -- previously only `ma_sound_at_end()`, a boolean, and
position-in-space existed, nothing time-based) as the AV-sync master clock;
`sync_video_audio()` applies this tick's position/volume/attenuation/
play-state (called from `video_manager::tick()`, which reads
`VideoComponent`'s fields itself -- `audio_manager` stays unaware of
`VideoComponent`, preserving the existing "this class owns miniaudio state,
callers own playback decisions" split); `stop_video_audio()` tears the
track down. **Never loops via `ma_data_source`'s own range/loop-point
mechanism** -- looping is entirely `video_manager`'s job, continuing to
push PCM from a re-seeked demuxer into the same, never-recreated track.

### 21.4 Packed-channel compositing (alpha, normal, depth)

Mainstream video codecs carry no alpha/normal/depth channel, so a video
that needs any of them is authored as a single ordinary video with the
extra channel(s) packed into the same frame as extra grid cells --
`"channel_layout"` names the grid and what each cell feeds, mirroring
`material_asset`'s own albedo/normal/depth atlas-channel trio (§18) plus
alpha:

- `"None"` (1x1): the whole decoded frame is color, opaque -- no split.
- `"SideBySideRightIsMask"` (1x2, split left/right, doubling width) /
  `"StackedBottomIsMask"` (1x2, split top/bottom, doubling height): one
  half is color, the other a grayscale alpha mask.
- `"Grid2x2"` (2x2, four equal quadrants, doubling both dimensions):
  top-left is color, top-right a grayscale alpha mask, bottom-left a
  tangent-space normal map, bottom-right grayscale depth.

Compositing happens **on the decode thread** (`composite_channels()`),
immediately after `sws_scale()` converts the native decoded frame to RGBA
and before it reaches the render-thread queue -- never on the render
thread, keeping `tick()` cheap. Each grid cell is extracted via one shared
`extract_cell()` helper; the color and mask cells (whenever a mask cell
exists) are then combined via `combine_color_and_mask()` into one real RGBA
albedo buffer -- the mask cell's red channel becomes the output alpha
channel (the mask is grayscale, so any channel works). `"Grid2x2"`'s
normal/depth cells are copied through as their own plain RGBA buffers,
unmodified (no special encoding: the deferred lighting shader already
treats an unset normal/depth texture's placeholder the same way for every
other component type, and only ever reads normal's `.rgb`/depth's `.r`).
No renderer/shader change was needed for any of this -- every buffer
`video_manager` produces is already real, straight RGBA by the time it
reaches the GPU-upload step (§21.5).

### 21.5 Renderer integration: `deferred_capable_renderer::create_dynamic_texture()`

`video_manager` is entirely **renderer-agnostic** -- it decodes into plain
CPU RGBA buffers and never touches a GPU texture or renderer type. Uploading
those buffers is `genie_ui_renderer.cpp`'s job, via a new primitive added to
`deferred_capable_renderer` (§12) alongside `create_solid_texture()`:

```cpp
using gpu_dynamic_texture = void*;
gpu_dynamic_texture create_dynamic_texture(int width, int height);
void update_dynamic_texture(gpu_dynamic_texture tex, const uint8_t* rgba_pixels);
ImTextureID dynamic_texture_handle(gpu_dynamic_texture tex);
void destroy_dynamic_texture(gpu_dynamic_texture tex);
```

`gpu_dynamic_texture` is a handle distinct from `ImTextureID`, the same way
`gpu_target_group` is distinct from it (bridged back via
`dynamic_texture_handle()`, mirroring `gpu_target_texture()`) -- necessary
because the two backends assign texture identity on different schedules:
`sdl3_gpu_renderer`'s `ImTextureID` *is*
`reinterpret_cast<ImTextureID>(SDL_GPUTexture*)`, stable from the moment
the texture is created, but `web_deferred_renderer`'s `TexID` isn't
assigned until the *next* `end_frame()`'s texture walk resolves it. A
texture created once and rewritten every frame from the moment it exists
needs a handle stable *before* that first resolution -- a plain
`ImTextureID`, `create_solid_texture()`'s own return type, doesn't work
here.

`video_manager` never creates/destroys this handle itself -- it's a stable,
opaque, per-track storage slot, one per material channel
(`cached_gpu_texture(id, texture_channel)`/`set_cached_gpu_texture(id,
texture_channel, handle)`, `texture_channel` being `Albedo`/`Normal`/
`Depth`) plus a flat orphan-notification queue across all three
(`take_orphaned_gpu_textures()`, drained once per tick) so
`resolve_video_image()` (mirrors `resolve_material_image()`'s
albedo/normal/depth shape, via a shared `resolve_video_channel_texture()`
helper called once per channel) can create each channel's texture once,
`update_dynamic_texture()` it every call thereafter, and
`destroy_dynamic_texture()` it once its owning track is torn down --
normal/depth are skipped (left at a null `ImTextureID`, falling back to the
usual flat-normal/zero-depth placeholder) whenever `current_frame()`'s
`normal_pixels`/`depth_pixels` are null, i.e. every `channel_layout` except
`"Grid2x2"`. `VideoComponent` takes **top precedence** in both draw loops'
existing resolution chain (`VideoComponent` > `AnimatedMeshComponent` >
`MaterialComponent`) -- an object's own generated texture always wins when
present, mirroring the chain's existing "highest-precedence one wins" rule.

**Scope cut.** Video only renders on a `deferred_capable_renderer` backend
(`sdl3_gpu`/`web_deferred`) -- wish's plain `sdl3`/`web` renderers have no
raw-pixel-upload hook and never will without a wish-level change
(deliberately avoided, same as §12's own scope). Unlike
`object_passes_alpha_test()`'s click-to-select picking, which already
special-cases `AnimatedMeshComponent` (§19.5), it does *not* yet
special-case `VideoComponent` -- a video object falls back to
mesh-footprint-only (solid) picking rather than sampling its actual decoded
alpha, a known, disclosed gap rather than a rendering-visible one (clicking
a transparent region of a video still selects the object in the editor; the
rendered scene itself is unaffected).

### 21.6 Testing

`src/video/tests/test_ffmpeg_smoke.cpp` exercises the vendored FFmpeg
dependency directly (encodes a tiny synthetic clip, decodes it back),
mirroring `test_miniaudio_smoke.cpp`'s role. `test_video_classes.cpp`
covers `video_asset`/`video_component`'s plain-data behavior (field
defaults, cloning, magic-bytes validation, play/pause/stop), mirroring
`test_audio_classes.cpp`. `test_video_manager.cpp` runs the real decode
pipeline against a generated clip: autoplay/explicit play-pause-stop
transitions, scene-eviction cleanup, and both end-of-stream behaviors
(loop keeps playing past the clip's natural duration; non-looping holds
its last frame and stops) -- all polled with a `tick_until()` helper
identical in shape to `test_audio_manager.cpp`'s, since video's decode
thread is genuinely asynchronous the same way real audio device playback
is. `test_video_manager.cpp` also covers the `"Grid2x2"` channel layout:
`Grid2x2LayoutProducesNormalAndDepthChannelsAtHalfNativeResolution` decodes
a clip with `channel_layout = "Grid2x2"_key` and asserts the resulting
`frame_view` is cropped to half the native decoded resolution and carries
non-null `normal_pixels`/`depth_pixels`, while the default `"None"` layout
(covered by the autoplay test) asserts those pointers stay null.
`test_audio_manager.cpp` gained cases for the push-PCM extension
(§21.3.1): a non-null handle, cursor `std::nullopt` for a null handle,
no-op teardown/sync on an untracked id, and pushed frames' cursor
eventually advancing once the mixer consumes them.

## 22. Navigation mesh (`src/navigation/`, plus `nav_blocking_component`/`nav_terrain_component`/`NavMeshEditorWindow`)

### 22.1 Motivation & scope

genie had no way to path an agent from one point to another -- Box2D (§14)
only ever answers "is this colliding right now," never "how do I get from
A to B." This iteration adds a grid-based navigation mesh built from the
same collision geometry: `nav_manager::bake()` rasterizes every `Static`
`RigidbodyComponent` shape into a cost-weighted grid, `find_path()` runs
weighted A* over it, and dynamic obstacles (doors, enemies) can mark/
unmark cells blocked without a full rebake. Both of genie's two view
conventions are supported: an omnidirectional "Topdown" mode and a
ground/jump/fall-aware "Sideview" mode for platformer-style movement.

**Algorithm: custom grid-based A*, not a vendored navmesh library**
(Recast/Detour). The request is explicitly grid-based with per-edge
cost and cheap dynamic-obstacle toggling -- a polygon-mesh library built
around 3D-voxelized walkable surfaces is the wrong shape for a uniform
2D grid, and genie's own idiom (`quad_tree`, §7.2) already favors small,
dependency-free in-house spatial code over vendored geometry libraries.
Not Jump Point Search either -- JPS assumes uniform edge cost and prunes
based on that assumption, incompatible with weighted terrain.

### 22.2 `nav_grid` (`src/navigation/nav_grid.hpp`)

A sparse, cost-weighted grid + weighted-A* pathfinder, header-only and
entirely dependency-free (no bison/scene includes) -- mirrors
`quad_tree.hpp`'s own self-contained design so it is unit-testable in
isolation. **Sparse, not dense**: genie's world extent is effectively
unbounded (`layer::kWorldExtent`, §7.2), so a dense 2D array sized to the
whole world is never safe -- cells live in a hash map keyed by integer
coordinate (`nav_cell_coord`), and an absent entry is equivalent to
`walkable == false`.

**Cost model**: no separate edge-cost table -- the cost of moving into a
cell is `distance * destination_cell.terrain_cost` (1.0 orthogonal,
sqrt(2) diagonal, or the actual cell-space Euclidean distance for a
Sideview jump/fall edge). `topdown_neighbors()` is 8-way with
corner-cutting prevention (a diagonal move is excluded unless both
orthogonal cells adjacent to it are also walkable).

**Sideview movement** (`platformer_neighbors()`) classifies a walkable
cell as **standable** iff the cell directly below it is blocked
(`recompute_standable()`), then generates three edge kinds between
standable cells only: **walk** (left/right, same height or a one-cell
step up -- a step *down* is deliberately not a separate offset, since
it's exactly what a 1-cell-deep fall edge already produces), **fall**
(stepping into an open, non-standable adjacent cell and scanning straight
down for the first standable landing cell), and **jump** (any other
standable cell within `jump_distance`/`jump_height` reach whose straight
line isn't geometrically obstructed). This is a simplified *reachability*
rule, not a physically simulated parabolic arc derived from the scene's
actual Box2D gravity -- a stated follow-up, not implemented here. Flight
is a per-query override (`allow_flight`), not a separate bake: a flying
agent's connectivity is exactly the Topdown omnidirectional rule, so
`find_path()` swaps in `topdown_neighbors()` even on a Sideview-baked
grid rather than needing its own bake or mode.

**`find_path()`**: snaps arbitrary world-space start/end points to the
nearest walkable cell (`nearest_walkable()`, expanding-ring search --
needed since a point can legally be flush against a wall), runs weighted
A* (binary heap, octile heuristic), then **cost-aware string-pulls** the
raw cell-center waypoints via `segment_clear()` (a bounded, `rect::
intersect_ray()`-based obstruction check). The cost-awareness matters: on
a fully open but unevenly costed grid (a "rough terrain" patch with
nothing physically blocking it), every point is in line of sight of every
other one, so a *purely geometric* string-pull would collapse a
cost-avoiding detour straight back through the expensive patch it was
built to avoid -- `string_pull()` only takes a shortcut when its sampled
terrain cost (`estimate_segment_cost()`) isn't meaningfully worse than
what the search itself already found for that span.

**Caller contract**: `segment_clear()` treats an *absent* cell exactly
like an explicitly blocked one, so any caller relying on it (jump-edge
feasibility, string-pulling) must have pre-filled its whole navigable
bounds before relying on it -- correct once `bake()`'s two-pass "mark the
whole bounds open, then block the obstacle-covered cells" order has run,
but a caller that only opens a handful of specific cells (a sparse test
grid) will see false obstructions from cells nobody ever opened.

### 22.3 `nav_manager` (`src/navigation/nav_manager.hpp/.cpp`)

Session-scoped singleton mirroring `physics_manager`'s exact shape: one
`nav_grid` per *scene* (not per session, same reasoning as one `b2WorldId`
per scene, §14.3), constructor-injected `event_manager`, no pimpl (unlike
`physics_manager`'s Box2D isolation, `nav_grid.hpp` has no heavy
third-party dependency to hide).

**Rasterizes scene geometry directly, not through `physics_manager`.**
`physics_manager` deliberately keeps every Box2D type behind its own
pimpl with no public shape accessor -- `bake()` instead reads
`RigidbodyComponent`/`NavTerrainComponent` fields and
`object::world_transform()` directly, the same information
`physics_manager::sync_pre_step()` itself reads to build Box2D shapes,
with no dependency on `physics_manager` at all. Point-in-shape tests are
exact and rotation-aware (`world.inverse()` maps a candidate cell's world
center into the shape's own local space), not just an AABB overlap.

**`bake(scene&, nav_bake_params)`** -- explicit only, never automatic:
1. Auto-derives bounds as the union of every `Static` `RigidbodyComponent`
   and `NavTerrainComponent` shape's world AABB, expanded by
   `bounds_margin` (a scene with open ground past its placed geometry
   needs the margin to have any walkable area there at all). No geometry
   at all leaves the scene un-baked.
2. Marks every cell within bounds open.
3. Rasterizes every `Static` body's shape as blocked. **Only `Static`
   bodies ever bake as blocking** -- a `Dynamic` body's position isn't
   stable authoring data (re-baking every physics step would be far too
   expensive), and `Kinematic` bodies (the natural fit for a door) are
   the intended use case for `NavBlockingComponent` instead, so a door's
   state can flip without touching the baked grid at all.
4. Grows every blocked cell outward by `ceil(agent_radius / cell_size)`
   cells (Minkowski-sum padding), so a point-based A* still respects
   agent size without a per-agent-size grid.
5. Applies `NavTerrainComponent`'s `cost_multiplier` to still-walkable
   cells via `max(existing, new)`, so overlapping cost zones don't stack
   multiplicatively.
6. `recompute_standable()` in Sideview mode.

**`tick(scene&)`** keeps an *already-baked* grid's cells in sync with
every currently-blocking `NavBlockingComponent`, every frame -- no
separate dynamic-overlay layer `find_path()` needs to know about. A cell
newly covered by an obstacle has its prior state saved
(`nav_grid::cell_state()`) and is marked blocked; a cell no longer
covered has its state restored exactly (`nav_grid::set_cell_state()`).
Rebuilding the full "currently blocked" set from scratch every tick
(rather than incremental ref-counting) is simpler and correct: presence
in this tick's set vs. last tick's is exactly the "became blocked"/
"became unblocked" transition, and multiple overlapping obstacles over
the same cell naturally can't prematurely unblock it (the cell only
leaves the set once *no* currently-blocking component covers it).
Publishes `"nav_grid_changed"_key` (dispatched immediately, mirroring
`physics_manager`'s own collision/trigger event pattern) only when the
overlay actually changed.

**In-flight replanning is explicitly out of scope.** `find_path()` is a
point-in-time query; an agent already mid-path is not automatically
notified or re-routed when a cell along its remaining path becomes
blocked. `"nav_grid_changed"` gives calling code a hook to react and
decide to re-query -- no automatic replanning is implemented.

### 22.4 Persistence

Only *authoring* data is serialized, never the baked grid itself -- the
same principle `RigidbodyComponent` already established for Box2D bodies
(zero live engine state, rebuilt each session). `scene` gained six plain
fields (`"nav_grid_cell_size"`, `"nav_mode"`, `"nav_jump_height"`,
`"nav_jump_distance"`, `"nav_agent_radius"`, `"nav_bounds_margin"`) that
ride along in `scene::save()`/`load()`'s existing binary serialization
automatically; `nav_bake_params_from_scene()` converts them back into a
`nav_bake_params` for `bake()`. `NavBlockingComponent`/
`NavTerrainComponent` are ordinary components on ordinary objects, so
they persist through the existing object graph the same way
`RigidbodyComponent`/`TriggerComponent` do. Baking is never automatic on
scene load -- a scene must be explicitly `bake()`-d (e.g. via
`NavMeshEditorWindow`'s Bake button) before `find_path()`/`tick()` do
anything.

### 22.5 New components

`NavBlockingComponent` (`src/scene/nav_blocking_component.hpp/.cpp`) and
`NavTerrainComponent` (`src/scene/nav_terrain_component.hpp/.cpp`) both
mirror `RigidbodyComponent`/`TriggerComponent`'s exact shape
(`"shape"`/`"width"`/`"height"`/`"radius"` fields, zero live engine
state, manual `clone_ptr()` override). `NavBlockingComponent` adds a
plain `"blocking"` bool a script flips directly (a door sets it `false`
on open) -- no command/request-id indirection needed, since (unlike
Box2D) nothing here is single-threaded-native-only; it's simply read once
per `nav_manager::tick()`. `NavTerrainComponent` adds `"cost_multiplier"`
(road: `<1.0`; rough terrain: `>1.0`), authored by placing/resizing an
object with this component -- reusing genie's existing object-placement/
gizmo-resize editor UX wholesale instead of a dedicated cell-painting
tool (a real click-drag paint brush is a stated follow-up if this proves
too coarse in practice).

### 22.6 `NavMeshEditorWindow`

`wish::form`-based editor panel (`src/editor/nav_mesh_editor_window.hpp/.cpp`),
structurally the simplest of genie's editor windows -- mirrors
`transform_toolbar`'s shape (no `editor_manager` event subscription, no
scene-tree refresh) rather than `hierarchy_window`'s more elaborate one.
Reads a `"scene"` field (set externally, e.g. `app/main.cpp`) like
`hierarchy_window` does. **Bake**: reads every control's current value
directly off its own `wish::ui_element` (the same "trusted, already
applied client-side" convention `inspector_window`'s field editors use),
writes those values back onto the scene's own persisted `nav_*` fields,
then calls `bake()`. **Find Path**: start/end are typed-in `InputFloat`
x/y pairs, not a click-to-pick-in-the-Viewport flow -- that would need to
hook into the Viewport's existing click-routing/gizmo state machine
(§10/§11), out of scope for this panel and left as a follow-up. A found
path's waypoints go to `editor_manager::set_nav_test_path()`.

`editor_manager` gained `set_show_nav_overlay()`/`show_nav_overlay()`
(the same independent-toggle contract as `set_show_grid()` -- not
undo-tracked, no event published, since the Viewport re-derives
everything from it every render frame regardless) and
`set_nav_test_path()`/`nav_test_path()`. Kept independent of
`show_grid()`/`current_debug_view()` (not folded into either) rather than
becoming a new `viewport_debug_view` value, so the reference grid and the
nav mesh overlay can be shown together, e.g. to sanity-check the nav
grid's cell size against the reference grid.

`render_nav_overlay()` (`src/imgui/genie_ui_renderer.cpp`, same call-site
shape as `render_grid_overlay()`/`render_wireframe_overlay()` -- §7.4-7.5
-- right after each render mode's own composite) tints every visible
baked cell (green walkable, amber a non-neutral terrain cost, red
static-blocked, magenta dynamically-blocked) via
`nav_manager::for_each_cell_in_view()`, and draws the last test path as a
polyline.

### 22.7 Testing

`genie_navigation_tests` (header-only, wired in directly like
`src/math/tests`, no bison dependency): `nav_grid`'s algorithm in
isolation -- 4-way/8-way/corner-cutting neighbor correctness, nearest-
walkable snapping, cost-aware string-pulling (including the "a purely
geometric string-pull would undo cost-weighted routing" case), Sideview
walk/fall/jump edge generation (including jump-distance/-height
rejection), and flight bypassing standable-ness.

`genie_nav_manager_tests` (full-engine, like `genie_physics_tests`):
bake rasterization correctness (`Static` only, never `Dynamic`),
routing around static obstacles, terrain-cost detours, dynamic-obstacle
block/unblock timing (only after `tick()`, never immediately),
overlapping-obstacle correctness, `"nav_grid_changed"` firing only on
actual change, `agent_radius` dilation, and `nav_bake_params_from_scene()`
end-to-end (baking a Sideview scene entirely from scene fields, with a
gap only reachable via a jump edge within the scene's own configured
`jump_height`/`jump_distance`).

`genie_editor_nav_mesh_editor_window_tests` (real in-process RMI client +
server, mirroring `test_hierarchy_window.cpp`/`test_transform_toolbar.cpp`):
widget tree construction, controls repopulating from a scene's persisted
`nav_*` fields, Bake producing cells and persisting config back onto the
scene, Find Path before/after baking, and the overlay checkbox tracking
`editor_manager` state.

### 22.8 Explicit non-goals (this iteration)

- **In-flight path replanning** -- `find_path()` is query-only; no
  per-agent tracking or automatic re-route on obstacle change.
- **Arbitrary-polygon collider support** -- rasterization only
  understands `RigidbodyComponent`'s existing Box/Circle shapes.
- **A literal click-drag cell-cost paint brush** -- terrain cost is
  authored via placed `NavTerrainComponent` objects instead.
- **Physically accurate jump arcs** -- Sideview jump edges use a
  simplified straight-line reachability rule, not a Box2D-gravity-derived
  parabola.
- **Click-to-pick test-path points in the Viewport** -- `NavMeshEditorWindow`
  takes typed-in coordinates instead.
