# 38_extensions — native extensions: game components from DLLs

## 1. Purpose and scope

A game built on a **precompiled** genie (the `genie` app, a packaged player
or `genie_client_dll`) adds its own native component classes -- a
character controller, an enemy AI, a game-state system -- without
compiling genie. The game compiles a dynamic library (an **extension**)
against a small C header shipped with genie. At startup genie loads every
extension it finds. Each extension's classes are registered in genie's own
bison class registry, so they behave like any engine component. They
appear in the Inspector's Add Component menu, are saved with scenes and
prefabs, are visible to scripts, RMI, the C ABI and the MCP server, and run
their game logic every frame in play mode.

Not in scope:

- Unloading or hot-reloading an extension while genie runs (section 9).
  Rebuilding an extension requires restarting genie.
- Extensions in the WebAssembly build. There is no `dlopen` there. Section
  9 sketches static linking through the same entry point.
- New render passes, asset types, toolchains or editor windows supplied by
  an extension. v1 covers components and per-session systems.
- Sandboxing. Extension code is native and trusted. A crash in an
  extension crashes genie (unlike scripts, spec/23_scripting/DESIGN.md
  section 5).
- Dependencies between extensions (one extension's class deriving from
  another's or calling it directly). They can still talk through
  bison methods and events.

Files owned or changed:

| Path | Change |
|---|---|
| `include/genie_extension.h` | **new**: the extension ABI, plain C (section 5). The only contract between genie and an extension. |
| `include/genie_extension.hpp` | **new**: header-only C++17 SDK over the C ABI, compiled into the extension (section 6). |
| `cmake/GenieExtension.cmake` | **new**: `genie_add_extension()` helper for extension projects. |
| `src/extensions/` | **new**: `extension_loader`, `dynamic_library_posix.cpp`/`_win.cpp`, `extension_registry`, `extension_component`, `extension_system`, `extension_manager`, `host_api.cpp`. |
| `src/server/genie_server.*`, `genie_context.*` | Load extensions in `start()`; attach `extension_manager`; `find_manager()` falls back to extension systems. |
| `src/imgui/genie_ui_renderer.cpp` | `update_session()` ticks `extension_manager` (section 4.3). |
| `src/scripting/script_routes.cpp` | Route table shared with `extension_manager` (section 4.4). |
| `src/server/project.*`, `app/app_options.*` | `"extensions_dir"` manifest key, `--extension_dirs`, `--no_extensions`. |
| `src/editor/inspector_window.cpp` | Missing-extension component display (section 4.6). |
| `src/packaging/`, build window | Copy extension libraries into a player build (section 4.7). |
| `include/genie_client_c.h` | `genie_add_extension_dir()`. |
| `examples/extensions/character_controller/` | **new**: reference extension. |
| `docs/extensions.md` | **new**: how to write, build and ship an extension. |

## 2. Design goals

1. **One class registry.** Extension classes live in the host process's
   bison registry, the one `register_engine_classes()` fills, in the
   `"genie"` namespace. An extension never owns a registry of its own.
2. **No C++ across the boundary.** Only C types, function pointers and
   opaque handles cross between genie and an extension. An extension
   built with a different compiler, standard library, CRT, debug/release
   setting or bison version than genie still works.
3. **Clear memory ownership.** Every allocation is freed by the side that
   made it, through that side's function (section 7).
4. **Extension components are ordinary components.** Their persisted state
   is bison fields on a host-owned object. Serialization, cloning, undo,
   prefabs, the Inspector, scripting, RMI and MCP work without
   extension-specific code.
5. **The engine API is the bison API.** Every public engine capability is
   already a bison field or method (spec/01_core_architecture/DESIGN.md,
   "Architectural decisions"). The host API exposes generic field, method
   and event access over handles rather than a bespoke function for each
   feature, so it grows when the engine grows.
6. **Stable ABI.** A versioned, append-only function table. An extension
   built against an older minor version keeps loading in newer genie
   releases.

## 3. Why not export bison classes from the DLL directly

The obvious design would have the DLL `#include` bison and genie headers,
build `bison::dynamic` prototypes and hand them to the host. That was
rejected for three reasons:

- **A second registry.** `dynamic::getRegistry()` is a function-local
  `static` in a header (`bison_object.hpp`), and genie links bison and
  `genie_core` statically. A DLL that includes the header gets its own copy
  of the registry. On Windows that always happens. On Linux it depends on
  symbol visibility and load flags. Classes added there are invisible to
  genie. Passing the host's registry pointer in would fix that one
  symptom only.
- **No stable C++ ABI.** `dynamic`, `field`, `std::map`, `std::function`
  and `std::shared_ptr` have layouts that depend on the compiler, the STL,
  `_ITERATOR_DEBUG_LEVEL` and the exact bison revision. Game developers
  would have to rebuild for every genie release with genie's exact
  toolchain. A precompiled genie exists to avoid that.
- **Mismatched allocators.** A `shared_ptr` control block or a
  `std::string` buffer allocated by the DLL's CRT and freed by the host's
  (or the reverse) corrupts the heap on MSVC when the two CRTs differ.

The chosen design has the DLL **describe** its classes in plain C structs.
**The host builds the bison prototypes itself**, in its own registry with
its own allocator (section 4.1). Native behavior is reached through C
function pointers, and native state is an opaque `void*` that only the
DLL allocates and frees.

## 4. Architecture

```
 extension DLL                               genie process (host)
 -------------                               --------------------
 genie_extension_entry(host, out) ---------> extension_loader
   fills genie_ext_registration                 validates, copies descriptors
     components[]  (fields, methods,            extension_registry
                    callbacks)                    addClass("genie", proto, "Component",
     systems[]                                             factory<extension_component>)
                                                per session:
 create(ctx) -> void* state  <-------------     extension_manager
 on_tick(ctx, state, dt)     <-------------       instances: (scene, object id, class) -> state
 destroy(ctx, state)         <-------------       systems:   class -> state
                                                  event routes
 host->call(ref, "set_velocity", params) -->  host_api (function table)
 host->get_float(ref, "speed", &v)       -->    refs, values, events, log
```

### 4.1 Loading and registration (process-wide, once)

`genie::server::start()` calls `extension_loader::load_all(dirs)` after
`register_engine_classes()` and before `wish::server::start()`, so every
class exists before the first session is created. The registry is
process-wide, so loading happens once per process. A second `start()`
(tests, several `genie_create()` handles) only loads directories that
have not been loaded yet.

Search directories, in order:

1. `<executable dir>/extensions/`: extensions shipped with this genie
   install or player build.
2. The project's `"extensions_dir"` (manifest key, default `extensions`,
   resolved against the manifest; spec/26_genie_app_and_demos/DESIGN.md
   section 3.1).
