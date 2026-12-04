# 41_project_extensions -- C++ game code compiled in from project folders

## 1. Purpose and scope

A game often needs behaviour that does not belong in the engine: components
specific to a genre or to one project, such as the player controller of a 2D
platformer. An **extension** is C++ code that lives with a project and is
compiled into genie:

```
projects/
  my_platformer/          usually its own git repository
    genie.project
    assets/
    src/                  the extension: present = compiled in
      extension.cpp
      player_controller_component.{hpp,cpp}
    tests/                optional
```

Cloning the repository into `projects/` and rebuilding is all it takes. Its
components appear in the editor's Add Component menu and its logic runs in play
mode and in the game.

Engine background: components and the class registry
([04](../04_scene_graph/DESIGN.md), [05](../05_server/DESIGN.md)), the
projects layout ([26](../26_genie_app_and_demos/DESIGN.md) section 3.1),
scripts ([23](../23_scripting/DESIGN.md)).

### 1.1 Not in scope

- Loading extensions at run time (DLL/shared object plugins) and hot reload.
  A code change means rebuild and restart.
- A stable ABI or engine version negotiation. Extensions compile against the
  engine sources they are built with.
- New asset types, toolchains in `genie_asset_processor`, renderer passes,
  editor panels and MCP tools. The hooks here do not prevent them later.
- Downloading or managing project repositories.
- A reusable platformer controller shipped with genie.

## 2. Decisions

| Decision | Why |
|---|---|
| Static compile and link, discovered by CMake. | Extensions use C++ engine types and the process-wide bison registry directly. A plugin ABI would restrict both. |
| Each extension has an explicit entry point, called from a generated source file. | A linker drops unreferenced objects of a static library, so self-registering globals are unreliable. |
| Extensions are *installed* by the applications, not by `genie_core`. | Engine tests stay independent of whichever game repositories happen to be cloned. |
| Every compiled-in extension is active, whichever project is open. | A genre extension may serve several projects. An extension that must be limited to one project checks the project name (section 5). |
| Extension classes register in the `"genie"` namespace. | The Inspector, undo commands, prefabs, scripts, networking, animation and MCP all look components up there. No second lookup path. |
| An extension is one object per process; per-session state is held separately. | The C ABI can run several sessions in one process. |

## 3. Build

### 3.1 Discovery

`cmake/Extensions.cmake` scans `${GENIE_PROJECTS_DIR}/*/`. A directory is an
extension when it holds `genie.project` **and** a `src/` directory with at
least one `.cpp` file. Sources are `src/**/*.{cpp,hpp,h}`, globbed with
`CONFIGURE_DEPENDS` so new files and newly cloned projects are picked up by the
next build (re-run CMake if a generator misses it). Configure prints one line
per extension found.

| Cache option | Default | Meaning |
|---|---|---|
| `GENIE_ENABLE_EXTENSIONS` | `ON` | `OFF` builds the plain engine. |
| `GENIE_PROJECTS_DIR` | `${CMAKE_SOURCE_DIR}/projects` | Where to look. |
| `GENIE_DISABLED_EXTENSIONS` | empty | Folder names to skip, e.g. one that does not compile. |

### 3.2 Targets

- The **extension id** is the folder name lowercased, with every character
  outside `[a-z0-9_]` replaced by `_`. Two folders with the same id are a
  configure error.
- Each extension is a static library `genie_ext_<id>` linked to `genie_core`,
  so engine headers, third-party public headers and feature definitions
  (`GENIE_VIDEO_ENABLED`, ...) match the engine's.
- Include paths: the repository root (`#include "src/scene/scene.hpp"`), as
  inside the engine; bison's and wish's roots, as `genie_core` exports them;
  and the extension's own `src/`.
- Engine private dependencies (Box2D, miniaudio, FFmpeg) stay private. Use the
  managers that wrap them.
- Optional `src/extension.cmake` is included after the target exists
  (`GENIE_EXTENSION_TARGET` names it), for extra libraries or definitions.
- A generated `install_extensions.cpp` and the extension libraries form
  `genie_extensions`, linked by the `genie` app and `genie_client_dll`.
  With no extensions it is an empty function.
- `genie_asset_processor` does not link extensions.
- Optional `tests/*.cpp` becomes `genie_ext_<id>_tests` (GoogleTest) when
  `GENIE_BUILD_TESTS` is on.

A compile error in any extension fails the build; `GENIE_DISABLED_EXTENSIONS`
is the way around it.

### 3.3 Repository hygiene

genie's `.gitignore` ignores `projects/*/` except the tracked `demo` project
and `packages` submodule, so a cloned game repository does not show up in
engine changes.

## 4. Key abstractions (`src/extensions/`)

| Type | Role |
|---|---|
| `extension` | Base class with virtual hooks, all no-ops by default. |
| `extension_registry` (namespace) | Process-wide list of installed extensions, in id order. Not called `extensions`: bison has a namespace of that name. |
| `extension_host` | Per-session dispatcher owned by `genie::context`: frame clock, scene start/stop tracking, per-session extension state. |
| `GENIE_DEFINE_EXTENSION(Class)` | Defines the entry point. CMake sets a per-target `GENIE_EXTENSION_ENTRY` that names it, so the source does not depend on the folder name. |

`install_extensions()` (generated) adds each extension to the registry. It is
idempotent and applications call it before `register_engine_classes()`.

## 5. Public API contract

