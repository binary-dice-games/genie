# src/server — engine server, session state, and the host-application interface

See [../../DESIGN.md](../../DESIGN.md) for the overall architecture,
including the "Architectural decisions" this doc follows directly: a genie
application is a `genie::server` plus a `genie::client` connected over a
bison transport (like any wish application), and genie is also distributed
as a dynamic library with a bison-ABI-based public interface.

## `genie::context`

`class context : public wish::context` (`genie_context.hpp/.cpp`) holds the
singletons every gameplay subsystem is reached through:

```cpp
class context : public wish::context {
 public:
  using wish::context::context;

  scene_manager_ptr scene_manager;   // load/unload/lookup scenes by name
  asset_manager_ptr asset_manager;   // texture/material/font/... loading
  event_manager_ptr event_manager;   // channel-based pub/sub
  // + one manager per gameplay subsystem: physics_manager, audio_manager,
  //   input_manager, animation_manager, video_manager, coroutine_manager,
  //   nav_manager, editor_manager (see each subsystem's own DESIGN.md).
};
```

`scene_manager` centralizes all handling of scenes — loading, unloading,
lookup by name — so scenes are not stored directly on the context. Multiple
scenes may be loaded at once (e.g. a menu scene and a gameplay scene); they
are isolated from each other and looked up by name, not nested inside one
another. Scenes are loaded/unloaded explicitly — by a `genie::client`
calling `scene_manager`'s bison methods over RMI, by genie's own C ABI
(below), or by server-side C++ code — never implicitly by a `Viewport`.

Every manager is created by `context::attach_managers()`, and
`context::find_manager(klass)` maps a manager's class key (e.g.
`"__GenieSceneManager"`) to the session's instance. Both session hosts
below call these two, so they always wire the same managers.

A `Viewport` is an ordinary `ui_element` living in `wish::context::ui_objects`/
`top_level_objects` like any other widget — it does not need its own
registry. It just holds a `"scene"` field naming which loaded scene to
render (see `src/ui/DESIGN.md`).

## `genie::server` / `genie::client`

A genie application follows the same split as every other wish
application: **`genie::server : public wish::server`**
(`genie_server.hpp/.cpp`, CMake target `genie_server`) owns the renderer and
every session's `genie::context`; **`genie::client : public wish::client`**
(`src/client/genie_client.hpp/.cpp`, target `genie_client`) holds the
application logic and reaches the server only through RMI. The `genie` app
runs both in one process over a `memory_server_transport`
(`app/main.cpp` + `app/demo_client.cpp`), exactly like wish's own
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

**What the client does.** A client can't touch server objects directly, so
it ships *content* and drives the managers: it uploads files into the
session sandbox (`upload_file()`), `asset_manager.load`s them, and
`scene_manager.load`s scenes. A scene can be authored client-side with
genie's own scene classes (`register_engine_classes()` is process-local
and idempotent), serialized with `scene::save()` into a scratch directory,
and uploaded; materials are uploaded as `.mat` JSON files
(`material_asset::load_contents()`, see `src/assets/DESIGN.md`).
`genie::client::find_manager(name)` returns a manager proxy by friendly
name. UI is built with wish templates (`register_template_from_json()`/
`instantiate_template()`) and `instantiate()` of genie's editor windows —
the client keeps every proxy alive for as long as the UI should exist.

## `genie::standalone` (embedded C ABI only)

`genie::standalone : public wish::standalone` (`src/standalone/`) hosts one
session in-process with no transport. It remains only behind the embedded
C ABI below (whose `genie_load_scene()`/`genie_find_scene()` hand the host
application a live, in-process scene handle — something a transport can't
provide) and behind the in-process test fixture that tests reaching directly
into `genie::context` use (`src/server/tests/genie_standalone_test_fixture.hpp`; tests
of the client/server path use `src/server/tests/genie_server_test_fixture.hpp`, a
headless `genie::server` plus a real `genie::client` over
`memory_transport`). It overrides the same hooks as `genie::server`
via the same `attach_managers()`/`find_manager()` helpers, plus
`pump_editor_events()`/`request_render()` for the C ABI's automation
functions. Don't use it for a genie *application*: use
`genie::server` + `genie::client`.

