# 38_extensions — native extensions: game components from DLLs

## 1. Purpose and scope

A game built on a **precompiled** genie (the `genie` app, a packaged player
or `genie_client_dll`) adds its own native component classes, such as a
character controller or an enemy AI, without compiling genie. An
**extension** is a folder with three parts:

- a manifest;
- class definitions written in JSON or YAML;
- a dynamic library the game compiles against one C header shipped with
  genie.

At startup genie reads the definitions and builds the classes in its own
bison class registry. It then loads the library, which binds C callbacks to
the classes' lifecycle, methods and events. Extension components behave
like engine components:

- they appear in the Inspector's Add Component menu;
- they are saved with scenes and prefabs;
- scripts, RMI, the C ABI and the MCP server can reach them;
- their game logic runs every frame in play mode;
- they receive engine events and publish their own.

Not in scope:

- Per-session systems or singletons. v1 has components only. Game-wide
  state lives in a component on a "game" object.
- Unloading or hot-reloading an extension while genie runs (section 9).
- Extensions in the WebAssembly build: it has no `dlopen` (section 9).
- New render passes, asset types, toolchains or editor windows from an
  extension.
- Sandboxing. Extension code is native and trusted, so a crash in an
  extension crashes genie (unlike scripts, spec/23_scripting/DESIGN.md
  section 5).
- Class inheritance between extensions. Extensions still talk through
  events and bison methods.

Files owned or changed:

| Path | Change |
|---|---|
| `include/genie_extension.h` | **new**: the extension ABI, plain C (section 5). The only binary contract between genie and an extension. |
| `include/genie_extension.hpp` | **new**: header-only C++17 SDK over the C ABI, compiled into the extension (section 6). |
| `cmake/GenieExtension.cmake` | **new**: `genie_add_extension()` helper for extension projects. |
| `src/extensions/` | **new**: `extension_loader`, `class_definition` (parser and validator), `dynamic_library_posix.cpp`/`_win.cpp`, `extension_registry`, `extension_component`, `extension_manager`, `host_api.cpp`. |
| `src/events/engine_channels.*` | **new**: the table of engine-published channels and their default listen scope (section 4.5), shared with scripting's route table (`src/scripting/script_routes.cpp`). |
| `src/server/genie_server.*`, `genie_context.*` | Load extensions in `start()`; attach `extension_manager`. |
| `src/imgui/genie_ui_renderer.cpp` | `update_session()` ticks `extension_manager` (section 4.4). |
| `src/server/project.*`, `app/app_options.*` | `"extensions_dir"` manifest key, `--extension_dirs`, `--no_extensions`. |
| `src/editor/inspector_window.cpp` | Display of unbound and missing extension components (section 4.7). |
| `src/packaging/`, build window | Copy extensions into a player build (section 4.8). |
| `include/genie_client_c.h` | `genie_add_extension_dir()`. |
| `examples/extensions/character_controller/` | **new**: reference extension. |
| `docs/extensions.md` | **new**: how to write, build and ship an extension. |

## 2. Design goals

1. **One class registry.** Extension classes live in the host process's
   bison registry, the one `register_engine_classes()` fills, in the
   `"genie"` namespace. An extension never owns a registry of its own.
2. **Classes are data, behavior is code.** A class's shape (fields,
   defaults, Inspector hints, method signatures, events) is a bison-style
   JSON/YAML document that genie reads itself. The library supplies only
   behavior, bound by name.
3. **No C++ across the boundary.** Only C types, function pointers and
   opaque handles cross between genie and the library. An extension built
   with a different compiler, standard library, CRT, debug/release setting
   or bison version than genie still works.
4. **Clear memory ownership.** Every allocation is freed by the side that
   made it, through that side's own function (section 7).
5. **Extension components are ordinary components.** Their persisted state
   is bison fields on a host-owned object. Serialization, cloning, undo,
   prefabs, the Inspector, scripting, RMI and MCP need no extension-specific
   code.
6. **The engine API is the bison API.** Every public engine capability is
   already a bison field, method or event channel
   (spec/01_core_architecture/DESIGN.md, "Architectural decisions"). The
   host API is generic field, method and event access over handles, with
   a versioned, append-only function table.

## 3. Why not export bison classes from the DLL

Having the library `#include` bison and build `bison::dynamic` prototypes
itself was rejected:

- **A second registry.** `dynamic::getRegistry()` is a function-local
  `static` in a header (`bison_object.hpp`). genie links bison and
  `genie_core` statically, so a library that includes the header gets its
  own registry, which genie never sees. This always happens on Windows and
  depends on symbol visibility on Linux.
- **No stable C++ ABI.** `dynamic`, `field`, `std::map`, `std::function`
  and `shared_ptr` layouts depend on the compiler, the STL,
  `_ITERATOR_DEBUG_LEVEL` and the bison revision. Games would have to
  rebuild for every genie release with genie's exact toolchain.