```cpp
namespace bdg::genie {

struct extension_app_info {
  const project* current_project;  // null without a project
  bool editor;                     // the editor workspace, not the player
};

class extension {
 public:
  virtual ~extension() = default;
  virtual const char* name() const = 0;

  virtual void register_classes() {}
  virtual void on_app_init(const extension_app_info&) {}
  virtual void on_app_close() {}
  virtual void on_session_created(context&) {}
  virtual void on_session_destroyed(context&) {}
  virtual void on_scene_start(context&, scene&) {}
  virtual void on_tick(context&, scene&, float dt) {}
  virtual void on_scene_stop(context&) {}
};

}  // namespace bdg::genie
```

### 5.1 When each hook runs

| Hook | Called from | Notes |
|---|---|---|
| `register_classes` | end of `register_engine_classes()`, after the engine and wish classes, before `check_net_attributes()` | Also runs for `--build`. Once per process. |
| `on_app_init` | `genie::server::start()`, after class registration, before sessions are accepted | "App" is the server's lifetime, so the app, the browser build and the C ABI behave alike. |
| `on_app_close` | `genie::server::stop()`, after sessions ended | Once per successful init. |
| `on_session_created` | `genie::server::on_session_created()`, after `attach_managers()` | Managers are available. |
| `on_session_destroyed` | `genie::server::on_session_destroyed()` | Release per-session state. |
| `on_scene_start` | before the first simulated frame of an active scene instance | Play in the editor, or the game. Never in edit mode. |
| `on_tick` | each simulated frame, after input and network receive, **before** scripts, coroutines, animation and physics | A velocity set here is simulated this frame. |
| `on_scene_stop` | when that scene instance is switched away from or unloaded, Play stops, or the session ends | Paired with `on_scene_start`. Pause does not stop. The scene may already be gone, hence no `scene&`. |

`dt` is seconds since the previous simulated frame, capped at 0.1. It excludes
paused time and is the fixed step length for editor Step, as with the engine
managers' `reset_clock()`.

Session and scene hooks run on the thread that owns the session at that point
(the render thread for scene and tick hooks) with the session write lock held.
Do not block, and do not take the lock again. Extensions run in id order.
Application order is not a dependency mechanism.

### 5.2 Registering classes

A component derives from `genie::component`, implements `clone_ptr()` and
registers a prototype with parent `"Component"_key`, exactly like an engine
component (`src/scene/trigger_component.cpp` is a short model). Display name,
category, icon and field attributes drive the Inspector. `ScriptAlias`,
`Scriptable` and the net attributes work unchanged.

Class names share one namespace with the engine and other extensions. Prefix
them with the project (`MarioPlayerController`). `register_component_class()`,
the helper extensions use, throws `std::runtime_error` naming both owners when
the name is taken; startup fails instead of silently keeping one of them.

### 5.3 Engine access

`context&` exposes every session manager (`input_manager`, `physics_manager`,
`audio_manager`, `event_manager`, ...). Process singletons (`genie::config`,
logging, `perf::monitor`) are used as in engine code. Per-session extension
state goes in `context.extensions->state<T>(*this)`, default-constructed on
first use and destroyed with the session. State tied to one scene is released
in `on_scene_stop`.

Components hold configuration in fields; runtime state belongs in the session
state, keyed by object id, as the physics and audio managers do. Never keep an
`object*` across frames.

In a multiplayer session, skip objects that `network_manager::is_remote()`
reports as replicas.

### 5.4 Failures

- `register_classes` and `on_app_init` exceptions stop startup with the
  extension's name.
- Exceptions from other hooks are caught and logged, naming extension and
  hook; the same message is logged once, not every frame.
- A crash in extension code crashes genie. There is no isolation.

### 5.5 Scenes whose extension is missing

Opening a scene or prefab that uses a component class absent from this build
must not fail. The component is inactive and a warning names the class.
Saving a binary scene must keep its fields; PLAN step 5 verifies this and
fixes the engine if it does not. Prefab instantiation skips unknown
components with a warning today (`src/scene/prefab_codec.cpp`).

## 6. Example: a platformer player controller

```cpp
class platformer_extension : public genie::extension {
 public:
  const char* name() const override { return "platformer"; }

  void register_classes() override { register_mario_player_controller(); }

  void on_tick(genie::context& ctx, genie::scene& sc, float dt) override {
    // For each object with a MarioPlayerController and a RigidbodyComponent:
    //   x = ctx.input_manager->action_value("move") * run_speed
    //   jump on action_pressed("jump") while grounded
    //   (ctx.physics_manager->ray_cast downward, ignoring itself)
    //   rigidbody->set_linear_velocity(x, y)
  }
};

GENIE_DEFINE_EXTENSION(platformer_extension)
```

`run_speed` and `jump_speed` are component fields, so a level designer tunes
them in the Inspector.

Ground detection uses `physics_manager::ray_cast()`, added with this project
([spec/11_physics/DESIGN.md](../11_physics/DESIGN.md), "Ray casting"). A wide
character casts one ray from each foot corner.

## 7. Extensions and scripts

Python scripts remain the first choice for scene-specific logic: no rebuild.
An extension is for logic that needs C++ speed, engine internals, or a
reusable component with typed Inspector fields.

## 8. Constraints

- An extension's code is part of the binary: anyone building with a cloned
  project runs its C++ and `extension.cmake` with their own privileges. Only
  clone repositories you trust.
- The WebAssembly build compiles extensions too, so they must be portable or
  guard platform code.
- A packaged game needs the executable that was built with its extensions;
  `src/` is not part of any package.
- Engine API changes may break extensions. Projects pin the genie commit they
  build with in their own README.