## Class registration

`register_engine_classes()` (`genie_registry.hpp/.cpp`, called by
`genie::server::start()`/`genie::standalone::start()` before delegating to
the wish base class, and by any client that authors scenes locally) registers every genie class into a new `"genie"` bison
namespace, kept separate from `"wish"`'s registry map. The one exception is
`Viewport`, which must register in `"wish"` with parent `"Element"_key` —
see [../ui/DESIGN.md](../ui/DESIGN.md) for why. Classes are registered in
dependency order (base before derived) via `addClass("genie"_key, proto,
parent_key, dynamic::make_factory<T>(...))`, following wish's own
`image.cpp` template.

## The host-application interface: a bison-ABI dynamic library

genie is bundled as a dynamic library (`genie_client_dll` CMake target,
`include/genie_client_c.h`) for a host application to embed, mirroring
wish's own `wish_client_dll`/`wish_client_c.h` pattern closely enough that
`src/genie_client_c.cpp` `#include`s `bison_c.cpp`/`rmi_c.cpp` directly, the
same way `wish_client_c.cpp` does, to reuse their internal handle-wrapping
helpers. The host application never links against genie's C++ classes
directly and never receives a C++ pointer to a `bison::dynamic` — it only
ever reaches genie through a small C ABI built on bison's own generic
object model (`bison_c.h`/`rmi_c.h`, unchanged) plus a handful of
genie-specific functions:

- **Instantiate** a bison object by its registered class key
  (`genie_instantiate()`, session-tracked via `genie::standalone`'s async
  queue — a `genie_object_handle`) or, for plain untracked content nested
  inside a tree you already hold (e.g. a `Layer`/`Object`/component to
  attach into a scene), `bison_instantiate()` directly — both respect a
  class's registered C++ factory (see the bison-side fix note below).
- **Get/set a field** by key, on any object/component/manager instance —
  `bison_get_*`/`bison_set_*` (on a `bison_handle`) or `genie_object_get()`/
  `genie_object_set()` (on a `genie_object_handle`). Includes
  `bison_get_key`/`bison_set_key`/`bison_add_field_key`, added to bison_c.h
  by this work: a `bison::key_t`-valued field (an object's `"id"`, an
  enum-like selector such as `"nav_mode"`) has no other way to be read or
  written through the C ABI.
- **Call a method** by key, passing/receiving bison-encodable arguments —
  `bison_call()` (on a `bison_handle`) or `genie_object_call()` (on a
  `genie_object_handle`).

`genie_object_handle` (and `genie_object_get()`/`_set()`/`_call()`/
`_release()`) is a thin genie-owned wrapper around `rmi_c.h`'s
`rmi_proxy_handle`/`rmi_proxy_*()` — genie reuses bison's in-process RMI
proxy machinery purely for its thread-safe, session-queued dispatch (no
transport, no serialization), but the *name* "RMI" has no business
appearing in genie's own public API. The wrapper exists so a host
application's vocabulary stays "genie", not "which internal mechanism genie
happens to reuse."

Because that's the *entire* surface, every object/component/manager's
complete public contract — everything a host application can query or
do — must be expressed as a bison field or method (see the root
DESIGN.md's API-surface decision); a capability that only exists as a
private/protected C++ member function is invisible to the host
application. A handful of plain C functions cover what the generic
field/method model doesn't:

- `genie_find_manager(g, name)` — reach one of `genie::context`'s
  session-scoped singleton managers by a plain friendly name (e.g.
  `"scene_manager"`), returning a `genie_object_handle` sharing the
  session's one existing instance. Equivalent to `genie_instantiate()` with
  the manager's own mangled registered class key (e.g.
  `genie_key("__GenieSceneManager")`) — genie's `on_create_object()`
  special-casing (see "`genie::server` / `genie::client`" above) already makes
  that return the existing singleton rather than constructing a new one —
  `genie_find_manager()` just spares a host application from needing to
  know those mangled keys.