- **Mismatched allocators.** Memory allocated by one CRT and freed by
  another corrupts the heap on MSVC.

genie builds the prototypes itself, in its own registry and with its own
allocator, from a definition document. Native behavior is reached through
C function pointers. Native state is an opaque `void*` that only the
library allocates and frees.

## 4. Architecture

```
 extension folder                          genie process (host)
 ----------------                          --------------------
 genie.extension (manifest)        -----> extension_loader
 classes.yaml (class definitions)  -----> class_definition: parse (bison from_yaml/
                                            from_json), validate, build prototypes
 libcharacter.so                   -----> dlopen; genie_extension_entry(host, binder)
   host->bind_component(b, "mygame.CharacterController", &callbacks, user)
   host->bind_method(b, "mygame.CharacterController", "jump", fn, user)
                                          check every class/method is bound
                                          addClass("genie", proto, "Component",
                                                   factory<extension_component>)
                                          per session: extension_manager
 create(ctx) -> void* state       <-----    instances: (scene, object id, class) -> state
 on_tick / on_event / method fn   <-----    subscriptions from "listen"
 host->emit(ctx, "mygame.coin", payload) ->   event_manager.send(channel, object id, ...)
 host->call(ref, "set_velocity", p, &r)  ->   any engine bison method
```

### 4.1 Discovery

`genie::server::start()` calls `extension_loader::load_all(dirs)` after
`register_engine_classes()` and before `wish::server::start()`, so every
class exists before the first session. The registry is process-wide, so
each directory is loaded once per process. Later `start()`s (tests,
several `genie_create()` handles) skip directories that are already
loaded.

Search directories, in order:

1. `<executable dir>/extensions/`: extensions shipped with this genie
   install or player build.
2. The project's `"extensions_dir"` (manifest key, default `extensions`,
   resolved against the manifest; spec/26_genie_app_and_demos/DESIGN.md
   section 3.1).
3. `--extension_dirs` (comma-separated) or config `extensions.dirs`, and
   `genie_add_extension_dir()` for C ABI hosts.

`--no_extensions` (config `extensions.enabled = false`) skips libraries but
still reads definitions, so a project whose extension crashes can still be
opened and edited (section 4.7).

Each extension is a subdirectory, loaded in name order, that holds a
`genie.extension` manifest:

```json
{
  "name": "mygame.character",
  "version": "1.2.0",
  "classes": ["classes.yaml"],
  "library": { "windows": "character.dll", "linux": "libcharacter.so" }
}
```

`"classes"` lists definition files: `.json` or `.yaml`/`.yml`, relative to
the folder. `"library"` is optional: an extension may contain only data,
for example components that scripts drive. Per-platform library names
let one project carry builds for several platforms, and the extension's
own dependency libraries can sit next to its library without genie trying
to load them.

### 4.2 Class definitions

A definition document is parsed with bison's
`extensions::from_yaml()`/`from_json()` into a `bison::dynamic`, then
validated and turned into prototypes by `class_definition`. Its shape
follows bison's own `describe` output, a class key plus `fields` and
`methods` maps. It adds explicit types and genie's attributes, because
bison does not serialize attributes and plain JSON/YAML cannot tell `4`
(int) from `4.0` (float) or express vectors, enums and asset references:

```yaml
classes:
  - class: mygame.CharacterController
    display_name: Character Controller
    description: Moves the player from the "move"/"jump" input actions.
    category: Gameplay            # default "Extensions/<extension name>"
    script_alias: character       # obj.character in scripts
    icon: directions_run          # genie Material Symbols name
    run_in_editor: false          # tick in edit mode too (Unity ExecuteAlways)

    fields:
      speed:        { type: float, default: 4.0, display_name: Speed, range: [0, 20] }
      jump_impulse: { type: float, default: 6.0 }
      state:        { type: enum, values: [Idle, Walk, Jump], default: Idle, read_only: true }
      tint:         { type: color4, default: [1, 1, 1, 1] }
      target:       { type: object_id, description: Object to follow. }
      footstep:     { type: asset, asset_class: SoundAsset }
      debug_path:   { type: vec2_array, hidden: true }

    methods:
      jump:
        description: Jump now if grounded.
        params:  { height: { type: float, default: 1.0 } }
        returns: { jumped: { type: bool } }
      reset: {}

    events:
      listen:
        collision_begin: {}                # engine channel, scope from its table (self)
        on_player_pause: {}                # input action, scope any
        mygame.coin_collected: { scope: any }
        mygame.door_opened:    { scope: field, field: target }
      emit:
        mygame.landed:
          description: Sent when the character touches ground after a jump.
          payload: { fall_speed: { type: float } }
```