3. `--extension_dirs` (comma-separated) or config key `extensions.dirs`,
   and `genie_add_extension_dir()` for C ABI hosts.

`--no_extensions` (config `extensions.enabled = false`) skips loading. Use
it to recover a project whose extension crashes on load.

**Layout.** Each extension is a subdirectory that holds a manifest named
`genie.extension`:

```json
{
  "name": "mygame.character",
  "version": "1.2.0",
  "library": { "windows": "character.dll", "linux": "libcharacter.so" }
}
```

The manifest lets one project directory carry builds for several platforms,
and keeps the extension's own dependency libraries in the same folder
without genie trying to load them as extensions. Subdirectories are
loaded in name order. A library is opened with `RTLD_NOW | RTLD_LOCAL` on
POSIX, so its symbols never interpose genie's, and with
`LoadLibraryExW(..., LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)` on Windows, so dependencies next to it
are found. The OS-specific code is a `dynamic_library_posix.cpp`/
`dynamic_library_win.cpp` pair behind one header. MSYS2 uses the
`_win` file because it loads Windows DLLs.

**Entry point.** The library exports exactly one required symbol:

```c
GENIE_EXT_EXPORT genie_ext_error
genie_extension_entry(const genie_host_api* host, genie_ext_registration* out);
```

The extension fills `out` with its name, the `GENIE_EXT_API_VERSION` it was
built against and arrays of component and system descriptors (section
5.3). The host then:

1. Checks the version: the major version must equal the host's, and the
   minor version must be no newer. Checks each struct's `struct_size`
   (section 5.1).
2. Validates every descriptor: names non-empty and unique, field types
   known, defaults matching their types, required callbacks present.
3. Checks that no class name is already registered in `"genie"` (engine
   class or an earlier extension). bison has no `removeClass`, so all
   checks run before the first `addClass`.
4. **Copies** every string and value out of the descriptors into
   host-owned storage (`extension_registry`). After `genie_extension_entry`
   returns, genie never reads the descriptor memory again. It keeps only
   the function pointers and the `class_user`/`ext_user` pointers, which
   it passes back unchanged.
