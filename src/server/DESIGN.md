# src/server — session state & wiring

See [../../DESIGN.md](../../DESIGN.md) for the overall architecture.

## `genie::context`

`class context : public wish::context` (`genie_context.hpp/.cpp`) holds the
session-scoped singletons every gameplay subsystem is reached through:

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
another. Scenes are loaded/unloaded explicitly via RMI, never implicitly by
a `Viewport`.

A `Viewport` is an ordinary `ui_element` living in `wish::context::ui_objects`/
`top_level_objects` like any other widget — it does not need its own
registry. It just holds a `"scene"` field naming which loaded scene to
render (see `src/ui/DESIGN.md`).

## `genie::server` / `genie::standalone` wiring

Both `genie::server : public wish::server` and `genie::standalone : public
wish::standalone` override the same three hooks:

- **`on_create_context()`** → returns `std::make_unique<genie::context>(session_id)`.
- **`on_session_created(wish::context&)`** → downcasts to `genie::context&`
  and constructs every manager (`asset_manager::instantiate(resource_dir,
  sync_ctx)`, `scene_manager::instantiate(sync_ctx)`,
  `event_manager::instantiate()`, and one per gameplay subsystem). No scenes
  are created here — scenes are loaded explicitly by client/editor RMI calls
  once the session exists.
- **`on_create_object()`** → extends wish's `find_singleton_service`-style
  dispatch to special-case every genie session singleton's class key,
  returning the session's existing instance instead of constructing a fresh
  one via `instantiate()`.

`genie::standalone` needed its own `on_create_context()` hook added to
`wish::standalone` (previously private/`final`, hard-constructing a plain
`wish::context`) since the `genie` app (`app/main.cpp`) runs in fused
standalone mode with no separate server process. See the main
[DESIGN.md](../../DESIGN.md#prerequisite-bisonwish-changes).

## Class registration

`register_engine_classes()` (`genie_registry.hpp/.cpp`, called once from
`genie::server`/`genie::standalone` construction before delegating to the
wish base class's `start()`) registers every genie class into a new
`"genie"` bison namespace, kept separate from `"wish"`'s registry map. The
one exception is `Viewport`, which must register in `"wish"` with parent
`"Element"_key` — see [../ui/DESIGN.md](../ui/DESIGN.md) for why. Classes
are registered in dependency order (base before derived) via
`addClass("genie"_key, proto, parent_key, dynamic::make_factory<T>(...))`,
following wish's own `image.cpp` template.
