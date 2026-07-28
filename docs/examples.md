# genie — Examples

## Running the genie app

The `genie` app runs in standalone mode: server and client fused into one
process, no transport. It builds a small demo scene on startup -- a
`Window` containing a `Viewport` showing four textured quads (one per icon
in [resources/](../resources), laid out in a 2x2 grid with varied
position/rotation/scale) -- so a manual run has something to look at. The
renderer backend is selected at runtime with `--renderer`. genie's own
`sdl3_gpu`/`web_deferred` backends are the two **main**, tested renderers
(DESIGN.md §1) and are the default (`sdl3_gpu`) and default web choice
(`web_deferred`); wish's forward-only `sdl3`/`web` remain for compatibility:

```sh
# Linux / MSYS2 -- SDL_GPU deferred rendering window (default; needs a
# Vulkan-capable device, or a software one -- see docs/building.md)
./build/app/genie

# native Windows (Visual Studio generator)
./build/app/Release/genie.exe

# browser via WebSocket, deferred (genie's own, main web renderer)
./build/app/genie --renderer web_deferred
# then open http://127.0.0.1:8080 in a browser

# wish's forward-only renderers (compatibility only, not required for new
# feature testing)
./build/app/genie --renderer sdl3
./build/app/genie --renderer web
```

`--renderer sdl3_gpu`/`web_deferred` additionally light the demo scene with a
point light and render an overlapping "Tree"/"Character" quad pair whose
per-pixel depth/normal textures resolve via a real depth test (DESIGN.md §12)
rather than draw order.

### Flags

| Flag | Default | Description |
|------|---------|-------------|
| `--title` | `Genie` | Window title. |
| `--width` | `1280` | Initial window width in pixels. |
| `--height` | `720` | Initial window height in pixels. |
| `--font_size` | `16` | Base font size in pixels. |
| `--renderer` | `sdl3_gpu` | Rendering backend: `sdl3_gpu` or `web_deferred` (genie's own, main); `sdl3` or `web` (wish's, compatibility only). |
| `--web_port` | `8080` | HTTP/WebSocket port for `--renderer web`/`web_deferred`. |
| `--web_bind` | `127.0.0.1` | Bind address for `--renderer web`/`web_deferred`. |
| `--config` | `./genie.json` | Path to a JSON file of global runtime config parameters (see below). |

With `--renderer sdl3`/`sdl3_gpu`, close the window to stop the app. With
`--renderer web`/`web_deferred`, stop it with Ctrl+C.

## Global runtime configuration

`src/config/config.hpp` reads a JSON file (`--config`, default `./genie.json`)
once at startup into a process-wide, read-only `bison::dynamic` tree, so any
part of the engine can read a runtime parameter without needing a
`genie::context`/session in scope. The file's structure isn't rigid --
unknown keys are simply never looked up, and any parameter that isn't set
falls back to the caller-supplied default:

```json
{
  "video": {
    "width": 1920,
    "height": 1080
  }
}
```

```cpp
#include "src/config/config.hpp"

int width = bdg::genie::config::get_as<int32_t>("video.width", 1280);
```

The `genie` app itself uses this for its own `--width`/`--height` defaults
(an explicit `--width`/`--height` flag still wins over the config file).
`load()` must run before any other thread starts reading config values
(`main()` calls it right after parsing flags); after that, `get_as()` is
safe to call concurrently from any thread with no locking, since the loaded
tree is never mutated again.

## Authoring a material shader

A `material_asset` can reference a `shader_asset` (DESIGN.md §16) that
customizes the deferred geometry pass's fragment stage, with declared
parameters/textures reflected onto the material for editing. A shader
asset is a small JSON manifest, loaded via
`asset_manager->load(path, "ShaderAsset"_key)`:

```json
{
  "fragment_spv": "toon.frag.spv",
  "fragment_es300": "toon.frag.es300.glsl",
  "params": [
    {"name": "rim_power", "component_count": 1, "default_value": [2.0], "usage": "Custom"},
    {"name": "light_pos", "component_count": 3, "default_value": [0, 0, 0], "usage": "PrimaryLightPosition"}
  ],
  "textures": [
    {"name": "mask_tex"}
  ]
}
```

- `fragment_spv`/`fragment_es300`, paths relative to the manifest's own
  directory: pre-compiled SPIR-V for `sdl3_gpu` (compile offline with
  `glslc toon.frag.glsl -fshader-stage=fragment -o toon.frag.spv`, the same
  tool genie's own build already requires) and hand-authored GLSL ES 300
  source for `web_deferred`. Either may be omitted; the shader simply has
  no effect on the backend it doesn't cover.
- `params`: declared uniform parameters, in the exact order/types the
  fragment shader's `std140` uniform block must declare them. `usage:
  "Custom"` is author-set on the material (edited in the Inspector as a
  comma-separated float list); any other `usage`
  (`Time`/`CameraPosition`/`ViewportSize`/`PrimaryLightPosition`/
  `PrimaryLightColor`/`PrimaryLightIntensity`) is computed fresh every
  frame by the renderer -- no material field is created for it.
- `textures`: additional samplers, bound *after* the material's fixed
  albedo/normal/depth (always samplers 0-2, regardless of whether a shader
  is assigned -- see DESIGN.md §16.6 for why).

Assign it to a material via `material_asset::set_shader_name()` (or, in the
running editor, by typing the shader's lookup name into a selected object's
Material section in the Inspector) -- the material's own `"shader_params"`/
`"shader_textures"` fields are then synthesized automatically to match.

## Writing multi-frame game logic with coroutines

`genie::coroutine` (DESIGN.md §20) lets a game script span many frames as
one straight-line C++ function -- move to a position, then play an
animation -- instead of a hand-rolled state machine:

```cpp
#include "src/scripting/coroutine_manager.hpp"

genie::coroutine move_to(genie::pose_component& pose, float target_x, float target_y, float step) {
  while (true) {
    float x = pose.get_as<float>("position_x"_key, 0.0f);
    float y = pose.get_as<float>("position_y"_key, 0.0f);
    float dx = target_x - x, dy = target_y - y;
    float dist = std::sqrt(dx * dx + dy * dy);
    if (dist <= 0.01f) {
      pose.set_position(target_x, target_y);
      co_return;
    }
    float t = std::min(1.0f, step / dist);
    pose.set_position(x + dx * t, y + dy * t);
    co_await genie::wait_frames(1); // resume next frame
  }
}

genie::coroutine attack_sequence(genie::pose_component& pose, genie::animated_mesh_component& anim, float tx, float ty) {
  co_await move_to(pose, tx, ty, /*step=*/5.0f);       // nested coroutine, awaited directly
  anim.as<std::string>("animation"_key) = "attack";
  co_await genie::wait_seconds(0.5f);                  // let the animation play out
}

// gs is the genie::context reachable from wish::detail::current_context
// during RMI dispatch (see object.hpp's "Subclassing for scripting"):
gs.coroutine_manager->start(attack_sequence(*pose, *anim, 10.0f, 0.0f));
```

`start()` runs the coroutine immediately, up to its first `co_await`;
`coroutine_manager::tick()` (wired into `render_viewport_forward()`/
`render_viewport_deferred()`, after `input_manager::tick()` and before
`physics_manager::tick()`) resumes it further, once per frame, until it
finishes -- entirely on the main thread, no OS thread or fiber involved.
`wait_seconds`/`wait_frames`/`wait_until` cover "resume after N seconds,"
"resume next frame," and "resume once a condition holds," respectively.