5. Builds one bison prototype per class (section 4.2) and calls `addClass`.

If any step fails, the extension is rejected as a whole: none of its
classes are registered. The reason is logged (component `"extensions"`),
and genie keeps starting. The library stays loaded until process exit
either way (section 8, "Never unloaded").

`extension_manager.list_extensions()` (a bison method) reports every
extension found, with its name, version, path, status (`loaded`,
`rejected`, `entry_failed`) and error.

### 4.2 Extension components (data side)

All extension component classes share **one host C++ type**,
`extension_component : public component` (`src/extensions/
extension_component.*`). Each class gets its own prototype:

- `CLASS` = the descriptor's `class_name`, parent `"Component"`,
  namespace `"genie"`, factory `make_factory<extension_component>("genie",
  klass)`. Because the parent is `"Component"`, the Add Component menu
  (`classes_by_category("genie"_key, "Component"_key, ...)`) lists it with
  no editor change.
- One bison field per field descriptor, with its default and attributes
  built from the descriptor: `DisplayName`, `Description`, `Category`,
  `Enum`, `ColorField`, `Angle`, a range, `AssetRef`, `ScriptReadOnly`,
  `ScriptHidden`, `NotAnimatable`. Vector types follow the vector-field
  rule (one flat float-array field, spec/02_math/DESIGN.md).
- Class attributes: `Scriptable` (always), `ScriptAlias` and `EditorIcon`
  when the descriptor gives them, and `Category` defaulting to
  `"Extensions/<extension name>"`.
- One bison method per method descriptor (section 4.5).

The component object holds **only data**. This follows the existing rule
that components hold data and managers own live state
(spec/01_core_architecture/DESIGN.md "Core abstractions", and
`ScriptComponent` in spec/23_scripting/DESIGN.md section 6.2). It
therefore never holds the native `void*` state. Cloning (prefab instances,
the play-mode snapshot, duplicate) copies fields only, and never copies or
double-frees native memory.

### 4.3 Extension manager (behavior side, per session)

`extension_manager` (`"__GenieExtensionManager"`, on `genie::context`,
attached in `attach_managers()`) owns every live native state, the same
way `script_manager` owns Python instances (spec/23_scripting/DESIGN.md
section 8.1):

- `instances_`: (scene, object id, class key) → `{void* state, enabled,
  started, faulted}`. One component per class per object, as with every
  component (spec/04_scene_graph/DESIGN.md, `"components"` keyed by
  class).
- `tick()` reconciles the active scene against `instances_` through the
  layer component index (spec/04_scene_graph/DESIGN.md "Component index"),
  one query per registered extension class. For a new component it calls
  `create`, then `on_enable`, and queues `on_start` for just before that
  instance's first `on_tick`. When a component, its object or its scene
  goes away it calls `on_disable` (if enabled), then `destroy`, which is
  the only place the DLL frees the state. A scene replaced by play-mode
  Stop or File > Open is handled by name, as every manager does
  (spec/21_editor_ux/DESIGN.md section 11).
- Instances exist **only while the simulation runs**
  (`genie::context::simulation`). A class whose descriptor sets
  `GENIE_EXT_RUN_IN_EDITOR` also runs in edit mode, like Unity's
  `ExecuteAlways`.
- Systems (section 4.8) receive `session_start`/`session_end` and
  `on_tick`/`on_late_tick` around the component callbacks.

Tick order in `update_session()` (extends spec/23_scripting/DESIGN.md
section 8.2):

```
input_manager.tick()
extension_manager.tick()        # reconcile; systems on_tick; on_start; on_tick(dt)   <- new
script_manager.tick()
coroutine_manager.tick()
animation / particle / video
physics_manager.tick()          # dispatches collision/trigger routes to both
nav / audio
extension_manager.late_tick()   # on_late_tick(dt), systems on_late_tick              <- new
script_manager.late_tick()
event_manager.dispatch(script channels)
```

Native components tick before scripts, so a script can read or override
what a native controller decided this frame. Both tick after input and
before physics for the same reason scripts do.

### 4.4 Events

A component descriptor lists the event callbacks it wants. The rows are
those of spec/23_scripting/DESIGN.md section 8.6's route table (trigger
and collision enter/exit, animation start/end, particle burst complete,
pointer click/enter/exit, input actions). The table moves from
`script_routes.cpp` into a shared `src/events/object_routes.*`, so scripts
and extensions get the same events with the same arguments and adding a
row serves both. Rules carried over: opt-in per class (a class without
`on_collide` costs nothing per collision), and delivery to the object that
owns the shape or component. Payloads arrive as a borrowed `genie_value`.

