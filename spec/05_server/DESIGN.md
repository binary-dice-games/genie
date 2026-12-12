# 05_server — engine server and session state (`src/server`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for the overall architecture,
including the "Architectural decisions" this doc follows directly: a genie
application is a `genie::server` plus a `genie::client` connected over a
bison transport (like any wish application), and genie is a standalone
application, not a library.

## `genie::context`

`class context : public wish::context` (`genie_context.hpp/.cpp`) holds the
singletons every gameplay subsystem is reached through:

```cpp
class context : public wish::context {
 public:
  using wish::context::context;

  scene_manager_ptr scene_manager;   // load/unload/lookup scenes by name
  asset_manager_ptr asset_manager;   // texture/atlas/font/... loading
  event_manager_ptr event_manager;   // channel-based pub/sub
  // + one manager per gameplay subsystem: physics_manager, audio_manager,
  //   input_manager, animation_manager, video_manager, coroutine_manager,
  //   script_manager, nav_manager, editor_manager (see each subsystem's
  //   own DESIGN.md).
};
```

`scene_manager` centralizes all handling of scenes — loading, unloading,
lookup by name — so scenes are not stored directly on the context. Multiple
scenes may be loaded at once (e.g. a menu scene and a gameplay scene); they
are isolated from each other and looked up by name, not nested inside one
another. Scenes are loaded/unloaded explicitly — by a `genie::client`
calling `scene_manager`'s bison methods over RMI, by the MCP server, or by
server-side C++ code — never implicitly by a `Viewport`.

`genie_context.hpp` only forward-declares the manager classes: most of the
engine includes it, so including their headers would recompile nearly
everything whenever one of them changed. A source file that uses a manager
includes that manager's header itself; keep it that way when adding one.

Every manager is created by `context::attach_managers()`, and
`context::find_manager(klass)` maps a manager's class key (e.g.
`"__GenieSceneManager"`) to the session's instance. Both session hosts
below call these two, so they always wire the same managers.

A `Viewport` is an ordinary `ui_element` living in `wish::context::ui_objects`/
`top_level_objects` like any other widget — it does not need its own
registry. It just holds a `"scene"` field naming which loaded scene to
render (see `spec/06_viewport/DESIGN.md`).

## `genie::server` / `genie::client`

A genie application follows the same split as every other wish
application: **`genie::server : public wish::server`**
(`genie_server.hpp/.cpp`, CMake target `genie_server`) owns the renderer and
every session's `genie::context`; **`genie::client : public wish::client`**
(`src/client/genie_client.hpp/.cpp`, target `genie_client`) holds the
application logic and reaches the server only through RMI. The `genie` app
runs both in one process over a `memory_server_transport`
(`app/main.cpp` + `app/app_client.cpp`), exactly like wish's own
single-binary examples; nothing in either half assumes that, so the same
client works over a socket or pipe transport.

`genie::server` overrides:

- **`start()`** (hides `wish::server::start()`) → `register_engine_classes()`,
  starts the editor event pump, then delegates. **`stop()`** stops the pump
  first.
- **`on_create_context()`** → `std::make_unique<genie::context>(session_id)`.
- **`on_session_created(wish::context&)`** → looks up the session's
  `sync_context_ptr` in `session_contexts()` and calls
  `attach_managers()`. No scenes are created here.
- **`on_create_object()`** → returns `find_manager(klass)` when non-null, so
  a client instantiating a manager class gets the session's existing
  instance (the same special-casing wish applies to `file_service`/
  `style_service`); everything else goes to `wish::server`.

**Projects.** `set_project(project, processor)` (before `start()`) runs every
session on a `genie::project`'s files (`src/server/project.hpp`, the parsed
`genie.project` manifest): `on_session_created()` first calls
`wish::context::adopt_persistent_resource_dir(resources_dir)`, so the
session's sandbox *is* the project's baked tree (kept on disk, nothing
uploaded), and the asset manager's source directory is the project's
`assets_dir`. `asset_manager::write_back_copy(path)` mirrors a saved baked
file (EditorShell's scene save, `prefab_manager`'s prefab writes) into the
source tree with a `"copy"` `.meta`, so editor saves survive a rebake. A
server with no project keeps per-session temp sandboxes filled by
`upload_file()`. See spec/26_genie_app_and_demos/DESIGN.md section 3.

**App control.** `set_quit_handler(fn)` (before `start()`) is what a
script's `genie.app.quit()` runs (the `genie` app passes the renderer's
`request_close()`); the session context hands it to `script_services`
wrapped so that quitting is ignored, with a log line, while an editor UI is
attached.

**MCP server.** `start_mcp()` (after `start()`) runs the Model Context
Protocol server of `spec/22_mcp_server/DESIGN.md` on a localhost HTTP port
(`--mcp_port`); `stop()` tears it down first. It operates on the session whose
`editor_manager` has the editor UI attached.

**Editor event pump.** `editor_manager` only *enqueues* its
`on_editor_scene_changed`/`on_editor_select_object` events; an editor
widget's `on_event()` normally dispatches them right after. A change with no
widget event behind it — `Viewport` click-to-select runs on the render
thread — would sit undelivered, so `genie::server` runs a thread that calls
`pump_editor_events()` every 16 ms. It holds each session's write lock only
to read `event_manager`, then dispatches outside it, because subscribers
(`hierarchy_window::refresh_from_scene()`, ...) take that lock themselves.
This lives on the server, not in the application, because it is engine
behavior every genie application needs.
`set_editor_event_pump(false)` (before `start()`) turns the thread off for
tests that need to observe an event as not-yet-delivered; they call
`pump_editor_events()` themselves.

