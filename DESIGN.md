# genie — Architecture & Design

## Overview

genie is a 2D game engine built as a set of [bison](https://github.com/binary-dice-games/bison)
classes layered on top of [wish](https://github.com/binary-dice-games/wish)'s
session and rendering infrastructure. A genie application has the same
shape as any other wish application (see "Architectural decisions" below): a
`genie::server` (engine state + renderer) and a `genie::client`
(application logic) connected over a bison RMI transport -- in-memory for
the single-binary `genie` app. wish already provides a renderer abstraction
(SDL3 windowed, web via browser WebGL2) and Dear ImGui draw-command
plumbing; genie reuses that rendering plumbing rather than inventing a
parallel stack.

A genie application hosts a `Viewport` UI element that renders a `scene`
(a tree of `layer`s containing `object`s built from `component`s — pose,
mesh, material, light, text, physics, audio, ...) using whichever renderer
backend is active. Per-session game state (scenes, assets, events, and every
other manager below) lives on `genie::context`, reached the same way wish
reaches `file_service`/`style_service`.

See [PLAN.md](PLAN.md) for the chronological implementation history (useful
for archaeology; not required reading to work in the codebase).

## Architectural decisions

These are settled, project-wide decisions that narrow genie's scope
specifically to keep the design and its maintenance simple. They apply to
every subsystem doc below; where current code hasn't fully caught up to one
of them yet, that subsystem's own `DESIGN.md` says so explicitly (as a
"Known limitation," not as an open design question). See
[MIGRATION_PLAN.md](MIGRATION_PLAN.md) for the ordered steps to bring the
code the rest of the way to this target architecture.

- **Client/server, like every wish application.** A genie application is
  a `genie::server` (extends `wish::server`: renderer, per-session
  `genie::context`, every manager, the editor event pump) plus a
  `genie::client` (extends `wish::client`: the application logic),
  connected over any bison transport. The `genie` app runs both in one
  process over `memory_transport`, the layout wish's own single-binary apps
  use; the embedded C ABI does the same per `genie_create()`. The client
  links no engine code and reaches engine state only with RMI calls, in
  wish's style: it `instantiate()`s scene objects, components and
  materials on the server, `set()`s their fields, `call()`s their bison
  methods to link them (passing objects by their RMI id, as wish passes
  `"children"`), registers the results with the managers, uploads binary
  content into the session sandbox, and builds UI from templates and
  editor windows. Engine behavior every application needs (e.g. pumping
  editor events) belongs on the server, never in application code. This
  replaces an earlier "standalone only, no RMI" decision (MIGRATION_PLAN.md
  steps 8-10 had removed `genie::server`/`genie::client`); they were
  reinstated, and `genie::standalone` removed, so genie applications are
  structured like every other wish application -- see
  `src/server/DESIGN.md`.
- **Distributed as a dynamic library, with a bison-ABI-based interface.**
  genie is bundled as a dynamic library for a host application to embed,
  mirroring wish's own `wish_client_dll`/`wish_client_c.h` pattern. Its
  public interface is a small C ABI built on bison's own object model:
  instantiate/destroy a bison object, get/set a field by key, call a method
  by key — never a bespoke per-feature C export. A handful of plain C
  functions cover what the generic bison model doesn't: loading/unloading/
  saving a scene, and finding an object/manager within a scene by name/id.
- **Every public capability is a bison field or method.** Because the host
  application only ever reaches genie through that bison-ABI surface, an
  object/component/manager's complete public contract — not just its
  persisted state — must be reachable as a bison field or method. A
  capability implemented only as a private/protected C++ member function is
  invisible to the host application. Internal helpers with no reason to be
  host-reachable stay plain C++; the requirement is about the *public* API
  surface of each class, not every line of implementation.
- **Fields for persisted/app-visible state; C++ members for the rest.** Any
  value that should be persisted (`scene::save()`/`load()`) or that a host
  application may need to read/write must be a bison field. Purely
  transient, derived, or implementation-private state (a resolved-asset
  pointer cache, a live engine handle, a spatial index) stays a plain C++
  member — the split already used throughout (e.g.
  `material_component::resolved_material_`, `layer`'s quad-tree,
  `physics_manager`'s `b2BodyId` map) is now a general rule, not a
  case-by-case judgment call.
- **Vector-valued fields, not one scalar field per component.** A logically
  vector-shaped value (a 2D position, a color, a scale) is a single
  vector-typed field, never split into separate per-component scalar
  fields (no `position_x`/`position_y`, no `r`/`g`/`b`/`a` as four fields).
  bison has no native `vec2`/`vec3`/`vec4`/color field type, so a vector
  field is stored as its underlying flat numeric array field and accessed
  through a thin `std::span`-based adaptor — the same approach
  `src/math/field_array_view.hpp` already established for *array*-of-vector
  fields, extended to a *single* vector value; see `src/math/DESIGN.md`.
  This supersedes this codebase's earlier per-iteration convention of
  storing position/scale/tint as separate `*_x`/`*_y`/`r`/`g`/`b`/`a`
  fields — new and updated fields follow the vector-field convention.
- **Only genie's own renderers are supported; `Deferred` is the primary
  mode.** genie targets exactly the renderers it implements itself,
  `sdl3_gpu_renderer` and `web_deferred_renderer` (`src/render/DESIGN.md`).
  wish's own forward-only `sdl3_renderer`/`web_renderer` are not a supported
  configuration — no feature, test, or code path needs to remain compatible
  with them. `Deferred` is the primary, default render mode; `Forward`
  exists only as a fallback for a renderer that cannot support the deferred
  G-buffer pipeline, not as a wish-compatibility path.

## Core abstractions

- **`genie::config`** (`src/config/config.hpp/.cpp`) — the one deliberate
  exception to "state lives on `genie::context`": a process-wide, read-only
  runtime configuration tree, not a session-scoped manager. `load()` parses
  a JSON file (`--config`, default `./genie.json`, via
  `bison::extensions::from_json()`) into a `bison::dynamic` once at startup,
  before any other thread starts; `get_as<T>("a.b.c", dflt)` then reads any
  dotted-path parameter from anywhere in the engine, on any thread, with no
  locking, because the tree is never mutated again after `load()` returns.
  It exists specifically for code that has no `genie::context`/session in
  scope yet (e.g. renderer setup in `main()`), and for values that are
  process-wide by nature (video resolution) rather than per-session.
- **`genie::context`** (`src/server/genie_context.hpp/.cpp`, extends
  `wish::context`) — per-session game state: `scene_manager`, `asset_manager`,
  `event_manager`, and one manager per gameplay subsystem
  (`physics_manager`, `audio_manager`, `input_manager`, `animation_manager`,
  `particle_manager`, `video_manager`, `coroutine_manager`, `nav_manager`,
  `editor_manager`).
  Every manager is a singleton service, created by
  `context::attach_managers()` and special-cased (via
  `context::find_manager()`) in `genie::server::on_create_object()` the
  same way wish special-cases `file_service`/`style_service`.
- **`genie::server`** (`src/server/genie_server.hpp/.cpp`, extends
  `wish::server`) overrides `on_create_context()` to construct a
  `genie::context`, attaches its managers in `on_session_created()`, and
  runs the editor event pump. **`genie::client`**
  (`src/client/genie_client.hpp/.cpp`, extends `wish::client`) adds
  `find_manager(name)` and `ref_proxy()` (wrap an object a method returned
  by reference). Object parameters/results over RMI follow
  `src/scene/ref_param.hpp`. The `genie` app (`app/main.cpp`,
  `app/demo_client.cpp`) is one of each over `memory_transport`.
  `register_engine_classes()`
  (`src/server/genie_registry.hpp/.cpp`) registers every genie bison class
  into a `"genie"` namespace, kept separate from wish's `"wish"` namespace —
  the one exception is `Viewport`, which must register in `"wish"` with
  parent `"Element"_key` (bison's class registry does prototype-chain
  lookups within a single namespace only; see `src/ui/DESIGN.md`).
- **Scene graph** (`src/scene/`) — `scene` → `layer` → `object` →
  `component`, all `bison::cloneable_dynamic<T>`. See `src/scene/DESIGN.md`.
- **Managers** — each gameplay subsystem (physics, audio, input, animation,
  video, navigation, coroutines) owns a manager that steps its own
  simulation once per frame/tick and exposes bison methods callable by a
  `genie::client` over RMI, by server-side code, and through the C ABI by
  a host application; components
  hold only data, never live subsystem state. See each subsystem's own
  `DESIGN.md` for details.

## Render-mode parity policy (project-wide)

A `Viewport` picks a `"render_mode"`: `Forward` or `Deferred` (see
`src/render/DESIGN.md`). Any renderable scene-graph capability genie adds
(text, particles, ...) must work under **every** render mode — prefer a
single mode-agnostic implementation (e.g. the shared text overlay) over
duplicating draw logic per mode. See "Architectural decisions" above for
why `Deferred` is the primary mode and wish's own renderers are out of
scope.

## Directory / build layout

New CMake targets in `src/CMakeLists.txt`:
- `genie_math` — header-only, no dependencies (`src/math/DESIGN.md`).
- `genie_math_dynamic` — header-only, depends on `genie_math` + `bison`
  (the `bison::dynamic` field-bridging helpers).
- Core sources folded into `genie_core` — it compiles bison classes,
  mirroring how wish's `ui_elements` live in `wish_server`:
  `src/assets/*`, `src/scene/*`, `src/ui/viewport.*`,
  `src/imgui/genie_ui_renderer.*`, `src/server/genie_context.*`,
  `src/server/genie_registry.*`, `src/events/*`, and each gameplay
  subsystem's manager sources.
- `GENIE_ENABLE_SDL3_GPU` (default `ON`) — genie's main SDL3 renderer;
  compiles `src/render/sdl3_gpu_renderer.*` and the deferred-rendering
  shaders. See `src/render/DESIGN.md`.
- `GENIE_ENABLE_WEB_DEFERRED` (default `ON`, requires `WISH_ENABLE_WEB=ON`)
  — genie's main web renderer; compiles `src/render/web_deferred_renderer.*`.
  See `src/render/DESIGN.md`.
- `genie_toolchains` (unconditional) — the wish/SDL3/box2d/miniaudio-free
  asset-baking library (`src/toolchains/*`), linked into
  `tools/asset_processor`. See `src/toolchains/DESIGN.md`.
- One GoogleTest target per subsystem (`genie_math_tests`,
  `genie_scene_tests`, `genie_events_tests`, ...), following the pattern in
  each subsystem's own `CMakeLists.txt` entry.

## Component design docs

Each directory below has its own `DESIGN.md` with full detail; read it
before making changes in that directory.

| Directory | Subsystem |
|---|---|
| [src/server/DESIGN.md](src/server/DESIGN.md) | `genie::context`, `genie::server`/`genie::client`, the editor event pump, object references over RMI, class registration, the host-application C ABI |
| [src/math/DESIGN.md](src/math/DESIGN.md) | 2D math library, SIMD batch ops, `bison::dynamic` field bridging |
| [src/assets/DESIGN.md](src/assets/DESIGN.md) | Asset base class, `asset_manager`, texture/material/font/shader/atlas/sound/video assets |
| [src/scene/DESIGN.md](src/scene/DESIGN.md) | Scene graph core: `component`/`object`/`layer`/`scene` |
| [src/ui/DESIGN.md](src/ui/DESIGN.md) | `Viewport` UI element |
| [src/render/DESIGN.md](src/render/DESIGN.md) | Forward + deferred rendering pipelines, culling, batching, material shaders, renderer backends |
| [src/events/DESIGN.md](src/events/DESIGN.md) | Channel-based pub/sub event system |
| [src/audio/DESIGN.md](src/audio/DESIGN.md) | Audio playback, spatialization, music crossfade |
| [src/physics/DESIGN.md](src/physics/DESIGN.md) | Box2D-backed physics, collisions, triggers |
| [src/input/DESIGN.md](src/input/DESIGN.md) | Action-map input system |
| [src/toolchains/DESIGN.md](src/toolchains/DESIGN.md) | Build-time asset baking pipeline (shaders, texture atlases) |
| [src/animation/DESIGN.md](src/animation/DESIGN.md) | Animated mesh (texture-atlas sprite animation) |
| [src/particle/DESIGN.md](src/particle/DESIGN.md) | Particle system: emitters, attractors, simulation, rendering |
| [src/scripting/DESIGN.md](src/scripting/DESIGN.md) | Coroutines for multi-frame game logic |
| [src/video/DESIGN.md](src/video/DESIGN.md) | Video playback |
| [src/navigation/DESIGN.md](src/navigation/DESIGN.md) | Navigation mesh / pathfinding |
| [src/editor/DESIGN.md](src/editor/DESIGN.md) | Editor: Hierarchy, Inspector, gizmo, Asset window |

## Prerequisite bison/wish changes

Two upstream changes were required and are now merged; noted here since
they explain otherwise-surprising behavior:

- **`bison::dynamic::deserialize_instance()`** — `dynamic::deserialize()`
  used to ignore the registered factory for a class, producing plain
  `dynamic` instances instead of the concrete C++ subtype on load.
  `deserialize_instance()` (and `field::deserialize`'s `dynamic_ptr` case)
  now look up the factory, so `scene::load()` reconstructs concrete types.
- **wish's `render_fn_map`** — `imgui_renderer`'s class → render-function
  dispatch is a construction-time parameter (`extra_render_fns`) rather than
  a closed table wish owns exclusively, so genie can register `render_viewport`
  for the `Viewport` class without patching wish. See `src/ui/DESIGN.md`.
- **`wish::standalone::on_create_context()`** — a protected virtual hook
  (mirroring `wish::server`'s), added for the former `genie::standalone`;
  genie now uses `wish::server`'s own hook.

Any future bison/wish change follows the same propose-then-approve process
described in each repo's own `CLAUDE.md`.