Arbitrary channels use `host->subscribe(session, channel, fn, user)`, which
returns a subscription id for `host->unsubscribe`, and
`host->publish(session, channel, source_id, payload)`. A subscription
belongs to the session and is dropped with it. An instance's
subscriptions made with `host->subscribe_for(ctx, ...)` are dropped when
the instance is destroyed.

### 4.5 Methods

A method descriptor registers a bison method on the class prototype. The
host wraps the C callback in a `method_fn`: it builds a callback context,
looks up the instance's native state (it may be `NULL` in edit mode or
before `create`), and passes `params` and `result` as borrowed
`genie_value`s. Extension methods are therefore callable from scripts,
over RMI, through `genie_object_call()` and through MCP, like any engine
method. A callback that returns an error makes the method throw a
`std::runtime_error` inside the host, which the existing RMI and C ABI
error paths convert.

### 4.6 Scenes that use a missing extension

`dynamic::deserialize_instance()` returns a plain `dynamic`, with every
field preserved, when a class is not registered. A scene saved with an
extension component therefore loads without that extension. The
component stays inert (managers query typed classes and skip it) and is
saved back unchanged. The Inspector shows such a component as
"Missing extension component (<class>)" with its raw fields read-only, and
the load logs one warning per missing class. Implementation must verify
this round trip against `object`'s component map and prefab overrides
(spec/24_prefabs/DESIGN.md) before relying on it (section 10).

### 4.7 Packaging and player builds

The editor's Build and headless `--build` (spec/36_asset_packages/
DESIGN.md) copy each project extension directory whose manifest lists a
library for the target platform into the player's `extensions/`. A
player therefore finds them through search directory 1. The extension
libraries are not packed into `.package` files: the OS loader needs real
files on disk.

### 4.8 Systems

A **system** descriptor defines a per-session singleton for game-wide
logic (score, wave spawner, save slots). It is registered as class
`class_name` in `"genie"` with an `extension_system` host type, fields and
methods exactly like a component. `extension_manager` creates one instance
per session at session start (it calls `session_start`, which returns the
native state) and destroys it at session end. It ticks the system before
and after the components (section 4.3) while the simulation runs, or
always with `GENIE_EXT_RUN_IN_EDITOR`. `context::find_manager()` and
`genie_find_manager()` resolve a system by its class name, and scripts
reach it as `genie.find_manager("<name>")`. The system's fields are its
settings and inspectable state.

## 5. The extension ABI (`include/genie_extension.h`)

Plain C, no includes beyond `<stdint.h>`/`<stddef.h>`. The extension does
not link against genie or bison: everything it calls comes through the
`genie_host_api` table it receives.

### 5.1 Versioning

- `GENIE_EXT_API_VERSION_MAJOR`/`_MINOR`. The major version changes only
  when a struct layout or a function's meaning changes. Minor versions only
  **append** members to the ends of structs.
- Every struct crossing the boundary starts with `uint32_t struct_size`.
  The host reads only members that lie within the extension's
  `struct_size` and uses defaults for the rest. An extension checks
  `host->struct_size` before calling a function newer than the host it
  runs on (the C++ SDK does this).
- `GENIE_EXT_EXPORT` is `__declspec(dllexport)` on Windows (MSVC and
  MinGW) and `__attribute__((visibility("default")))` elsewhere. It is
  applied only to `genie_extension_entry`.

### 5.2 Handles and values

| Type | What it is | Lifetime |
|---|---|---|
| `genie_session` | Opaque, one per genie session. | Valid inside callbacks for that session. |
| `genie_ref` | Opaque **weak** reference to a host object (object, component, layer, scene, manager, asset). | *Borrowed* refs (in callback contexts, results of lookups) are valid until the callback returns. `ref_retain` gives an *owned* ref, released with `ref_release`. Using a ref whose object was destroyed returns `GENIE_EXT_E_EXPIRED`, never a dangling access. |
| `genie_value` | Opaque host-owned `bison::dynamic` used for method params and results, event payloads and structured data. | Created by `value_create`, freed by `value_release`. Borrowed when the host passes one in. |
| `genie_hash` | `uint32_t` bison key: FNV-1a with the most significant bit set, as `bison::key_t`. | Value type. The C++ SDK computes it at compile time with the same algorithm, and `host->key(name)` computes it at run time. |
| `genie_ext_error` | `int32_t`: `GENIE_EXT_OK`, `_E_INVALID_ARG`, `_E_NOT_FOUND`, `_E_TYPE`, `_E_EXPIRED`, `_E_BUFFER_TOO_SMALL`, `_E_WRONG_THREAD`, `_E_METHOD_FAILED`, `_E_VERSION`, `_E_INTERNAL`. | `host->last_error(session, buf, len)` returns the message of the last failure on this thread. |