| Field `type` | bison storage | Inspector / attributes |
|---|---|---|
| `bool`, `int`, `float`, `string` | same | `range: [min, max]` for numbers |
| `enum` | `key_t` of the value name | `Enum` table from `values` |
| `key` | `key_t` | |
| `vec2`, `color3`, `color4` | one flat float-array field (spec/02_math/DESIGN.md vector-field rule) | `ColorField` for colors |
| `float_array`, `int_array`, `vec2_array` | float/int array | |
| `angle` | `float`, radians | `Angle` |
| `object_id` | `key_t` object id (spec/04_scene_graph/DESIGN.md), never a pointer | object picker |
| `asset` | `string` path | `AssetRef(asset_class)` (spec/04_scene_graph "Referencing assets from the scene tree") |

Common field keys: `default`, `display_name`, `description`, `category`,
`hidden`, `read_only` (Inspector and scripts), `script_hidden`,
`animatable` (default true). Every class gets `Scriptable`, parent
`"Component"`, namespace `"genie"` and the factory
`make_factory<extension_component>("genie", klass)`. Because its parent
is `"Component"`, the Add Component menu
(`classes_by_category("genie"_key, "Component"_key, ...)`) lists it with
no editor change. Method `params`/`returns` use the same field syntax.
They become the method's input/output schema, which `describe`, MCP and
scripting already read, and the host checks and defaults the params
before calling the bound function.

**Validation** runs before anything is registered: known types, defaults
that match their types, unique class names (unique across the engine and
earlier extensions too, since bison has no `removeClass`), valid
identifiers, and known scopes. A definition error rejects the whole
extension: nothing is registered, the error names the file and the key, and
genie keeps starting.

**Why data instead of C structs.** The definition is the same kind of
bison document as a wish template or a `.scene`. Reading it needs no native
code, which brings four benefits:

- The Inspector, MCP and docs see the real class shape even when the
  library is missing or fails to load (section 4.7).
- A designer can change a default or a range without recompiling.
- The binary ABI shrinks to binding plus the host table, so there are no
  descriptor structs to version.
- The schema follows the bison idiom of prototypes being data.

The cost is that definition and code can drift apart. Binding validation
catches that at load time (section 4.3), and typed SDK accessors check
field types when they are bound (section 6).

### 4.3 Binding behavior: how the library registers callbacks and methods

After the definitions are validated, the loader opens the library
(`RTLD_NOW | RTLD_LOCAL` on POSIX, so its symbols never interpose genie's;
`LoadLibraryExW(..., LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)` on Windows, so dependencies next to it
are found; a `dynamic_library_posix.cpp`/`_win.cpp` pair behind one header,
where MSYS2 uses `_win` because it loads Windows DLLs). It then calls the
one exported symbol:

```c
GENIE_EXT_EXPORT genie_ext_error
genie_extension_entry(const genie_host_api* host, genie_ext_binder* binder);
```

Inside the entry point the library binds behavior **by name** to the
classes genie has already parsed:

```c
static const genie_ext_component_callbacks cc_callbacks = {
  sizeof(genie_ext_component_callbacks),
  cc_create, cc_destroy,                 /* required */
  NULL, cc_on_start, cc_on_tick, NULL,   /* on_enable, on_start, on_tick, on_late_tick */
  NULL, cc_on_event                      /* on_disable, on_event */
};

genie_ext_error genie_extension_entry(const genie_host_api* host, genie_ext_binder* b) {
  if (host->api_major != GENIE_EXT_API_MAJOR) return GENIE_EXT_E_VERSION;
  host->bind_component(b, "mygame.CharacterController", &cc_callbacks, NULL);
  host->bind_method(b, "mygame.CharacterController", "jump",  cc_jump,  NULL);
  host->bind_method(b, "mygame.CharacterController", "reset", cc_reset, NULL);
  host->set_shutdown(b, my_shutdown, NULL);
  return GENIE_EXT_OK;
}
```

- `bind_component(binder, class, callbacks, class_user)`: the host
  **copies** the callbacks struct (up to its `struct_size`) and keeps the
  `class_user` pointer to pass back in every context.
- `bind_method(binder, class, method, fn, user)`: binds one method declared
  in the definition. The host registers a bison `method` on the
  prototype, with the definition's description and param/return schema,
  whose `method_fn` calls `fn` (section 4.6).
- `set_shutdown(binder, fn, user)`: optional, runs once at process
  shutdown.
- The binder is valid only during the entry call. Binding an undeclared
  class or method fails at once with `GENIE_EXT_E_NOT_FOUND`.

After the entry returns, the loader checks that **every** class in the
definitions has `create`/`destroy` bound and **every** declared method is
bound. It then calls `addClass` for each class. An entry that returns an
error, or an incomplete binding, makes the extension **unbound**: its
classes are still registered from the definitions, with no behavior
(section 4.7), and the reason is logged under component `"extensions"`.
`extension_manager.list_extensions()` reports name, version, path, status
(`bound`, `unbound`, `rejected`) and error.

### 4.4 Extension components and their lifecycle

