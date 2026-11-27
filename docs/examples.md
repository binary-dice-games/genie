# genie — Examples

## Running the genie app

The `genie` app is a `genie::server` (`app/main.cpp`: renderer and engine state)
and a `genie::client` (`app/demo_client.cpp`: the demo's logic) in one process,
connected through bison's in-memory transport. On startup the client uploads the
demo's baked atlas and material shader into the session sandbox, then builds the
materials and the scene on the server with RMI calls
(`instantiate`/`set`/`call`), registers them with `asset_manager`/
`scene_manager`, and instantiates the editor workspace (`EditorShell`): the
Scene view shows four textured quads (one per icon in
[resources/](../resources), laid out in a 2x2 grid with varied
position/rotation/scale), docked between the Hierarchy, Inspector, Assets and
Navigation panels -- so a manual run has something to look at. The demo
also runs four game scripts (`assets/scripts/demo/`, [scripting.md](scripting.md)):
the Genie quad spins, the Bison quad bobs (a coroutine), clicking the
BinaryDice quad counts clicks, and a status line shows the script frame
counter. Scripts run while the simulation runs: press Play in the editor, or
start with `--game`. The renderer backend is selected at runtime
with `--renderer`. genie's own `sdl3_gpu`/`web_deferred` backends
(`spec/01_core_architecture/DESIGN.md`'s "Architectural decisions" section) are
the only two `--renderer` values the app accepts -- wish's forward-only
`sdl3`/`web` renderers are no longer offered here
(spec/18_architecture_migration/PLAN.md step 2):

```sh
# Linux / MSYS2 -- SDL_GPU deferred rendering window (default; needs a
# Vulkan-capable device, or a software one -- see docs/building.md)
./build/app/genie

# native Windows (Visual Studio generator)
./build/app/Release/genie.exe

# browser via WebSocket, deferred (genie's own web renderer)
./build/app/genie --renderer web_deferred
# then open http://127.0.0.1:8080 in a browser
```

Both backends additionally light the demo scene with a point light and render an
overlapping "Tree"/"Character" quad pair whose per-pixel depth/normal textures
resolve via a real depth test (`spec/07_rendering/DESIGN.md`'s "Geometry pass"
section) rather than draw order.

### Driving the editor from an AI agent

`./build/app/genie --mcp_port=8765` starts an MCP server at
`http://127.0.0.1:8765/mcp`; see [mcp.md](mcp.md).

### Editor workspace

The editor starts in **edit mode** (the simulation is frozen); Play
(Ctrl+P) runs it, Pause (Ctrl+Shift+P) and Step (Ctrl+Alt+P) freeze or
advance one frame, and Stop (Ctrl+P again) restores the scene as it was
before Play. Panels dock by dragging their tabs (no Shift needed);
Window > Reset Layout restores the default arrangement.

| Key | Action | Key | Action |
|---|---|---|---|
| Q / W / E / R | Pan / Move / Rotate / Scale tool | F | Frame selected |
| Ctrl+Z, Ctrl+Y | Undo, Redo | F2 | Rename |
| Ctrl+D / Del | Duplicate / Delete | Ctrl+N / O / S | New / Open / Save scene |

### In a browser (WebAssembly)

The same app, server and client included, compiled to WebAssembly (see
[building.md](building.md#webassembly-browser-build)):

```sh
cmake --preset wasm && cmake --build build-wasm --target genie
python3 tools/wasm/serve.py build-wasm/app --port 8000
# then open http://127.0.0.1:8000/genie.html
```

Flags go in the URL's query string: `genie.html?width=1600&height=900`
runs it with `--width=1600 --height=900`. Audio starts after the first
click or key press (browsers keep it suspended until then).

### Flags

| Flag | Default | Description |
|------|---------|-------------|
| `--title` | `Genie` | Window title. |
| `--width` | `1280` | Initial window width in pixels. |
| `--height` | `720` | Initial window height in pixels. |
| `--font_size` | `16` | Base font size in pixels. |
| `--renderer` | `sdl3_gpu` (`sdl3_gl` in the browser build) | Rendering backend: `sdl3_gpu`, `sdl3_gl` or `web_deferred` (genie's own); only `sdl3_gl` in the browser build. |
| `--web_port` | `8080` | HTTP/WebSocket port for `--renderer web_deferred`. |
| `--web_bind` | `127.0.0.1` | Bind address for `--renderer web_deferred`. |
| `--config` | `./genie.json` | Path to a JSON file of global runtime config parameters (see below). |

With `--renderer sdl3_gpu`, close the window to stop the app. With
`--renderer web_deferred`, stop it with Ctrl+C.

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

A `material_asset` can reference a `shader_asset`
(`spec/03_assets/DESIGN.md`'s "Material shaders" section) that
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
  is assigned -- see `spec/07_rendering/DESIGN.md`'s "Material shaders"
  section for why).

Assign it to a material via `material_asset::set_shader_name()` (or, in the
running editor, by typing the shader's lookup name into a selected object's
Material section in the Inspector) -- the material's own `"shader_params"`/
`"shader_textures"` fields are then synthesized automatically to match.

## Writing multi-frame game logic with coroutines

`genie::coroutine` (`spec/15_coroutines/DESIGN.md`) lets a game script span many
frames as one straight-line C++ function -- move to a position, then play an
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
`coroutine_manager::tick()` (wired into `update_session()`, after
`input_manager::tick()` and before every scene-scoped manager's own
`tick()`) resumes it further, once per frame, until it finishes -- entirely
on the render thread, no OS thread or fiber involved.
`wait_seconds`/`wait_frames`/`wait_until` cover "resume after N seconds,"
"resume next frame," and "resume once a condition holds," respectively.

`./build/app/genie --game` runs the player instead of the editor: only the in-game view (`GameShell`), rendered through the scene's active `CameraComponent`.