### 5.3 Registration descriptors (filled by the extension)

```c
typedef enum genie_ext_type {
  GENIE_EXT_BOOL, GENIE_EXT_INT, GENIE_EXT_FLOAT, GENIE_EXT_STRING,
  GENIE_EXT_KEY,        /* bison key_t: enums, ids */
  GENIE_EXT_VEC2, GENIE_EXT_COLOR3, GENIE_EXT_COLOR4,
  GENIE_EXT_FLOAT_ARRAY, GENIE_EXT_INT_ARRAY,
  GENIE_EXT_OBJECT_ID,  /* key_t id of an object in the same scene */
  GENIE_EXT_ASSET       /* string asset path + AssetRef(asset_class) */
} genie_ext_type;

typedef struct genie_ext_field_desc {
  uint32_t struct_size;
  const char* name;            /* field key */
  genie_ext_type type;
  genie_ext_default dflt;      /* union by type; arrays: pointer + count */
  const char* display_name;    /* optional */
  const char* description;     /* optional */
  const char* category;        /* optional */
  uint32_t flags;              /* HIDDEN, READ_ONLY, SCRIPT_HIDDEN, ANGLE,
                                  NOT_ANIMATABLE, HAS_RANGE */
  float range_min, range_max;
  const char* const* enum_names; uint32_t enum_count;  /* KEY enums */
  const char* asset_class;     /* GENIE_EXT_ASSET */
} genie_ext_field_desc;

typedef struct genie_ext_method_desc {
  uint32_t struct_size;
  const char* name;
  const char* description;
  const genie_ext_field_desc* params; uint32_t param_count;  /* schema */
  genie_ext_error (*fn)(const genie_ext_ctx* ctx, void* state,
                        genie_value params, genie_value result);
} genie_ext_method_desc;

typedef struct genie_ext_component_desc {
  uint32_t struct_size;
  const char* class_name;      /* unique; "mygame.CharacterController" */
  const char* display_name, *category, *script_alias, *icon;
  uint32_t flags;              /* GENIE_EXT_RUN_IN_EDITOR, ... */
  const genie_ext_field_desc* fields;   uint32_t field_count;
  const genie_ext_method_desc* methods; uint32_t method_count;
  uint64_t event_mask;         /* routes from section 4.4 */
  void* class_user;            /* passed back in ctx->class_user */
  /* callbacks: create/destroy required, the rest optional (NULL) */
  genie_ext_error (*create)(const genie_ext_ctx*, void** out_state);
  void (*destroy)(const genie_ext_ctx*, void* state);
  genie_ext_error (*on_enable)(const genie_ext_ctx*, void* state);
  genie_ext_error (*on_start)(const genie_ext_ctx*, void* state);
  genie_ext_error (*on_tick)(const genie_ext_ctx*, void* state, float dt);
  genie_ext_error (*on_late_tick)(const genie_ext_ctx*, void* state, float dt);
  genie_ext_error (*on_disable)(const genie_ext_ctx*, void* state);
  genie_ext_error (*on_event)(const genie_ext_ctx*, void* state,
                              genie_hash route, genie_value payload);
} genie_ext_component_desc;

typedef struct genie_ext_system_desc {   /* same shape, session-scoped */
  uint32_t struct_size;
  const char* class_name, *display_name, *description;
  uint32_t flags;
  const genie_ext_field_desc* fields;   uint32_t field_count;
  const genie_ext_method_desc* methods; uint32_t method_count;
  void* class_user;
  genie_ext_error (*session_start)(const genie_ext_ctx*, void** out_state);
  void (*session_end)(const genie_ext_ctx*, void* state);
  genie_ext_error (*on_tick)(const genie_ext_ctx*, void* state, float dt);
  genie_ext_error (*on_late_tick)(const genie_ext_ctx*, void* state, float dt);
} genie_ext_system_desc;

typedef struct genie_ext_registration {
  uint32_t struct_size;
  uint32_t api_version;        /* GENIE_EXT_API_VERSION */
  const char* name, *version;
  const genie_ext_component_desc* components; uint32_t component_count;
  const genie_ext_system_desc* systems;       uint32_t system_count;
  void* ext_user;
  void (*shutdown)(void* ext_user);   /* optional, at process shutdown */
} genie_ext_registration;
```