All extension classes share **one host C++ type**, `extension_component :
public component`. The component holds **only data**, its bison fields,
like every component (spec/01_core_architecture/DESIGN.md "Core
abstractions"; `ScriptComponent` in spec/23_scripting/DESIGN.md section
6.2). It never holds the native `void*`, so cloning (prefab instances,
the play-mode snapshot, duplicate) never copies or double-frees native
memory.

`extension_manager` (`"__GenieExtensionManager"` on `genie::context`,
attached in `attach_managers()`) owns the live native state, as
`script_manager` owns Python instances (spec/23_scripting/DESIGN.md section
8.1):

- `instances_`: (scene, object id, class key) → `{void* state, enabled,
  started, faulted, subscriptions}`.
- `tick()` reconciles the active scene against `instances_` with one
  component-index query per bound class (spec/04_scene_graph/DESIGN.md
  "Component index"). For a new component it calls `create`, makes the
  `listen` subscriptions (4.5), calls `on_enable`, and queues `on_start`
  for just before the instance's first `on_tick`. When the component, its
  object or its scene goes away, it calls `on_disable` (if enabled), drops
  the subscriptions, then calls `destroy`, the only place the library
  frees the state. A scene replaced by play-mode Stop or File > Open is
  handled by name, as every manager does (spec/21_editor_ux/DESIGN.md
  section 11).
- Instances exist only while the simulation runs
  (`genie::context::simulation`), or always for `run_in_editor` classes.

Tick order in `update_session()` (extends spec/23_scripting/DESIGN.md
section 8.2):

```
input_manager.tick()
extension_manager.tick()        # reconcile; on_start; on_tick(dt)     <- new
script_manager.tick()
coroutine_manager.tick()
animation / particle / video
physics_manager.tick()          # dispatches collision/trigger channels
nav / audio
extension_manager.late_tick()   # on_late_tick(dt)                     <- new
script_manager.late_tick()
event_manager.dispatch(game channels)   # custom channels: scripts + extensions
```

Native components tick before scripts, so a script can read or override
what a native controller decided this frame. Both tick after input and
before physics.

### 4.5 Events: listening and emitting

Events are `event_manager` channels (spec/08_events/DESIGN.md): a channel
key, a `source_id` object id and a payload `dynamic`. Engine systems,
scripts (`genie.publish`) and extensions all use the same channels, so
each can hear the others.

**Listening.** A class's `events.listen` maps a channel name to a scope:

| Scope | Receives events whose `source_id` is | Typical use |
|---|---|---|
| `self` | the component's own object | collisions, triggers, pointer, animation end |
| `any` | anything | input actions, game-wide events |
| `field` (`field: <name>`) | the object id currently in that `object_id` field | following a target's events |

When a listen entry omits its scope, genie uses the default from
`src/events/engine_channels` for engine channels, and `any` for every
other channel. That shared table lists every engine-published channel with
its payload fields and default scope (`collision_begin`/`_end`,
`trigger_enter`/`_exit`, `pointer_click`/`_enter`/`_exit`,
`animation_start`/`_end`, `particle_burst_complete`, input action
channels, `scene_loaded`, ...). Scripting's route table
(spec/23_scripting/DESIGN.md section 8.6) is built from the same table,
and `docs/extensions.md` lists it.

`extension_manager` subscribes once per instance (for `field` scope it
re-subscribes when the field changes, checked each tick) and delivers to
the bound `on_event(ctx, state, const genie_ext_event* ev)`, where `ev` has
`channel`, `source_id` and a borrowed `payload` value. Delivery happens
when that channel is dispatched: during physics for collision and trigger
events, and at the end-of-frame game-channel dispatch for custom
channels, which `extension_manager` adds its listened channels to.
Delivery is never synchronous inside `emit`, so one component cannot
re-enter another mid-callback. Faulted, disabled or not-yet-created
instances receive nothing. Declaring listens in the definition means
subscriptions follow the instance lifecycle with no manual cleanup.
`host->subscribe(ctx, channel, source_id)` and `host->unsubscribe(ctx,
id)` add runtime subscriptions owned by the instance, delivered to the
same `on_event` and dropped when the instance is destroyed.

**Emitting.** `host->emit(ctx, channel, payload)` sends on
`event_manager` with `source_id` = the component's object.
`host->emit_from(ctx, channel, source_id, payload)` sends on behalf of
another object. The host deep-copies the payload, so the caller keeps
and releases its own value. A channel in the class's `events.emit` table
is documented to scripts, MCP and the docs, and its payload is checked
against the declared fields (a mismatch logs a warning once per
channel). Emitting an undeclared channel is allowed but logs a warning
once, which catches typos. Scripts hear extension events with
`self.subscribe("mygame.landed", fn)`, and extensions hear script
`genie.publish` events through `listen`.

### 4.6 Methods

A bound method's host `method_fn` runs four steps:

1. Check and default `params` against the declared schema.
2. Look up the instance's native state, which is `NULL` in edit mode or
   before `create`; the function must handle that.