**What the client does.** Like any wish client it links no engine code and
reaches the server only with RMI calls, in wish's style:
`instantiate()` a class, `set()` its fields, `call()` its methods. For a
scene that means instantiating a `Scene`, `Layer`s, `Object`s and
components on the server, configuring them (`PoseComponent.set_position`,
`set()` on a mesh's `width`/`height`, ...), linking them with their bison
methods -- `Object.set_component`, `Layer.add_object`, `Scene.add_layer`,
`Object.add_child` -- and registering the result with
`scene_manager.add(name, scene)`. Assets are built the same way and
registered with `asset_manager.add(path, asset)`. Binary content (atlas
pages, compiled shaders, saved scene files) is uploaded into the session
sandbox with `upload_file()` and loaded through `asset_manager.load`/
`scene_manager.load`. `genie::client::find_manager(name)` returns a
manager proxy by friendly name. UI is built with wish templates
(`register_template_from_json()`/`instantiate_template()`) and
`instantiate()` of genie's editor windows -- the client keeps those
proxies alive for as long as the UI should exist. `app/app_client.cpp` is
the reference example (spec/26_genie_app_and_demos/DESIGN.md section 3.3).

## Object references over RMI (`src/scene/ref_param.hpp`)

A bison RMI call serializes its params and result by value, so passing or
returning an *object* needs a convention. genie uses wish's: an object
travels as its id in the session's object table (`ctx.objects`), the same
`key_t` token `proxy::dynamic::object_id()` returns and wish's
`"children"` fields hold.

- **Object parameters** (`Layer.add_object`'s `"object"`,
  `Object.set_component`'s `"component"`, `Scene.add_layer`'s `"layer"`,
  `__GenieSceneManager.add`'s `"scene"`, `__GenieAssetManager.add`'s
  `"asset"`, ...) are read with `resolve_ref_param()`: a `dynamic_ptr`
  (in-process caller) is used as is; a `key_t` is looked up in the calling
  session's table (`wish::detail::current_context`).
- **Object results** (`scene_manager.load`/`create`/`find`,
  `asset_manager.load`/`find`, `Scene.find_object`,
  `Object.find_component`) are written with `set_ref_result()`: during an
  RMI dispatch the object is registered in the caller's table under a fresh
  id (one per returned reference, since bison proxies own their id) and the
  id is returned; the client wraps it with `make_proxy()`
  (`genie::client::ref_proxy()`). Destroying that proxy only drops the table
  entry -- the scene/asset cache still owns the object. In-process callers
  get the object itself. `Scene.find_object` only has a raw pointer, so it
  first finds the owning `dynamic_ptr` in the object's parent collection,
  which is why `Object.add_child` links the child's parent back-pointer
  immediately.
- **Key parameters** (names, ids, classes) are read with `key_param()`,
  which accepts a `key_t`, a string or an `int32` hash, so clients without
  a native `key_t` (Python dicts, JSON) can send them.
- `Object`'s `__construct` hook gives an RMI-instantiated object the stable
  `"id"` `object::create()` gives in-process, so the editor can select it.

Objects linked into a scene stay alive after the client destroys their
proxies; destroying proxies right after linking keeps the session table
small. One consequence of server-side forms owning session objects:
`InspectorWindow` releases its nested `object_inspector`s in a
`__destruct` hook, because bison clears the whole table on disconnect and
a destructor erasing entries during that clear would corrupt it.

**Tests.** `src/server/tests/genie_server_test_fixture.hpp` provides
`GenieServerTest` (headless server + connected `genie::client`, state read
under the session lock via `with_context()`), `GenieSessionTest` (the same
with the event pump off and `ctx_` exposed, for tests that drive
server-side widgets directly), and `session_host` (the pair outside a
gtest fixture).

## Class registration

`register_engine_classes()` (`genie_registry.hpp/.cpp`, called by
`genie::server::start()` before delegating to `wish::server::start()`)
registers every genie class into a new `"genie"` bison
namespace, kept separate from `"wish"`'s registry map. The one exception is
`Viewport`, which must register in `"wish"` with parent `"Element"_key` —
see [../06_viewport/DESIGN.md](../06_viewport/DESIGN.md) for why. Classes are registered in
dependency order (base before derived) via `addClass("genie"_key, proto,
parent_key, dynamic::make_factory<T>(...))`, following wish's own
`image.cpp` template.

## No host-application interface

genie is used only as the standalone `genie` app. An earlier
`genie_client_dll` shared library (`include/genie_client_c.h`, a bison-ABI
C interface where each `genie_create()` ran an in-process `genie::server`
driven as an RMI client) and its `bindings/cpp`/`bindings/python` wrappers
were removed, together with the Python scene bootstrap scripts under
`tools/demo_content/scenes/` that used them: the demo scenes are edited in
the editor or through MCP. Embedding genie in another program is a
non-goal; game code goes in project scripts and C++ project extensions
(spec/41_project_extensions). The bison C ABI fixes that work added
(`bison_set_key`/`bison_get_key`/`bison_add_field_key`, factory-aware
`bison_instantiate()`) stay in bison.