Every callback receives a **context**, a host-owned struct that is valid
only during the call:

```c
typedef struct genie_ext_ctx {
  uint32_t struct_size;
  const genie_host_api* host;
  genie_session session;
  genie_ref self;              /* the component (or system) object */
  genie_ref object;            /* owning object; NULL for systems */
  genie_ref scene;             /* NULL for systems outside a scene */
  void* class_user, *ext_user;
} genie_ext_ctx;
```

### 5.4 Host API (`genie_host_api`, filled by genie)

One `const` table, valid from `genie_extension_entry` until `shutdown`
returns. Groups:

- **Basics:** `struct_size`, `api_version`, `key(name)`, `log(session,
  level, msg)` (engine log, component = extension name),
  `last_error(...)`.
- **Fields on a ref** (mirrors `bison_c.h`): `get_/set_` + `bool`, `int`,
  `float`, `string` (caller buffer + `len_out`), `key`, `float_array` and
  `int_array` (caller buffer + `count_out`), `vec2`/`color` (fixed-size
  arrays), `has_field`. Writes go through the same paths as an RMI `set()`.
  A field with a setter (`pose_component` position, rotation, scale) must
  be written through its method so culling stays correct
  (spec/04_scene_graph/DESIGN.md). The C++ SDK's `pose` helpers do that.
- **Methods:** `call(ref, method, params, out_result)`. This is the
  general path to every engine capability: `rigidbody` velocity and
  impulses, `audio_manager` playback, `prefab_manager.instantiate`,
  `input_manager` action queries, `scene_manager` loads.
- **Navigation:** `find_manager(session, name)`,
  `object_find_component(object, class)`,
  `object_add_component(object, class)`, `object_parent`,
  `object_child_count`/`object_child_at`, `scene_find_object(scene, id)`,
  `scene_find_object_by_name`, `ref_class(ref)`, `ref_id(ref)` (an object's
  stable `"id"`). Wrappers over existing bison methods are kept in the
  table only where the generic `call` would be awkward in C.
