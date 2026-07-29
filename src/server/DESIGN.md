# src/server — in-process state, wiring, and the host-application interface

See [../../DESIGN.md](../../DESIGN.md) for the overall architecture,
including the "Architectural decisions" this doc follows directly:
standalone-only (no client/server split, no RMI), and genie distributed as
a dynamic library with a bison-ABI-based public interface.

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
another. Scenes are loaded/unloaded explicitly, either by genie's own C ABI
(below) or by in-process C++ code calling `scene_manager`'s bison methods
directly — never implicitly by a `Viewport`.

A `Viewport` is an ordinary `ui_element` living in `wish::context::ui_objects`/
`top_level_objects` like any other widget — it does not need its own
registry. It just holds a `"scene"` field naming which loaded scene to
render (see `src/ui/DESIGN.md`).

## `genie::standalone` wiring

genie only ever runs as `genie::standalone : public wish::standalone` — a
single in-process fusion of game state and application code, with no
separate server process, no RMI transport, and no proxy objects (see the
root DESIGN.md's "Architectural decisions"). `genie::standalone` overrides
three hooks:

- **`on_create_context()`** → returns `std::make_unique<genie::context>(session_id)`.
- **`on_session_created(wish::context&)`** → downcasts to `genie::context&`
  and constructs every manager (`asset_manager::instantiate(resource_dir,
  sync_ctx)`, `scene_manager::instantiate(sync_ctx)`,
  `event_manager::instantiate()`, and one per gameplay subsystem). No scenes
  are created here — scenes are loaded explicitly once the context exists.
- **`on_create_object()`** → extends wish's `find_singleton_service`-style
  dispatch to special-case every genie session singleton's class key,
  returning the session's existing instance instead of constructing a fresh
  one via `instantiate()`.

`genie::standalone` needed its own `on_create_context()` hook added to
`wish::standalone` (previously private/`final`, hard-constructing a plain
`wish::context`) so it could attach genie's own managers. See the main
[DESIGN.md](../../DESIGN.md#prerequisite-bisonwish-changes).

genie has no `genie::server`/`genie::client` types of its own (wish's
split-process types, `wish::server`/`wish::client`) — they were removed
once every test that depended on a real RMI client/proxy pair had migrated
to a direct `genie::standalone` fixture (MIGRATION_PLAN.md steps 8-10); do
not add code that assumes a remote client or a wire boundary between
"server" and "client" state. The `genie_server` CMake target name is a
build-organization artifact predating that removal (it holds nearly all of
genie's engine sources, not a `genie::server` class) and keeps its name per
MIGRATION_PLAN.md's step 11 (optional, not yet done).

## Class registration

`register_engine_classes()` (`genie_registry.hpp/.cpp`, called once from
`genie::standalone` construction before delegating to the wish base
class's `start()`) registers every genie class into a new `"genie"` bison
namespace, kept separate from `"wish"`'s registry map. The one exception is
`Viewport`, which must register in `"wish"` with parent `"Element"_key` —
see [../ui/DESIGN.md](../ui/DESIGN.md) for why. Classes are registered in
dependency order (base before derived) via `addClass("genie"_key, proto,
parent_key, dynamic::make_factory<T>(...))`, following wish's own
`image.cpp` template.

## The host-application interface: a bison-ABI dynamic library

genie is bundled as a dynamic library for a host application to embed
(mirroring wish's own `wish_client_dll`/`wish_client_c.h` pattern). The
host application never links against genie's C++ classes directly and
never receives a C++ pointer to a `bison::dynamic` — it only ever reaches
genie through a small C ABI built on bison's own generic object model:

- **Instantiate/destroy** a bison object by its registered class key.
- **Get/set a field** by key, on any object/component/manager instance.
- **Call a method** by key, passing/receiving bison-encodable arguments.

Because that's the *entire* surface, every object/component/manager's
complete public contract — everything a host application can query or
do — must be expressed as a bison field or method (see the root
DESIGN.md's API-surface decision); a capability that only exists as a
private/protected C++ member function is invisible to the host
application. A handful of plain C functions cover what the generic
field/method model doesn't: loading/unloading/saving a scene, and finding
an object or manager inside a scene by name/id — these are the entry
points a host application uses to reach its first bison object at all,
before the generic get/set/call surface takes over.

At the C ABI boundary itself, every call catches C++ exceptions and
converts them to an error code/null handle (matching wish's own C ABI
convention) — a bison method's `std::runtime_error` (or similar) must never
propagate across the library boundary into the host application's own
exception-handling (or exception-free) code.