3. Call `fn(ctx, state, params, result)` with borrowed values.
4. Check `result` against `returns`.

The method can therefore be called from scripts (`obj.character.jump(2.0)`),
over RMI, through `genie_object_call()`, through MCP and from other
extensions (`host->call`), like any engine method. An error return
becomes a `std::runtime_error` inside the host, which the existing RMI and
C ABI error paths convert. A method on a faulted instance fails with
`GENIE_EXT_E_FAULTED`.

### 4.7 Unbound and missing extensions

- **Unbound** (definitions valid, library absent for this platform, not
  loadable, entry failed, binding incomplete, or `--no_extensions`): the
  classes are registered from the definitions with no callbacks. Scenes
  load, the Inspector edits the fields normally, saving works, nothing
  ticks, and methods fail with "extension <name> not loaded". The
  Inspector shows an "Extension not loaded" note on the component.
- **Missing** (the extension folder itself is absent): the class is not
  registered. A scene using it **still loads**:
  `dynamic::deserialize_instance()` returns a plain `dynamic` with every
  field preserved when a class is unknown. The component stays inert,
  because managers query typed classes, and is saved back unchanged. The
  Inspector shows "Missing extension component (<class>)" with its raw
  fields read-only. The load logs one warning per missing class.
  Implementation must confirm the round trip through `object`'s component
  map, `scene::save()` and prefab overrides (spec/24_prefabs/DESIGN.md)
  with a test, and fix any path that drops unknown components (section 10).

### 4.8 Packaging and player builds

The editor's Build and headless `--build` (spec/36_asset_packages/
DESIGN.md) copy each project extension folder (manifest, definitions and
the target platform's library with its neighbors) into the player's
`extensions/`, where search directory 1 finds them. Extensions are not
packed into `.package` files, because the OS loader needs real files.

## 5. The extension ABI (`include/genie_extension.h`)

Plain C, with no includes beyond `<stdint.h>`/`<stddef.h>`. The library
does not link against genie or bison: everything it calls comes through
the `genie_host_api` table.

### 5.1 Versioning

- `GENIE_EXT_API_MAJOR`/`_MINOR`. The major version changes only when a
  struct layout or a function's meaning changes. Minor versions only
  **append** members to the ends of structs.
- Every struct crossing the boundary starts with `uint32_t struct_size`.
  The host reads only members within the library's `struct_size` (missing
  callbacks count as `NULL`). The library checks `host->struct_size`
  before calling a function newer than the host it runs on (the SDK does
  this).
- The definition document has its own `format: 1` key, versioned
  independently.
- `GENIE_EXT_EXPORT` is `__declspec(dllexport)` on Windows (MSVC and
  MinGW) and `__attribute__((visibility("default")))` elsewhere, and is
  applied only to the entry point.

### 5.2 Handles and values

| Type | What it is | Lifetime |
|---|---|---|
| `genie_session` | Opaque, one per genie session. | Valid in callbacks for that session. |
| `genie_ref` | Opaque **weak** reference to a host object (object, component, layer, scene, manager, asset). | *Borrowed* refs (in contexts, from lookups) are valid until the callback returns. `ref_retain` gives an *owned* ref, released with `ref_release`. Using a ref whose object was destroyed returns `GENIE_EXT_E_EXPIRED`, never a dangling access. |
| `genie_value` | Opaque host-owned `bison::dynamic`: method params and results, event payloads. | `value_create`/`value_release`. Borrowed when the host passes one in. |
| `genie_hash` | `uint32_t` bison key: FNV-1a with the most significant bit set, as `bison::key_t`. | Value type. The SDK computes it at compile time, and `host->key(name)` at run time. |
| `genie_ext_error` | `int32_t`: `GENIE_EXT_OK`, `_E_INVALID_ARG`, `_E_NOT_FOUND`, `_E_TYPE`, `_E_EXPIRED`, `_E_FAULTED`, `_E_BUFFER_TOO_SMALL`, `_E_WRONG_THREAD`, `_E_METHOD_FAILED`, `_E_VERSION`, `_E_INTERNAL`. | `host->last_error(buf, len)` returns the last failure's message on this thread. |

### 5.3 Callbacks (implemented by the library)

