# 41_project_extensions -- implementation plan

Implements [DESIGN.md](DESIGN.md). Follow the steps in order; record each
step's status here.

## 1. Extension API and registry

**Status:** Done.

**Goal:** the engine-side types, with no build discovery yet.

**Deliverables:** `src/extensions/` (`extension`, `extension_registry`,
`GENIE_DEFINE_EXTENSION`, `register_component_class()`), added to
`genie_core`; `register_engine_classes()` calls installed extensions'
`register_classes()` before `check_net_attributes()`.

**Tests:** `src/extensions/tests`: id ordering, adding twice is a no-op,
classes registered once across repeated `register_engine_classes()` calls,
installing after a first call still registers, duplicate class name throws
naming both owners, a registered component is listed under `"Component"` and
survives `clone_ptr()`.

## 2. CMake discovery

**Status:** Done. Discovery and generation are tested in script mode, not by configuring a whole tree.

**Goal:** a project with `src/` is compiled in.

**Deliverables:** `cmake/Extensions.cmake` (options, scan, id sanitizing,
`genie_add_extension()`, `extension.cmake`, extension tests), generated
`install_extensions.cpp`, `genie_extensions` linked into `genie` and
`genie_client_dll`, `install_extensions()` called by `app/main.cpp` (server
and `--build` paths) and the C ABI; `.gitignore` rule.

**Tests:** a CMake script test that configures a minimal tree against
`tests/fixtures/extensions/` and checks: a project with `src/` is found, one
without `src/` or without `genie.project` is not, `GENIE_DISABLED_EXTENSIONS`
and `GENIE_ENABLE_EXTENSIONS=OFF` work, colliding ids fail. A fixture
extension built with `genie_add_extension()` into a test executable proves the
entry point links and registers. A build with no extensions still succeeds.

## 3. Application and session hooks

**Status:** Done. "Logged once" is not asserted by a test.

**Goal:** init, close and session hooks.

**Deliverables:** `genie::server` calls `on_app_init`, `on_app_close`,
`on_session_created`, `on_session_destroyed`; `extension_host` on
`genie::context` with `state<T>()`; error handling of DESIGN 5.4.

**Tests:** a recording extension: hook order over start, client connect,
disconnect, stop; sessions ended by `stop()` still get
`on_session_destroyed`; `stop()` twice closes once; managers are non-null in
`on_session_created`; two sessions have separate state; a throwing hook is
logged once and the server keeps running; a throwing `on_app_init` fails
`start()`.

## 4. Scene and tick hooks

**Status:** Done. The calls in `genie_ui_renderer.cpp` (Play, Pause, Stop, Step) have no test: it needs a live renderer.

**Goal:** extension logic runs with the simulation.

**Deliverables:** `extension_host` tracks the simulated scene instance and
frame clock; calls from the session update in `genie_ui_renderer.cpp` (tick
before scripts) and `context::begin_scene_frame()`.

**Tests:** with a deterministic clock: no calls in edit mode; start/stop
paired across Play, Stop, scene switch and session end; pause does not stop
and paused time is not in `dt`; Step gives the fixed `dt`; `dt` is capped; a
velocity set in `on_tick` reaches the body in the same frame.

## 5. Missing extensions

**Status:** Done. The engine already kept the data; only the warning was added. The prefab case has no new test.

**Goal:** content stays usable without its extension (DESIGN 5.5).

**Deliverables:** warning naming the unknown class on scene load; fixes to
load/save if fields are lost.

**Tests:** save a scene with a fixture component, load it in a process
without the fixture, save, load with the fixture again: same field values.
A prefab using it instantiates with a warning.

## 6. Ray casting

**Status:** Done. The bison method is tested directly, not from a Python script.

**Goal:** extensions and scripts can query along a line
([spec/11_physics/DESIGN.md](../11_physics/DESIGN.md), "Ray casting").

**Deliverables:** `physics_manager::ray_cast()` with `ray_cast_options` and
`ray_cast_hit`; the `ray_cast` bison method, usable from scripts as
`genie.physics.ray_cast(...)`; `docs/scripting.md` entry; remove the "Planned"
note from the physics design.

**Tests:** in `src/physics/tests`, stepped with `debug_step()`: closest of two
bodies; point, normal and distance; miss, zero length and unticked scene;
`ignore_object`; triggers skipped by default and hit on request; a ray starting
inside a shape skips it; tilemap hit, including a ramp's slanted normal. A
script test calls the method and checks hit and miss.

## 7. Example, editor check and docs

**Status:** Done, except the manual checks with a cloned project on Windows and Linux.

**Goal:** show it working and tell users how.

**Deliverables:** a small example extension under `tests/fixtures/extensions/`
(platformer-style controller as in DESIGN 6); `docs/extensions.md` (layout,
minimal extension, hooks, naming, troubleshooting); README feature line and
"Further Documentation" row; `docs/building.md` options.

**Tests:** headless test: add the example component through the editor
command, undo, redo, play with injected input, assert the object moves and
jumps only when grounded. One manual check with a project cloned into
`projects/` on Windows and Linux.

## Completion criteria

- A project folder with `src/` copied into `projects/` is built in with no
  edit to engine files, and its component can be added in the editor.
- All hooks of DESIGN 5 are called as specified and covered by tests.
- The engine builds and its tests pass with zero extensions.
- `INDEX.md` status and this plan's step tags are up to date.
