# 18_architecture_migration — Implementation Plan

Aligns genie's code with its architectural decisions. There is no separate
DESIGN.md: the target architecture is
[spec/01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md#architectural-decisions),
which records six settled
architectural decisions (standalone-only/no RMI, bison-ABI dynamic library,
every public capability as a bison field/method, fields for
persisted/app-visible state, vector-typed fields, deferred-primary
rendering with no wish-renderer compatibility) that the design docs already
describe as the target architecture. The current source code only partly
matches them yet — several subsystem `DESIGN.md`s flag this explicitly as a
"Known limitation." This plan is the ordered sequence of steps to bring the
code the rest of the way there.

> **Superseded in part.** Steps 8-10 (removing `genie::server`/
> `genie::client` for a standalone-only architecture) were later reversed:
> the `genie` app is again a `genie::server` plus a `genie::client`,
> connected over `memory_transport` like any other wish application, and
> `genie::standalone` was removed (the embedded C ABI now runs a
> `genie::server` per session and drives it as an RMI client). See the root
> DESIGN.md's "Client/server, like every wish application" decision and
> `spec/05_server/DESIGN.md`. The steps below are kept as a historical record.

**Ordering rationale.** Foundational work (new math types, the single-vector
field adaptor) comes first since every field migration depends on it.
Renderer-scope narrowing is independent and low-risk, so it can land early.
Vector-field migrations are mechanical but touch many call sites per field —
tackled one component at a time so each lands as an independently reviewable,
independently testable change. The public-API-surface audit comes next,
once field shapes are stable. Removing RMI/`genie::server`/`genie::client`
is the highest-risk, widest-blast-radius step, so it's gated on first
building a direct in-process test fixture and migrating every test that
currently depends on a real RMI client/proxy pair. The C ABI dynamic
library comes last, since it locks in a shape around the object model —
building it before the model stabilizes would mean redoing it.

Each step below is a self-contained, testable deliverable. Read the linked
subsystem `DESIGN.md` before starting a step; it already describes the
target shape in detail, so this plan does not repeat that detail — it only
sequences the work and calls out concrete files.

**Breaking-change note.** Every field-shape change below breaks binary
compatibility with any previously-saved `.scene` file (old field names/
layout no longer parse into the new fields). No migration/upgrade tool is
in scope for this plan — genie has no shipped save-format compatibility
guarantee yet, so this is an accepted break, not an oversight.

---

## 1. Math library: single-vector field adaptor + color types

**Goal:** `genie_math`/`genie_math_dynamic` expose everything every later
field migration needs: a `color3`/`color4` type and a single-vector bison
field adaptor.

**Deliverables:**
- `src/math/color.hpp` (or `vec3.hpp`/`vec4.hpp` plus color aliases) —
  plain, standard-layout `color3`/`color4` structs, following `vec2.hpp`'s
  existing shape (no bison/wish dependency).
- `src/math/field_vector_view.hpp` — `field_vector_view<T>` and its
  per-type aliases (`vec2_field_view`, `color3_field_view`,
  `color4_field_view`), per `spec/02_math/DESIGN.md`'s "Single-vector fields"
  section: binds to a `bison::field&`, zero-initializes an unset field to
  `N` elements on first access, exposes a mutable `std::span<float, N>`
  plus `operator T()`/`operator=(const T&)`.
- `src/CMakeLists.txt` — add the new headers to `genie_math`/
  `genie_math_dynamic`'s source lists.

**Tests:**
- `src/math/tests/`: `color3`/`color4` construction and any operators added
  (mirror `vec2`'s existing test coverage).
- `src/math/tests_dynamic/`: `field_vector_view<vec2>`/`<color4>` — reading
  an unset field returns a zero-initialized value and leaves the field
  populated afterward; writing through the view round-trips through the
  underlying `bison::field`; a `field_array_view` over the same field type
  is unaffected (the two adaptors don't interfere).

---

## 2. Narrow renderer support to genie's own backends

**Goal:** the `genie` app and its build no longer offer wish's forward-only
renderers as a runtime option, and `Viewport` defaults to the primary
render mode.

**Deliverables:**
- `app/main.cpp`: remove the `--renderer sdl3`/`--renderer web` branches
  from `make_renderer()`, the `#include <sdl/sdl3_renderer.hpp>`/
  `#include <web/web_renderer.hpp>` includes, and the corresponding
  `DEFINE_string(renderer, ...)` help text (currently documents `sdl3`/
  `web` as "wish's, compatibility only").
- `src/ui/viewport.hpp`/`.cpp`: change `"render_mode"`'s default field
  value from `"Forward"_key` to `"Deferred"_key`.
- `docs/building.md`/`docs/examples.md`: remove any remaining `--renderer
  sdl3`/`--renderer web` mentions.

**Tests:**
- Update whichever `src/ui/tests/`/`src/imgui/tests/` test currently
  asserts a freshly-constructed `Viewport`'s default `"render_mode"` (or
  add one if none exists) to expect `"Deferred"_key`.
- Manual run: `./build/app/genie` with no `--renderer` flag renders via
  `sdl3_gpu_renderer` in Deferred mode (already the flag's own default;
  this step is about removing the *other* options, not changing the
  default flag value).

---

## 3. Migrate `pose_component`: `position`/`scale` vector fields

**Goal:** `pose_component` stores `position`/`scale` as single `vec2`
fields instead of `position_x`/`position_y`/`scale_x`/`scale_y`.

**Deliverables:**
- `src/scene/pose_component.hpp`/`.cpp`: replace the four scalar fields
  with `vec2 position`/`vec2 scale` (via `vec2_field_view`); keep
  `set_position(x, y)`/`set_scale(x, y)` taking separate numeric
  arguments (per `spec/04_scene_graph/DESIGN.md`) but writing through the new field.
- Update every call site reading/writing the old field names:
  `src/imgui/genie_ui_renderer.cpp` (world-transform/camera-rect/gizmo
  code), `src/physics/physics_manager.cpp` (`sync_post_step()`),
  `src/editor/*.cpp` (gizmo drag code, Inspector's object-section field
  widget), `src/scripting/coroutine.hpp`'s doc-comment example if present,
  `app/main.cpp`'s demo scene construction.

**Tests:** update every existing test constructing/asserting on
`"position_x"`/`"position_y"`/`"scale_x"`/`"scale_y"` (`src/scene/tests/`,
`src/imgui/tests/`, `src/physics/tests/`, `src/editor/tests/`) to use the
new field; add a round-trip test in `src/scene/tests/` for the new fields
specifically (set via `set_position()`, read back via `"position"`).

---

## 4. Migrate `light_component`/`text_component`/`material_asset`/
   `animated_mesh_component`: color fields

**Goal:** every tint/color field is a single `color3`/`color4` field, not
separate `r`/`g`/`b`(`/a`) fields.

**Deliverables:**
- `src/scene/light_component.hpp`/`.cpp`: `color_r/g/b` → `color3 color`.
- `src/scene/text_component.hpp`/`.cpp`: `r/g/b/a` → `color4 color`.
- `src/assets/material_asset.hpp`/`.cpp`: `r/g/b/a` → `color4 color`.
- `src/scene/animated_mesh_component.hpp`/`.cpp`: `r/g/b/a` → `color4
  color`.
- Update every call site: `src/imgui/genie_ui_renderer.cpp` (forward-path
  tint, deferred geometry-pass tint packing, text-overlay tint), the
  editor's material-fields Inspector section (`src/editor/inspector_window.cpp`),
  `app/main.cpp`'s demo scene/material construction.

**Tests:** update `src/scene/tests/`, `src/assets/tests/`,
`src/animation/tests/`, `src/imgui/tests/` for the new field name/shape;
verify a full-color round-trip (non-default RGBA) renders identically to
before the migration where a visual/pixel test already exists.

---

## 5. Migrate `rigidbody_component`: motion vector fields

**Goal:** velocity/pending-velocity/pending-impulse are single `vec2`
fields.

**Deliverables:**
- `src/scene/rigidbody_component.hpp`/`.cpp`: `velocity_x/y` → `vec2
  velocity`; `pending_velocity_x/y` → `vec2 pending_velocity`;
  `pending_impulse_x/y` → `vec2 pending_impulse`. Keep
  `set_linear_velocity(x, y)`/`apply_linear_impulse(x, y)`'s existing
  signatures.
- `src/physics/physics_manager.cpp`: update `sync_pre_step()`/
  `sync_post_step()` to read/write the new fields.

**Tests:** update `src/physics/tests/` for the new field names; keep the
existing velocity/impulse-request-id behavioral tests unchanged in intent
(same request-id-comparison semantics, only the underlying storage shape
changes).

---

## 6. Migrate `Viewport`: `camera_position` vector field

**Goal:** `Viewport`'s camera center is one `vec2` field.

**Deliverables:**
- `src/ui/viewport.hpp`/`.cpp`: `camera_x`/`camera_y` → `vec2
  camera_position`.
- `src/imgui/genie_ui_renderer.cpp`: update camera-rect computation in
  both `render_viewport_forward()`/`render_viewport_deferred()`.
- `src/editor/`'s camera pan/zoom code (the "Pan" tool, per
  `spec/09_editor/DESIGN.md`'s "Camera pan/zoom" section).
- `app/main.cpp`'s demo `Viewport` construction.

**Tests:** update `src/ui/tests/`/`src/imgui/tests/`/`src/editor/tests/`
for the new field name.

---

## 7. Public-API-surface audit: every manager/component reachable via bison

**Goal:** confirm — and where missing, add — a bison field or method for
every public capability of every manager/component, per the root
DESIGN.md's "Every public capability is a bison field or method" decision.

**Deliverables:** for each of `scene_manager`, `asset_manager`,
`event_manager`, `physics_manager`, `audio_manager`, `input_manager`,
`animation_manager`, `video_manager`, `coroutine_manager`, `nav_manager`,
`editor_manager`, and the core scene-graph types (`object`/`layer`/
`scene`/`component` and its subclasses): cross-check the class's public
C++ methods against its own `DESIGN.md`'s documented bison method list;
for any public capability found with no bison method (a plain C++-only
member serving a real application-facing purpose, not an internal helper
or a C++-only callback overload already justified in its `DESIGN.md`, e.g.
`asset_manager::load()`'s `on_complete` overload), add a bison method
wrapper via `addMethod()`.

**Tests:** one smoke test per manager (co-located with that manager's
existing test file) that drives its core capability purely through
`dynamic::call()`/`get_as`/`set` — i.e. the same generic path the C ABI
(step 12) will use — rather than the manager's typed C++ API, proving the
surface is actually reachable generically and not just in C++.

---

## 8. Inventory `genie::server`/`genie::client`/RMI dependencies

**Goal:** a complete, verified list of every file that depends on
`genie::server`, `genie::client`, or a real RMI client/proxy, before
touching any of them.

**Deliverables:** a checklist (can live in this plan or a scratch note) built
from `grep -rl "genie::server\|genie::client\|rmi::proxy\|rmi::client" src/`.
Verified against the actual repository state (all 11 test files below
construct a real `tracking_server : genie::server` + `memory_server_transport`
+ real `bison::rmi::client`/`proxy::dynamic` pair — none of them merely
reference the `genie::server` type in passing):
- `src/server/genie_server.hpp`/`.cpp` (the class itself) — deleted in step 10.
- `src/client/genie_client.hpp`/`.cpp` (the class itself; no overrides, only
  ever referenced from its own two files) — deleted in step 10.
- `src/server/tests/test_genie_context.cpp` — migrated in step 9.
- `src/imgui/tests/test_genie_ui_renderer.cpp`,
  `test_genie_ui_renderer_deferred.cpp`, `test_transform_gizmo.cpp` —
  migrated in step 9.
- `src/editor/tests/test_hierarchy_window.cpp`,
  `test_inspector_window.cpp`, `test_transform_toolbar.cpp`,
  `test_asset_window.cpp`, `test_nav_mesh_editor_window.cpp`,
  `test_editor_manager.cpp`, `test_scene_path.cpp` — all seven construct the
  same real RMI client/proxy pair as the others above and are migrated in
  step 9 (the plan's original "confirm which of these actually need it"
  question resolved to: all of them).
- `src/server/genie_registry.hpp`/`.cpp`, `src/standalone/genie_standalone.hpp`,
  `src/imgui/genie_ui_renderer.hpp` — doc-comment-only mentions (no RMI
  usage), corrected in step 10 to reference only `genie::standalone`.
- `src/CMakeLists.txt` — the `genie_client` CMake target (holds only
  `genie_client.hpp/.cpp`) is removed in step 10; the `genie_server` target
  is a much larger build-organization artifact (nearly all of genie's engine
  sources, not just `genie_server.hpp/.cpp`) — step 10 only removes the two
  `genie_server.hpp/.cpp` lines from its source list; step 11 renames the
  target itself to `genie_core`.
- `spec/17_navigation/DESIGN.md`'s `genie_editor_nav_mesh_editor_window_tests`
  "Known limitation" note and `spec/09_editor/PLAN.md`'s historical mentions —
  left alone; the former is explicitly step 13's job (it predates this
  plan's reorganization and stays accurate about the *pre-migration* state
  until step 13 revisits it), the latter is an append-only implementation
  history, not current-state documentation (see root `CLAUDE.md`).

Re-run the grep after step 9/10 land to confirm the list is empty (excluding
the two now-historical doc mentions above, which intentionally still name
`genie::server` when describing what predated this migration).

**Tests:** none — this is an audit step; its output is the checklist
above, corrected against the actual repository state.

---

## 9. Build a direct in-process test fixture; migrate RMI-based editor tests

**Goal:** every editor-window test exercises `genie::standalone` directly —
constructing objects, getting/setting fields, calling methods in-process —
instead of a real RMI `client`/`proxy` pair over an in-process transport.

**Deliverables:**
- A shared test fixture (e.g. `src/server/tests/genie_standalone_test_fixture.hpp`)
  that constructs a `genie::standalone`, drives it directly, and exposes
  whatever helper accessors the migrated tests need (mirroring what the
  removed RMI harness previously exposed, minus the client/proxy layer).
- Migrate `test_hierarchy_window.cpp`, `test_inspector_window.cpp`,
  `test_transform_toolbar.cpp`, `test_asset_window.cpp`,
  `test_nav_mesh_editor_window.cpp` one at a time to the new fixture.
- Update `src/imgui/tests/test_genie_ui_renderer.cpp`,
  `test_genie_ui_renderer_deferred.cpp`, `test_transform_gizmo.cpp`, and
  `src/server/tests/test_genie_context.cpp` similarly if they construct a
  `genie::server` session rather than a `genie::standalone` one.

**Tests:** every migrated file's existing assertions must still pass
unchanged — this step changes only the test harness, not the behavior
under test. Land each file's migration as its own reviewable change.

---

## 10. Remove `genie::server` and `genie::client`

**Goal:** `genie::standalone` is the only entry point left in the source
tree.

**Deliverables:**
- Delete `src/server/genie_server.hpp`/`.cpp` and
  `src/client/genie_client.hpp`/`.cpp`.
- Fold any wiring logic unique to `genie::server` (not already shared via
  `register_engine_classes()`/`genie::context`) into `genie::standalone`.
- Update `src/CMakeLists.txt` source lists accordingly.
- Update the doc comment in `src/imgui/genie_ui_renderer.hpp` (currently
  mentions `genie::server`/`genie::standalone` together) to reference only
  `genie::standalone`.
- Re-run step 8's grep to confirm zero remaining hits.

**Tests:** full existing test suite builds and passes with
`genie::server`/`genie::client` removed from the source tree.

---

## 11. (Optional, do last) Rename client/server-flavored CMake targets — done

**Goal:** build target names stop implying a client/server split that no
longer exists.

**Deliverables:** the `genie_server` CMake target is renamed to
`genie_core` (not `genie_engine` as originally sketched — that name was
already taken by the INTERFACE convenience target linking `genie_core` +
`genie_standalone`; `genie_core` reflects what the target actually is,
nearly all of genie's engine sources). Purely mechanical: every reference
in `src/CMakeLists.txt` (the target definition plus every
`target_include_directories`/`target_link_libraries`/`target_sources`/
`target_compile_definitions` call and comment naming it), the sibling
comment-only mentions in `src/navigation/tests/CMakeLists.txt`,
`src/audio/tests/CMakeLists.txt`, `src/physics/tests/CMakeLists.txt`,
`src/video/tests/CMakeLists.txt`, and every `DESIGN.md` documenting current
build structure (root `DESIGN.md`, `spec/05_server/DESIGN.md`,
`spec/06_viewport/DESIGN.md`, `spec/10_audio/DESIGN.md`, `spec/13_asset_toolchains/DESIGN.md`,
`spec/07_rendering/DESIGN.md`, `spec/12_input/DESIGN.md`) were updated to
`genie_core`. `PLAN.md`/`spec/09_editor/PLAN.md` (historical implementation
logs, not current-state documentation) were left referencing the old name,
since they describe what was true at the time.

**Tests:** full build + test suite passes after the rename — verified with
a full clean `cmake --build build` (including the `genie` app target) and
`ctest` (781/781 tests pass).

---

## 12. Design and build the bison-ABI dynamic library — done

**Goal:** a host application can embed genie exactly as described in the
root DESIGN.md's "Distributed as a dynamic library" decision.

**Deliverables (as built — see `spec/05_server/DESIGN.md`'s "The
host-application interface" section for the full contract):**
- `include/genie_client_c.h` + `src/genie_client_c.cpp`, mirroring
  `wish_client_c.h`/`wish_client_c.cpp` closely enough that the `.cpp`
  `#include`s `bison_c.cpp`/`rmi_c.cpp` directly to reuse their internal
  handle-wrapping helpers, exactly as `wish_client_c.cpp` does.
- `genie_client_dll` CMake target (`src/CMakeLists.txt`, gated on the new
  `GENIE_BUILD_SHARED` option, `ON` by default), building
  `libgenie_client.so`/`genie_client.dll` with exception-to-error-code/
  null-handle translation at every ABI entry point.
- Generic surface: `genie_instantiate()`/`genie_find_manager()` (a
  `genie_object_handle` — a thin genie-owned wrapper around `rmi_c.h`'s
  `rmi_proxy_handle`/`rmi_proxy_*()`, so the name "RMI" never leaks into
  genie's own public API even though the session-tracked queue underneath
  reuses that machinery) plus `genie_object_get()`/`_set()`/`_call()`/
  `_release()`; `bison_instantiate()`/`bison_call()`/`bison_get_*`/
  `bison_set_*` (from `bison_c.h`, unchanged) for everything reached via a
  plain `bison_handle` instead (scene content nested inside a tree you
  already hold — see `genie_client_c.h`'s doc comment on which handle kind
  applies where).
- Plain C bootstrap functions: `genie_load_scene()`/`genie_unload_scene()`/
  `genie_save_scene()`/`genie_find_scene()` (reach `scene_manager`'s
  `"load"`/`"unload"`/`"save"`/`"find"` bison methods) and
  `genie_find_object()` (a convenience wrapper around `Scene`'s
  `"find_object"` method).
- Two `scene_manager` bison methods added along the way, not anticipated
  by the original plan: `"save"` (previously only `scene::save()` existed,
  C++-only, since it needs a `resource_dir` no bison method signature can
  supply generically — `scene_manager` already holds one) and `"create"`
  (build a scene programmatically, without reading anything from disk,
  then use `"save"` once it's complete — needed so the step's own smoke
  test can build content instead of requiring a pre-shipped fixture file).
- Two bison-side fixes, approved before implementing (per bison's own
  `CLAUDE.md`), discovered by building and testing this surface
  end-to-end: `bison_set_key`/`bison_get_key`/`bison_add_field_key` added
  to `bison_c.h` (no way existed to read/write a `bison::key_t`-valued
  field — e.g. every `object`'s `"id"` — through the C ABI at all), and
  `bison_instantiate()` fixed to respect a class's registered factory
  (it previously called the non-templated `dynamic::instantiate()`, never
  invoking a factory registered via `addClass(..., factory)` — every
  genie content class has one, so `bison_instantiate()` was silently
  handing back a sliced plain `dynamic` that any `dynamic_cast<T*>` a
  caller performed on it would never recognize as the registered
  subclass).

**Tests:** `tests/c_abi/smoke_test.c` — plain C, linking only against
`genie_client_dll` (no genie C++ headers): creates a scene via
`scene_manager`'s `"create"` method, builds a `Layer`+`Object` tree on it
via `bison_instantiate()`/`bison_call()`, saves it to disk, unloads it,
reloads it back under a new name (a genuine persistence round trip through
the ABI alone), walks the reloaded tree by name, reads/writes fields
(`bison_get_string`/`bison_get_key`/`bison_set_key`), calls a mutating
method (`add_child`) and confirms its effect only becomes queryable once
`reindex_objects` runs — registered as a ctest (`genie_c_abi_smoke_test`).
Also: `SaveMethodWritesLoadableSceneFile`/`SaveMethodThrowsForUnknownSceneName`/
`CreateMethodRegistersAnEmptyFindableScene` in
`src/server/tests/test_genie_context.cpp` cover the two new
`scene_manager` methods generically; `bison`'s own test suite gained
`SetGetTests.KeyRoundTrip`/`KeyDoesNotAliasInt`/`KeyNullHandleReturnsNullError`
and `LifecycleTests.InstantiateHonorsRegisteredFactory`.

---

## 13. Close out "Known limitation" notes in the DESIGN.md docs

**Goal:** no subsystem `DESIGN.md` still caveats that code hasn't caught up
to a decision this plan has since implemented.

**Deliverables:** revisit every "Known limitation" flagged as predating an
architectural decision during the design-doc reorganization —
`spec/17_navigation/DESIGN.md`'s editor-test note (step 9), `spec/06_viewport/DESIGN.md`'s
`render_mode` default note (step 2), and any others introduced along the
way — and remove or rewrite them once the corresponding code change has
landed.

**Tests:** none — documentation accuracy pass; confirm by re-grepping the
subsystem docs for "predating"/"Known limitation" language tied to this
migration.

---

## Completion criteria

- No genie source file references `genie::server`, `genie::client`, or
  `bison::rmi::proxy`/`rmi::client` (`grep -rl` returns empty under `src/`).
- `app/main.cpp` offers only `sdl3_gpu`/`web_deferred` as `--renderer`
  choices; a freshly-constructed `Viewport`'s `"render_mode"` defaults to
  `"Deferred"_key`.
- `pose_component`, `light_component`, `text_component`, `material_asset`,
  `animated_mesh_component`, `rigidbody_component`, and `Viewport` all use
  single vector-typed fields (`vec2`/`color3`/`color4`) instead of
  per-component scalar fields; `field_vector_view` and `color3`/`color4`
  exist in `src/math/` with test coverage.
- Every manager/component's documented public behavior is reachable via a
  bison field or method, verified by the generic-dispatch smoke tests from
  step 7.
- A genie C ABI dynamic library exists, builds, and passes the step-12
  smoke test using only its public C header.
- The full existing test suite (migrated/renamed as needed by this plan)
  passes.
- Every "Known limitation" note flagged during this migration's design-doc
  work is resolved or explicitly re-justified.