```c
typedef struct genie_ext_ctx {          /* host-owned, valid during the call */
  uint32_t struct_size;
  const genie_host_api* host;
  genie_session session;
  genie_ref self;                       /* the component */
  genie_ref object;                     /* its object */
  genie_ref scene;
  void* class_user;                     /* from bind_component */
  void* method_user;                    /* from bind_method; NULL elsewhere */
} genie_ext_ctx;

typedef struct genie_ext_event {
  uint32_t struct_size;
  genie_hash channel;
  genie_hash source_id;
  genie_value payload;                  /* borrowed */
} genie_ext_event;

typedef struct genie_ext_component_callbacks {
  uint32_t struct_size;
  genie_ext_error (*create)(const genie_ext_ctx*, void** out_state);   /* required */
  void (*destroy)(const genie_ext_ctx*, void* state);                  /* required */
  genie_ext_error (*on_enable)(const genie_ext_ctx*, void* state);
  genie_ext_error (*on_start)(const genie_ext_ctx*, void* state);
  genie_ext_error (*on_tick)(const genie_ext_ctx*, void* state, float dt);
  genie_ext_error (*on_late_tick)(const genie_ext_ctx*, void* state, float dt);
  genie_ext_error (*on_disable)(const genie_ext_ctx*, void* state);
  genie_ext_error (*on_event)(const genie_ext_ctx*, void* state, const genie_ext_event*);
} genie_ext_component_callbacks;

typedef genie_ext_error (*genie_ext_method_fn)(
    const genie_ext_ctx*, void* state, genie_value params, genie_value result);
```

### 5.4 Host API (`genie_host_api`, filled by genie)

One `const` table, valid from the entry call until `shutdown` returns.
Groups:

- **Basics:** `struct_size`, `api_major`/`api_minor`, `key(name)`,
  `log(ctx_or_null, level, msg)` (engine log, component = extension name),
  `last_error`.
- **Binding** (only during the entry call): `bind_component`,
  `bind_method`, `set_shutdown`.
- **Fields on a ref** (mirrors `bison_c.h`): `get_`/`set_` + `bool`, `int`,
  `float`, `string` (caller buffer + `len_out`), `key`, `float_array`/
  `int_array` (caller buffer + `count_out`), `vec2`/`color` (fixed arrays),
  `field_type`, `has_field`. Writes take the same path as an RMI `set()`.
  A field with a setter (`pose_component` position, rotation, scale) must
  be written through its method so culling stays correct
  (spec/04_scene_graph/DESIGN.md). The SDK's `pose` helper does that.
- **Methods:** `call(ref, method, params, out_result)`. This is the
  general path to every engine capability: rigidbody velocity and
  impulses, `audio_manager` playback, `prefab_manager.instantiate`,
  `input_manager` queries, `scene_manager` loads, and other extensions'
  methods.
- **Navigation:** `find_manager(ctx, name)`, `object_find_component(object,
  class)`, `object_add_component(object, class)`, `object_parent`,
  `object_child_count`/`object_child_at`, `scene_find_object(scene, id)`,
  `scene_find_object_by_name`, `ref_class`, `ref_id`.
- **Refs:** `ref_retain`, `ref_release`, `ref_valid`.
- **Values:** `value_create`, `value_release`, the typed get/set family
  plus `get_ref`/`set_ref` (object params and results, in-process convention
  of spec/05_server/DESIGN.md "Object references over RMI"),
  `value_to_json`/`value_from_json`.
- **Events:** `emit`, `emit_from`, `subscribe`, `unsubscribe` (4.5).
- **Threads:** `post(session, fn, user)` queues `fn(ctx, user)` for the
  next tick under the session lock. It is the only session function an
  extension's own threads may call (section 8).

## 6. C++ SDK (`include/genie_extension.hpp`)

Header-only and compiled entirely inside the library; genie never sees its
types.

