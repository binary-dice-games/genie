# genie — Architecture & Design

## Overview

genie is a 2D game engine built as a set of [bison](https://github.com/binary-dice-games/bison)
classes layered on top of [wish](https://github.com/binary-dice-games/wish)'s
session, RMI, and rendering infrastructure. wish already provides a
transport-agnostic remote-object tree, a renderer abstraction (SDL3 windowed,
web via browser WebGL2), and Dear ImGui draw-command plumbing; genie reuses
all of it rather than inventing a parallel rendering stack.

A genie application hosts a `Viewport` UI element that renders a `scene`
(a tree of `layer`s containing `object`s built from `component`s — pose,
mesh, material, light, text, physics, audio, ...) using whichever renderer
backend is active. Per-session game state (scenes, assets, events, and every
other manager below) lives on `genie::context`, reached the same way wish
reaches `file_service`/`style_service`.

See [PLAN.md](PLAN.md) for the chronological implementation history (useful
for archaeology; not required reading to work in the codebase).

## Core abstractions

- **`genie::context`** (`src/server/genie_context.hpp/.cpp`, extends
  `wish::context`) — session-scoped state: `scene_manager`, `asset_manager`,
  `event_manager`, and one manager per gameplay subsystem
  (`physics_manager`, `audio_manager`, `input_manager`, `animation_manager`,
  `video_manager`, `coroutine_manager`, `nav_manager`, `editor_manager`).
  Every manager is a session-scoped singleton service, special-cased in
  `genie::server`/`genie::standalone`'s `on_create_object()` override the
  same way wish special-cases `file_service`/`style_service`.
- **`genie::server`** (extends `wish::server`) and **`genie::standalone`**
  (extends `wish::standalone`, used by the `genie` app) both override
  `on_create_context()` to construct a `genie::context` and attach its
  managers in `on_session_created()`. `register_engine_classes()`
  (`src/server/genie_registry.hpp/.cpp`) registers every genie bison class
  into a `"genie"` namespace, kept separate from wish's `"wish"` namespace —
  the one exception is `Viewport`, which must register in `"wish"` with
  parent `"Element"_key` (bison's class registry does prototype-chain
  lookups within a single namespace only; see `src/ui/DESIGN.md`).
- **Scene graph** (`src/scene/`) — `scene` → `layer` → `object` →
  `component`, all `bison::cloneable_dynamic<T>`. See `src/scene/DESIGN.md`.
- **Managers** — each gameplay subsystem (physics, audio, input, animation,
  video, navigation, coroutines) owns a per-session manager that steps its
  own simulation once per frame/tick and exposes RMI methods; components
  hold only data, never live subsystem state. See each subsystem's own
  `DESIGN.md` for details.

## Render-mode parity policy (project-wide)

A `Viewport` picks a `"render_mode"`: `Forward` or `Deferred` (see
`src/render/DESIGN.md`). Any renderable scene-graph capability genie adds
(text, particles, ...) must work under **every** render mode — prefer a
single mode-agnostic implementation (e.g. the shared text overlay) over
duplicating draw logic per mode.

**Main renderers vs. compatibility renderers.** genie's own
`sdl3_gpu_renderer` and `web_deferred_renderer` (`src/render/`) are genie's
two main renderer backends — built by default and the only ones new code is
required to be tested against. wish's own `sdl3_renderer`/`web_renderer`
(forward-only) remain selectable via `--renderer sdl3`/`web` for
compatibility but are not a testing requirement for new scene-graph
features. Neither main renderer implements the forward path's offscreen-
target primitives, so a `Forward`-mode `Viewport` only actually draws today
under a demoted, compatibility-only wish renderer — `Deferred` mode against
`sdl3_gpu_renderer`/`web_deferred_renderer` is the tested, required-to-pass
configuration.

## Directory / build layout

New CMake targets in `src/CMakeLists.txt`:
- `genie_math` — header-only, no dependencies (`src/math/DESIGN.md`).
- `genie_math_dynamic` — header-only, depends on `genie_math` + `bison`
  (the `bison::dynamic` field-bridging helpers).
- Core sources folded into `genie_server` (not `genie_client` — it compiles
  bison classes, mirroring how wish's `ui_elements` live in `wish_server`):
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
| [src/server/DESIGN.md](src/server/DESIGN.md) | `genie::context`, server/standalone wiring, class registration |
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
  (mirroring `wish::server`'s) so `genie::standalone` can attach its own
  session context/managers; used by the `genie` app.

Any future bison/wish change follows the same propose-then-approve process
described in each repo's own `CLAUDE.md`.
