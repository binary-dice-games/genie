# 06_viewport — `Viewport` UI element (`src/ui`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for the overall architecture.

`Viewport` (`viewport.hpp/.cpp`) is the UI element that renders a `scene`
(`spec/04_scene_graph/DESIGN.md`) into the app via whichever renderer backend is
active (`spec/07_rendering/DESIGN.md`).

## Namespace

bison's class registry is strictly single-namespace: `addClass`'s cycle
detection and `findMethod`/`findClass`'s prototype-chain walk only ever
search within the same namespace's collection. A class registered with a
parent from a *different* namespace does not error — it silently fails to
inherit that parent's fields/methods.

Therefore **`Viewport` is registered in the `"wish"` namespace with parent
`"Element"_key`**, exactly like every built-in wish widget — it cannot live
in `"genie"` and still inherit `children`/`order` from `Element`. Every
other genie class lives in `"genie"` since none of them need to inherit
from a `"wish"`-namespace class.

## Fields

- `"scene"` (`std::string`) — name of the scene to render, looked up via
  `genie::context::scene_manager`.
- `"camera_position"` (`vec2`, a single vector field — see
  `spec/02_math/DESIGN.md`) — camera center on the reference plane (layers
  at camera distance 1); each layer is drawn with its own view of it
  (spec/25_camera_parallax/DESIGN.md section 4).
- `"camera_zoom"` (`float`, default `1.0`) — pixels per unit on the
  reference plane; a layer at distance `d` draws at `camera_zoom / d`.
- `"width"`, `"height"` (`int32_t`) — viewport size in pixels, same
  convention as `Image`. A **negative** value is fill mode: that axis takes
  the remaining content region of the enclosing window each frame
  (`resolve_viewport_size()`, `genie_ui_renderer.hpp`), so the editor's
  docked Scene panel follows its panel size; `0` still reserves nothing.
  The size actually rendered is published back as `"__view_width"`/
  `"__view_height"` (render-thread write-back, read by the editor's Frame
  Selected); render targets are re-requested at that size every frame.
- `"reference_size"` (`vec2`, unset by default; read when both axes fill,
  set by the player and the editor's Game panel) — the screen the view stands
  for: it keeps that ratio with black around it and frames the same world
  area at every size (`spec/20_webassembly/DESIGN.md` "Player-only build");
  `(0, 0)` is the same as unset.
- `"reference_expand"` (`bool`, default `false`; the player's `video.fit`
  `"expand"`, docs/platforms.md) — the view fills its space instead and frames
  at least what a view of `"reference_size"`'s ratio does.
- `"gamma"` (`float`, default `1.0`) — a flat per-channel brightness
  post-process multiply applied at composite time (`spec/07_rendering/DESIGN.md`).
- There is no render-mode field: every `Viewport` renders through the one
  deferred pipeline (`spec/28_unified_deferred_rendering/DESIGN.md`). A layout
  that still sets the removed `"render_mode"` loads; the field is ignored. A
  viewport rendered by a backend that doesn't implement
  `genie::deferred_capable_renderer` is a safe no-op (reserves layout
  space, draws nothing).

## Render dispatch

wish's `imgui_renderer::render_node` uses a class → render-function lookup
that is a **construction-time parameter** of `imgui_renderer`
(`render_fn_map`, merged over the base class's built-in entries into an
instance member), not a closed table wish owns exclusively — this lets any
project embedding wish, genie included, supply `render_*` functions for its
own `ui_element` subclasses without forking or patching wish, and without a
mutable global registry that could race with rendering.

The `genie` app (`app/main.cpp`'s `make_renderer()`) constructs its
concrete renderer with `{{"Viewport"_key.id, render_viewport}}` as
`extra_render_fns`, then passes that renderer instance into
`genie::server`'s construction — no
registration call exists anywhere, and the mapping is fixed for the
renderer's lifetime.
The `render_viewport` function body lives in genie's own
`src/imgui/genie_ui_renderer.cpp`, linked into `genie_core` — wish only
provides the construction-time mechanism, never a `Viewport`-specific hook.
`render_viewport()` itself just calls `render_viewport_deferred()`; see
[../07_rendering/DESIGN.md](../07_rendering/DESIGN.md).