- `genie::ext::component<T>` CRTP base. The game writes a C++ class with
  `on_start()`, `on_tick(float)`, `on_event(const event&)`, and so on. The
  SDK generates the C callbacks: `create` does `new T`, `destroy` does
  `delete` (in the library's heap), and absent handlers stay `NULL`.
- `field<float> speed{"speed"}`: a typed accessor for a field declared in
  the definition, `get(speed)`/`set(speed, v)`. At bind time the SDK
  checks each declared accessor's type with `host->field_type()` against
  the class prototype and fails the binding on a mismatch, so drift
  between the YAML and the code is caught at load time.
- `GENIE_BIND(T, "mygame.CharacterController", methods(&T::jump, ...))` and
  `GENIE_EXTENSION(binds...)`, which define `genie_extension_entry`.
  Methods take and return `value`.
- `on<"mygame.door_opened">(&T::on_door)`: typed dispatch from `on_event`
  by channel.
- `emit("mygame.landed", value{{"fall_speed", v}})`.
- `ref`, `value` and `subscription` RAII wrappers that release in their
  destructors.
- Thin helpers over common engine methods (`pose(obj)`, `rigidbody(obj)`,
  `input()`). Each is `call()` with fixed keys.
- `constexpr` FNV-1a `key("name")`, identical to bison's.
- An **exception firewall**: every generated trampoline catches all
  exceptions, logs them and returns an error, so nothing throws into genie.

`genie_add_extension(target NAME VERSION CLASSES classes.yaml)` builds a
`SHARED` library with hidden visibility and `RPATH=$ORIGIN` on Linux,
writes the manifest, validates the definitions with
`genie --check_extension <dir>` at build time when a genie binary is
available, and installs everything into `extensions/<name>/`. The SDK
ships with a precompiled genie release under `sdk/`.

```cpp
struct character_controller : genie::ext::component<character_controller> {
  field<float> speed{"speed"}, jump_impulse{"jump_impulse"};

  void on_tick(float dt) {
    rigidbody().set_velocity(input().axis2("move") * get(speed));
  }
  value jump(const value& p) {
    bool ok = grounded_;
    if (ok) rigidbody().apply_impulse({0, get(jump_impulse) * p.get<float>("height")});
    return value{{"jumped", ok}};
  }
  void on_event(const event& e) {
    if (e.channel == key("collision_begin") && !grounded_) {
      grounded_ = true;
      emit("mygame.landed", value{{"fall_speed", -rigidbody().velocity().y}});
    }
  }
  bool grounded_ = false;   // native state: lives in the library's heap
};
GENIE_EXTENSION(GENIE_BIND(character_controller, "mygame.CharacterController",
                           methods(&character_controller::jump)));
```

## 7. Memory ownership

| Memory | Allocated by | Freed by | Rule |
|---|---|---|---|
| Class definitions and prototypes | Host (parsed from files) | Host | The library never sees or frees them. |
| Callback tables passed to `bind_*` | Library | Library (usually static) | The host copies them during the entry call. |
| `void*` instance state | Library (`create`) | Library (`destroy`) | The host only stores it and passes it back. It never dereferences, copies or frees it. `destroy` is called exactly once per successful `create`, faulted or not. |
| Component field data | Host (bison object) | Host | Reached only through `get_*`/`set_*`. |
| `genie_value` | Host | Host (`value_release`) | Borrowed values in callbacks are not released by the library. A `call()` result is owned by the caller. `emit` copies the payload. |
| `genie_ref` (owned) | Host (`ref_retain`) | Host (`ref_release`) | Weak, so it never keeps an object alive. Owned refs still alive at session end are freed by the host and logged as a leak. |
| Strings and arrays out | Caller's buffer | Caller | The host writes and reports the needed length (`_E_BUFFER_TOO_SMALL`). It never returns memory for the library to free. |
| Strings and arrays in | Caller | Caller | The host copies them before returning. |
| `genie_host_api`, `genie_ext_ctx`, `genie_ext_event` | Host | Host | The table lives until shutdown. A context or event is valid only during its call. |

Nothing allocated on one side is ever freed by the other, so the two
sides may use different CRTs and heaps.

## 8. Constraints and invariants

- **Threading.** All callbacks for one session run on its render-loop tick
  under the session lock. Methods run on an RMI dispatch thread under the
  dispatch write lock. Callbacks for one session are therefore never
  concurrent. Callbacks for different sessions may run concurrently, so
  library globals must be thread-safe and per-instance state should live
  in the instance. Session functions called outside a callback return
  `GENIE_EXT_E_WRONG_THREAD` (checked with a thread-local "current
  callback session"). Only `post`, `key`, `log` and `last_error` are
  callable from any thread.
- **In-process caller scope.** While a library calls into the engine, the
  host runs it as an in-process caller, so object params and results use
  `dynamic_ptr`, not session-table ids, even inside an outer RMI dispatch.
  `host_api.cpp` clears `wish::detail::current_context` for the call
  (spec/05_server/DESIGN.md, `set_ref_result()`).
- **No exceptions across the boundary.** Every host function catches
  everything and returns an error code. Library callbacks must not throw.
  The SDK enforces this.
- **Faulting.** A callback error marks the instance **faulted**: the error
  is logged with extension, class, object and message; the instance gets no
  further callbacks or events until play restarts, but `destroy` still
  runs, and other instances keep running. `extension_manager.status()`
  exposes per-instance state to the Log panel, the Inspector and MCP
  (as spec/23_scripting/DESIGN.md section 8.4 does). A crash (access
  violation) cannot be caught and terminates genie.
- **Never unloaded.** Registered prototypes call the library's function
  pointers, so a loaded library is never `dlclose`d/`FreeLibrary`d. At
  server shutdown every session ends (all `destroy` calls), then each
  `shutdown` runs once, and the OS unloads the library at process exit.
- **Global class names.** Use a game prefix (`"mygame.CharacterController"`).
  Channel names follow the same convention (`"mygame.landed"`), since
  channels are global per session.
- **Data-only components.** Native state never lives in a field or in
  `userdata` (section 4.4).
- **Platforms.** Linux (`.so`), MSYS2 and native Windows MSVC (`.dll`).
  Because the ABI is plain C, an MSVC-built genie loads a MinGW-built
  library and the reverse (tested, section 10). The wasm build reads
  definitions (so scenes and the Inspector work, as unbound) but loads no
  libraries.

## 9. Design decisions

| Decision | Chosen | Rejected and why |
|---|---|---|
| Boundary type | Plain C ABI plus a header-only C++ SDK | Exporting C++ bison classes: second registry, no stable C++ ABI, mismatched allocators (section 3). |
| Class shape | JSON/YAML definitions read by genie | C descriptor structs returned by the library: a second, ABI-versioned way to say what bison documents already say, unreadable without loading native code, and no unbound mode. |
| Behavior binding | By name in `genie_extension_entry`, validated as complete | Exported symbols by naming convention (`<class>_on_tick`): fragile and platform-specific name mangling. |
| Engine API shape | Generic field, method and event access over handles | One C function per engine feature: large, always behind the engine, and against spec 01's bison-ABI rule. |
| Event subscriptions | Declared in the definition (`listen`, with scope), plus runtime `subscribe` | Runtime-only subscriptions: every extension repeats lifecycle bookkeeping, and tools cannot see what a class reacts to. |
| Where native state lives | `extension_manager`, keyed like script instances | A `void*` in the component: copied by `clone_ptr()` (prefabs, play snapshot), causing double frees. |
| Object handles | Weak refs that return `_E_EXPIRED` | Raw pointers dangle. Strong refs keep scenes alive. |
| Discovery | Subdirectory with a `genie.extension` manifest | Every `*.dll` in a folder: picks up dependency DLLs, and one folder cannot hold several platform builds. |
| Systems / singletons | Not in v1 | Components on a "game" object cover game-wide state. Can be added later as a definition `kind`. |
| Hot reload | Not in v1; restart genie | Needs instance-state migration, safe unloading while prototypes hold function pointers, and a bison `removeClass`. Editing only the definition's defaults could later reload without native changes. |
| wasm | Definitions only (unbound) | A future `GENIE_STATIC_EXTENSIONS` CMake list could compile libraries into a custom wasm build and call each entry point through the same binder. |
| Tick position | Before scripts | After scripts: a script could not override the frame's native decision. |

## 10. Testing

- `tests/extensions/test_ext/`: a test extension whose library is written
  in **C** (proving no C++ dependency). One class covers every field type,
  two methods, every lifecycle callback and `listen` in all three scopes
  plus an `emit`. Its calls are recorded in a test-readable log.
- Broken fixtures: a bad definition (unknown type, mismatched default,
  duplicate class), a version mismatch, an incomplete binding, and a
  manifest with no library for this platform.
- `genie_extensions_tests` (GoogleTest, `GenieServerTest`-based):
  - Registration: the class is in `"genie"` under `"Component"`, and its
    fields and methods carry the definition's attributes and schemas.
  - Rejected versus unbound outcomes.
  - Lifecycle order: create → enable → start → tick... → disable →
    destroy, with `on_start` before the first tick across same-frame
    instances.
  - Play-mode gating and `run_in_editor`.
  - Clone safety: prefab instantiate and play snapshot never share state.
  - Weak refs return `_E_EXPIRED` after object removal.
  - Events: engine collision delivered to `self` only; input on `any`;
    `field` scope following a changed target; emit received by another
    extension instance and by a Python script; script `genie.publish`
    received by the extension; no synchronous re-entry.
  - Methods over RMI, from a script and through `host->call`, including
    param defaulting and schema errors.
  - Faulting.
  - `WRONG_THREAD` from a foreign thread, and `post`.
  - Save/load round trip.
  - Missing-extension round trip: load, save and reload keep every field
    of the unknown component, including inside a prefab instance.
- A test-build check that the test library imports no `bison`/`genie`
  symbols (`nm -D` / `dumpbin /imports`).
- Windows CI: an MSVC-built genie loads a MinGW-built test extension.
- The reference `character_controller` builds against the installed
  `sdk/` only, and a `--mode=game --exit_after_frames` run moves the
  character from a scripted input map.

## 11. Integration boundaries

- **Depends on:** spec/01_core_architecture (registry namespace,
  bison-ABI and data-only-component rules), spec/04_scene_graph (component
  index, setters, serialization), spec/05_server (`start()`, ref
  conventions, C ABI), spec/08_events (channels, dispatch points),
  spec/23_scripting (lifecycle model, tick order, route table, faulting),
  spec/26_genie_app_and_demos (project manifest, CLI), spec/36_asset_packages
  (player build output).
- **bison / wish:** no changes required for v1. Definitions are parsed
  with existing `from_json`/`from_yaml`, and registration uses the
  existing `addClass(ns, proto, parent, factory)` and attribute types. Hot
  reload would need a bison `dynamic::removeClass()`. Any bison change
  follows the propose-then-approve process in `CLAUDE.md`.
- **Used by:** game projects; `genie_client_dll` hosts
  (`genie_add_extension_dir()`). Scripts and MCP see extension classes,
  methods and declared events through reflection.
- **Coupling to watch:** the engine channel table
  (`src/events/engine_channels`) and its payload fields are now part of the
  extension contract. Channels and payload fields may be added but never
  renamed or removed within an API major version.