- `genie_load_scene()`/`genie_unload_scene()`/`genie_save_scene()`/
  `genie_find_scene()` — reach `scene_manager`'s `"load"`/`"unload"`/
  `"save"`/`"find"` bison methods without a host application needing to
  first resolve a `scene_manager` proxy itself. `"save"` was added to
  `scene_manager` by this work (previously only `scene::save()` existed,
  C++-only, since it needs a `resource_dir` no bison method signature can
  supply generically — `scene_manager` already holds one). A fifth
  method, `scene_manager::"create"`, was also added (build a scene
  programmatically, without reading anything from disk, then use the
  existing `"save"` path once it's complete) — genie's own step-12 smoke
  test (`tests/c_abi/smoke_test.c`) is the reference example of a host
  application building scene content entirely through the C ABI, saving
  it, and reloading it.
- `genie_find_object(scene, id)` — the one further convenience past a
  scene handle: a thin wrapper around calling `Scene`'s own registered
  `"find_object"` bison method and unwrapping its `"object"` result field.
  Not strictly necessary (the same round trip is a few `bison_call()`/
  `bison_get_object()` lines a host application could write itself), but
  cheap to provide and a form every further object-tree lookup follows.

These are the entry points a host application uses to reach its first
bison object at all, before the generic get/set/call surface takes over —
everything *inside* a scene (layers, objects, components) is walked with
plain `bison_call()`/`bison_get_*`/`bison_set_*` on the `bison_handle`s
returned along the way (see `genie_client_c.h`'s own doc comment on which
handle kind — `bison_handle` vs. `genie_object_handle` — applies where,
and why).

At the C ABI boundary itself, every call catches C++ exceptions and
converts them to an error code/null handle (matching wish's own C ABI
convention) — a bison method's `std::runtime_error` (or similar) must never
propagate across the library boundary into the host application's own
exception-handling (or exception-free) code.

C++ and Python applications don't need to touch this C ABI directly —
`bindings/cpp`/`bindings/python` wrap it in idiomatic, header-only/`ctypes`
bindings layered on bison's own C++/Python bindings (never reimplementing
them), mirroring wish's own `bindings/cpp`/`bindings/python`. See
[docs/bindings.md](../../docs/bindings.md).

### Two bison-side fixes this surface depends on

Building and testing this surface end-to-end (`tests/c_abi/smoke_test.c`)
surfaced two gaps in bison's own C ABI, fixed directly in bison rather
than worked around in genie (both approved before implementing, per
bison's own `CLAUDE.md`):

- **`bison_set_key`/`bison_get_key`/`bison_add_field_key`** — `bison_c.h`
  previously had no way to read or write a field whose type is
  `bison::key_t` (only int32/float/bool/string/object) — unavoidable for
  genie, since e.g. every `object`'s `"id"` field is one.
- **`bison_instantiate()` now respects a registered factory** — it
  previously called the non-templated `dynamic::instantiate(ns, klass)`,
  which never invokes a factory registered via `addClass(..., factory)`.
  Every genie content class (`Layer`, `Object`, `Scene`, every component)
  is registered with one, so `bison_instantiate()` was silently handing
  back a sliced plain `dynamic` instead of the real C++ subtype — any
  `dynamic_cast<T*>` genie's own traversal code performs on the result
  (e.g. `for_each_layer_ordered`'s cache path) silently failed, and the
  object was treated as absent. `bison_instantiate()` now calls
  `dynamic::create_instance()` first (which respects the factory),
  falling back to the old plain `instantiate()` only when the class isn't
  found in the registry at all (preserving `bison_instantiate(0, 0)`'s
  original anonymous-object behavior).