- **Refs:** `ref_retain`, `ref_release`, `ref_valid`.
- **Values:** `value_create`, `value_release`, the typed get/set family as
  for refs plus `set_ref`/`get_ref` (an object parameter or result,
  in-process convention of spec/05_server/DESIGN.md "Object references over
  RMI"), `value_to_json`/`value_from_json`.
- **Events:** `subscribe`, `subscribe_for`, `unsubscribe`, `publish`
  (section 4.4).
- **Threads:** `post(session, fn, user)` queues `fn(ctx, user)` to run on
  the next tick under the session lock. It is the only host function that
  may be called from a thread of the extension's own (section 8).

## 6. C++ SDK (`include/genie_extension.hpp`)

Header-only and compiled entirely inside the extension. It is a
convenience layer: genie never sees its types. It provides:

- `genie::ext::component<T>` and `genie::ext::system<T>` CRTP bases. The
  extension writes a normal C++ class with `on_start()`, `on_tick(float)`,
  `on_collide(ref other, value contact)`, and so on. The SDK generates the
  C callbacks, which `new` the object in `create` and `delete` it in
  `destroy` (in the DLL's own heap), and sets `event_mask` from the
  handlers `T` defines.
- `field<float> speed{"speed", 5.f, display("Speed"), range(0, 20)}`
  declarations that build the field descriptors, plus typed accessors
  (`self.get(speed)`, `self.set(speed, v)`) that read the host-owned field
  through the host table.
- `method<&T::jump>("jump", params...)`.
- `ref`, `value` and `subscription` RAII wrappers over the handles that
  release them in their destructors.
- Thin typed helpers over common engine methods (`pose(obj).position()`,
  `rigidbody(obj).set_velocity(v)`, `input(session).action("jump")`). Each
  is just `call()` with fixed keys.
- `constexpr` FNV-1a `key("name")`, identical to bison's.
- A `GENIE_EXTENSION(name, version, components..., systems...)` macro that
  defines `genie_extension_entry`.
- **Exception firewall:** every generated trampoline catches all
  exceptions, logs them through `host->log` and returns an error, so no
  C++ exception crosses into genie.

`cmake/GenieExtension.cmake`'s `genie_add_extension(target NAME VERSION
...)` builds a `SHARED` library with hidden visibility, sets
`RPATH=$ORIGIN` on Linux, writes the `genie.extension` manifest and
installs both into `extensions/<name>/`. The SDK (`genie_extension.h`,
`.hpp`, the CMake helper) ships in a precompiled genie release under
`sdk/`.

Example (the reference extension in `examples/extensions/`):

```cpp
struct character_controller : genie::ext::component<character_controller> {
  static constexpr const char* class_name = "mygame.CharacterController";
  static inline field<float> speed{"speed", 4.f, display("Speed"), range(0, 20)};
  static inline field<float> jump_impulse{"jump_impulse", 6.f};

  void on_tick(float dt) {
    vec2 move = input().axis2("move");
    rigidbody().set_velocity(move * get(speed));
    if (input().pressed("jump")) rigidbody().apply_impulse({0, get(jump_impulse)});
  }
};
GENIE_EXTENSION("mygame.character", "1.0.0", character_controller);
```

## 7. Memory ownership

| Memory | Allocated by | Freed by | Rule |
|---|---|---|---|
| Descriptors and their strings | Extension | Extension (or static) | The host copies them during `genie_extension_entry`. The extension may free them as soon as it returns. |
| `void*` instance / system state | Extension (`create`, `session_start`) | Extension (`destroy`, `session_end`) | The host only stores the pointer and passes it back. It never dereferences, copies or frees it. |
| Component / system field data | Host (bison object) | Host | Reached only through `get_*`/`set_*`. |
| `genie_value` | Host (`value_create`, or host-provided) | Host (`value_release`) | A borrowed value passed into a callback is not released by the extension. A value returned by `call()` in `out_result` is owned by the caller. |
| `genie_ref` (owned) | Host (`ref_retain`) | Host (`ref_release`) | Weak, so retaining never keeps an object alive. Owned refs still alive at session end are freed by the host and logged as a leak. |
| Strings and arrays out | Caller's buffer | Caller | The host writes into the caller's buffer and reports the needed length (`_E_BUFFER_TOO_SMALL`). It never returns memory for the extension to free. |
| Strings and arrays in | Caller | Caller | The host copies them before returning. |
| `genie_host_api`, `genie_ext_ctx` | Host | Host | The table stays valid until shutdown. A context is valid only during its call. |

No allocation ever crosses sides to be freed, so the two sides may use
different CRTs and heaps.

## 8. Constraints and invariants

- **Threading.** All component and system callbacks for one session run
  on that session's render-loop tick under the session lock, or on an RMI
  dispatch thread for methods, under the dispatch write lock. Callbacks for
  one session are therefore never concurrent with each other. Callbacks
  for *different* sessions may run concurrently, so extension globals must
  be thread-safe. Session state belongs in a system. Host functions other
  than `post`, `key`, `log` and `last_error` called outside a callback
  return `GENIE_EXT_E_WRONG_THREAD`. The host checks this with a
  thread-local "current callback session".
- **In-process caller scope.** While an extension calls back into the
  engine, the host runs it as an in-process caller. Object params and
  results use `dynamic_ptr`, not session-table ids, even when the outer
  call came in over RMI. `host_api.cpp` clears
  `wish::detail::current_context` for the duration of the call, so
  `set_ref_result()` does not register ids in the client's table
  (spec/05_server/DESIGN.md).
- **No exceptions across the boundary.** Every host function catches
  everything and returns an error code. An extension callback must not
  throw (C ABI). The SDK enforces this.
- **Faulting.** A callback that returns an error marks the instance
  **faulted**: it is logged with extension, class, object and message, gets
  no further callbacks until play restarts, and still has `destroy` called.
  Other instances keep running. `extension_manager.status()` exposes
  per-instance state to the Log panel, the Inspector and MCP, mirroring
  spec/23_scripting/DESIGN.md section 8.4. A crash (access violation)
  cannot be caught and terminates genie.
- **Never unloaded.** Prototypes registered by an extension call its
  function pointers, so a loaded library is never `dlclose`d/`FreeLibrary`d.
  At server shutdown every session ends (all `destroy`/`session_end`), then
  each `shutdown` is called once, and the OS unloads the library at process
  exit.
- **Class names** are global across engine and extensions. Use a
  reverse-DNS or game prefix (`"mygame.CharacterController"`). A collision
  rejects the whole later extension (section 4.1).
- **Data-only components.** Native state never lives in a field or in
  `userdata`, so cloning and serialization stay safe (section 4.2).
- **Platforms.** Linux (`.so`), MSYS2 and native Windows MSVC (`.dll`).
  Because the ABI is plain C, an MSVC-built genie loads a MinGW-built
  extension and the reverse. That case is covered by a test (section 10).
  The wasm build ignores the extension settings and logs that extensions
  are unsupported.

## 9. Design decisions

| Decision | Chosen | Rejected and why |
|---|---|---|
| Boundary type | Plain C ABI plus a header-only C++ SDK | Exporting C++ bison classes: second registry, no stable C++ ABI, mismatched allocators (section 3). |
| Who builds prototypes | The host, from copied descriptors | The DLL building `dynamic` objects: needs bison C++ in the DLL. |
| Engine API shape | Generic fields, methods and events over handles, plus a few navigation helpers | One C function per engine feature: large, always behind the engine, and against decision 5 / spec 01's bison-ABI rule. |
| Where native state lives | `extension_manager`, keyed like script instances | A `void*` in the component: copied by `clone_ptr()` (prefabs, play snapshot), causing double frees and shared state. |
| Object handles | Weak refs that return `_E_EXPIRED` | Raw pointers: dangling after a destroy. Strong refs: an extension could keep a scene alive after unload. |
| Discovery | Subdirectory plus `genie.extension` manifest | Loading every `*.dll` in a folder: picks up the extension's own dependency DLLs, and one folder cannot hold several platform builds. |
| Hot reload | Not in v1; restart genie | Needs instance-state migration, safe unloading while prototypes reference function pointers, and bison class removal (a bison change). It can be added later: destroy all instances, end play, unload, reload, re-register (requires a bison `removeClass`). |
| wasm | Not supported | A future `GENIE_STATIC_EXTENSIONS` CMake list could compile extensions into a custom wasm build and call each one's entry point (renamed per extension) through the same registration path. |
| Tick position | Before scripts | After scripts: a script could not override the frame's native decision. |

## 10. Testing

- `tests/extensions/test_ext/`: a test extension written in **C** (proving
  no C++ dependency) with one component (all field types, two methods,
  every lifecycle callback recording calls into a system's state) and one
  system. A second, deliberately broken extension covers a version
  mismatch, a duplicate class name and a bad descriptor.
- `genie_extensions_tests` (GoogleTest, `GenieServerTest`-based):
  registration (the class is in `"genie"` under `"Component"`, fields have
  their attributes), rejection rules (nothing registered on failure),
  lifecycle order (create → enable → start → tick... → disable → destroy,
  `on_start` before the first tick across same-frame instances), play-mode
  gating and `RUN_IN_EDITOR`, clone safety (prefab instantiate and play
  snapshot never share state), weak refs (`_E_EXPIRED` after object
  removal), event routing, method calls over RMI and from a Python script,
  faulting, `WRONG_THREAD` from a foreign thread, `post`, save/load round
  trip, and the missing-extension round trip (section 4.6).
- A check in the test build that the test extension's library imports no
  `bison`/`genie` symbols (`nm -D`/`dumpbin /imports`).
- Windows CI: load a MinGW-built test extension into the MSVC build.
- The reference `character_controller` extension builds against the
  installed `sdk/` only, and a `--mode=game --exit_after_frames` run moves
  the character from a scripted input map.

## 11. Integration boundaries

- **Depends on:** spec/01_core_architecture (registry namespace,
  bison-ABI and data-only-component rules), spec/04_scene_graph (component
  index, setters, serialization), spec/05_server (`start()`,
  `find_manager()`, ref conventions, C ABI), spec/23_scripting (lifecycle
  model, tick order, route table, faulting), spec/26_genie_app_and_demos
  (project manifest, CLI), spec/36_asset_packages (player build output).
- **bison / wish:** no changes required for v1. All registration uses the
  existing `addClass(ns, proto, parent, factory)` and attribute types.
  Hot reload would need a bison `dynamic::removeClass()`. Any such change
  follows the propose-then-approve process in `CLAUDE.md`.
- **Used by:** game projects; `genie_client_dll` hosts
  (`genie_add_extension_dir()`); scripts and MCP see extension classes
  through reflection with no further work.
- **Coupling to watch:** the shared event route table (section 4.4) is
  now part of the extension ABI. Its route ids are stable `genie_hash`es
  of route names, and rows may be added but never renamed.
