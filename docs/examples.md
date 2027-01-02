# genie — Examples

## Running the genie app

`genie` opens a **project** -- a directory with a `genie.project` manifest,
its source `assets/` and its baked `resources/` -- and runs it in one of two
modes (spec/26_genie_app_and_demos/DESIGN.md section 3):

- `--mode editor` (default): the docked editor workspace (`EditorShell`).
- `--mode game`: the player (`GameShell`), only the game view, simulating
  from the first frame.

The app has no content of its own. With no `--project`, it opens a
`genie.project` in the working directory, else the bundled demo project
(`projects/demo`):

```sh
./build/app/genie                                  # demo project, editor
./build/app/genie --mode game                      # demo project, player
./build/app/genie --project path/to/game --scene scenes/level2.scene
./build/app/genie --renderer sdl3_gl               # OpenGL instead of Vulkan
./build/app/genie --list_scenes                    # print the project's scenes
./build/app/genie --mode game --scene scenes/persistence.scene   # save/load demo
./build/app/genie --mode game --scene scenes/tilemap_blocks.scene  # an island of colored shapes (T: turn the view)
./build/app/genie --mode game --scene scenes/tilemap_buildings.scene  # an isometric town (T: turn the view)
./build/app/genie --mode game --scene scenes/shapes.scene  # polygon areas, a patrol, a spline (Tab: triggers)
./build/app/genie --mode game --scene scenes/cull_volumes.scene  # a house that opens (T: one room only)
```

In editor mode the app first bakes any stale source assets of the project
(`--rebake`, needs `genie_asset_processor`, built alongside); game mode
opens what is already baked. File > Save in the editor writes the scene
back into `assets/`, so edits are committed with the project.

A `genie.project` manifest:

```json
{
  "name": "My Game",
  "version": "1.0.0",
  "organization": "My Studio",
  "startup_scene": "scenes/title.scene",
  "input_maps": ["input/player.inputmap"],
  "settings": { "video": { "width": 1600, "height": 900 }, "render": { "fps": 60 } }
}
```

`"organization"` and `"name"` name the player's per-user data folder, where
save games and settings go ([persistence.md](persistence.md)). `"settings"` uses the same
keys as `genie.json` (below). Precedence:
command-line flag > `--config` file > project settings > built-in default.

Scripts can end the game with `genie.app.quit()` (ignored while playing
inside the editor).

### Sharing assets between projects

`"folders"` lists folders outside the project whose assets it uses too:

```json
{
  "name": "My Game",
  "startup_scene": "scenes/title.scene",
  "folders": ["../shared", { "path": "../../library/assets", "name": "common" }]
}
```

Each is a source folder like `assets/` (files with their `.meta` and `.info`)
and appears as a top-level folder of the project: the file
`../shared/sfx/hit.wav` is the resource `shared/sfx/hit.wav`. A path is
relative to the project (or absolute); the name defaults to the folder's own.

- They bake into the project's own `resources/<name>/`, so each project has
  its own baked copy and a build packs them like any asset
  ([packages.md](packages.md)).
- The editor lists them in the Assets panel. Editing, creating or deleting
  there changes the shared sources, for every project that uses them.
- Assets refer to each other by resource path (`shared/textures/x.atlas`), so
  give a shared folder the same name in every project.
- A shared folder must not depend on one project's assets, and an
  [import](importing.md) in it reads only files inside it.
- A name may not be `genie`, `res`, `private` or `sketch_library`, nor that of
  a folder already in `assets/`. A missing folder is an error.

### Building and running packaged

`--build` bakes the project and packs it into packages and a player project
in its `build_dir` ([packages.md](packages.md)); the player then runs from
that directory alone:

```sh
./build/app/genie --project=projects/demo --build        # or --clean_build
./build/app/genie --project=projects/demo/build --mode=game
```

In the editor: File > Build (Ctrl+B), Build and Run (Ctrl+Shift+B).

### Driving the editor from an AI agent

`./build/app/genie --mcp_port=8765` starts an MCP server at
`http://127.0.0.1:8765/mcp`; see [mcp.md](mcp.md).

### Editor workspace

The editor starts in **edit mode** (the simulation is frozen); Play
(Ctrl+P) runs it, Pause (Ctrl+Shift+P) and Step (Ctrl+Alt+P) freeze or
advance one frame, and Stop (Ctrl+P again) restores the scene as it was
before Play. Scenes cannot be saved while playing, so nothing play mode
creates or changes reaches a file. Panels dock by dragging their tabs (no Shift needed);
Window > Reset Layout restores the default arrangement.

| Key | Action | Key | Action |
|---|---|---|---|
| Q / W / E / R | Pan / Move / Rotate / Scale tool | F | Frame selected |
| Ctrl+Z, Ctrl+Y | Undo, Redo | F2 | Rename |
| Ctrl+D / Del | Duplicate / Delete | Ctrl+N / O / S | New / Open / Save scene |

### In a browser (WebAssembly)

The game player (no editor), server and client included, compiled to
WebAssembly. It is built once; the project is packed into its own data file
(see [building.md](building.md#webassembly-browser-build)):

```sh
cmake --preset wasm && cmake --build build-wasm --target genie   # once
python3 tools/wasm/pack_project.py projects/demo/build -o build-wasm/app/demo.data
python3 tools/wasm/serve.py build-wasm/app --port 8000
# then open http://127.0.0.1:8000/genie.html
```

`genie.html?package=<path or URL>` plays another data file, from this site
or another one that allows it with CORS; the published player on GitHub
Pages works the same way ([releases.md](releases.md#the-engine-in-the-browser)).
Flags go in the URL's query string: `genie.html?width=1600&height=900`
runs it with `--width=1600 --height=900`. Save games and `genie.storage`
are kept in the browser's IndexedDB. Audio starts after the first
click or key press (browsers keep it suspended until then).

### Flags

| Flag | Default | Description |
|------|---------|-------------|
| `--project` | `./genie.project`, then the demo | Project directory or `genie.project` file. |
| `--mode` | `editor` | `editor` or `game` (`--game` is a deprecated alias). |
| `--scene` | project `startup_scene` | Resource-relative scene to open. |
| `--renderer` | `sdl3_gpu` (`sdl3_gl` in the browser) | `sdl3_gpu` or `sdl3_gl`. |
| `--width`, `--height` | `1280`, `720` | Window size (config `video.width`/`video.height`). |
| `--fullscreen` | `false` | Desktop-fullscreen window (config `video.fullscreen`). |
| `--vsync` | `false` | Present with vsync; otherwise `--max_fps` paces frames (config `video.vsync`). |
| `--max_fps` | `60` | Render rate cap (config `render.fps`). |
| `--title` | project name | Window title. |
| `--log_level` | `warning` | Engine log entries at this level or above are printed to stderr. |
| `--mute` | `false` | Silence all audio (config `audio.mute`). |
| `--rebake` | on in editor, off in game | Bake stale project assets first. |
| `--exit_after_frames` | `0` | Quit N rendered frames after the project is ready (automated runs). |
| `--screenshot` | | With `--exit_after_frames`: save the last frame as PNG (needs `WISH_ENABLE_AUTOMATION`). |
| `--list_scenes` | | Print the project's scenes and exit. |
| `--new_project` | | Create an empty project in this directory, then open it ([releases.md](releases.md#making-a-game)). Not with `--project`. |
| `--build`, `--clean_build` | | Bake and build the project's packages into its `build_dir`, then exit ([packages.md](packages.md)). |
| `--version` | | Print the engine and project format versions. |
| `--font_size` | `16` | UI font size. |
| `--platform` | the machine's | Run as on another platform, e.g. `android` or `browser,mobile,low` ([platforms.md](platforms.md)). |
| `--config` | `./genie.json` | Runtime config file (below). |
| `--mcp_port`, `--mcp_bind`, `--mcp_token` | off | MCP server for AI agents ([mcp.md](mcp.md)). |
| `--net_host[=port]` | off | Host a multiplayer session (port: config `net.port`, 27015); implies `--mode=game` ([networking.md](networking.md)). |
| `--net_connect=address[:port]` | off | Join the session at that address; implies `--mode=game`. |
| `--net_mode` | `client_server` | With `--net_host`: `client_server` (the host relays) or `p2p` (direct links). |
| `--net_name` | | This player's display name. |

Exit codes: `0` ok, `1` runtime error, `2` bad option or project, `3` scene
failed to load, `4` renderer unavailable.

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

The project's `"settings"` lie below this file, and its `"platforms"` between
the two: settings for phones, weak devices and so on ([platforms.md](platforms.md)).

### Editor DPI scaling

The editor scales its fonts, icons and widgets to the display's DPI. To turn
that off, set this in `genie.json` or in the project's `"settings"`:

```json
{ "editor": { "dpi_scaling": false } }
```

It is read at startup and is on by default.

### Default values in scene and prefab files

The editor writes only the fields that differ from the default of their class,
so files stay short; a field that is not there has the default. If a class gets
another default later, objects that never changed the field follow it. To write
every field instead, set this in the project's `"settings"`:

```json
{ "editor": { "omit_default_values": false } }
```

A file changes when it is saved the next time. Both forms load the same way.

## Authoring a sprite shader

A sprite's `SpriteComponent` can reference a `.shader` that replaces the
fragment stage of the geometry pass for that sprite. It is a `.meta` with
toolchain `shader` plus one GLSL body, and runs on both backends:

```json
{
  "toolchain": "shader",
  "sources": [{"role": "fragment", "path": "tint.frag.glsl"}],
  "shader_params": [
    {"name": "rim_power", "component_count": 1, "default_value": [0.6], "usage": "Custom"},
    {"name": "clock", "component_count": 1, "default_value": [0], "usage": "Time"}
  ],
  "shader_textures": [{"name": "mask_tex"}]
}
```

```glsl
void main() {
  vec4 c = genie_sprite_albedo(v_uv);
  float m = texture(mask_tex, v_uv).r * (0.5 + 0.5 * sin(clock));
  c.rgb = mix(c.rgb, vec3(1.0, 0.0, 1.0), m * rim_power);
  genie_finish(c, genie_sprite_normal(v_uv), v_emissive);
}
```

The Assets panel's **+** button > **Sprite Shader** starts one that draws the
image unchanged.

Write no `#version` and no declarations: genie adds them. Call
`genie_finish(albedo, normal_xy, emissive)` once; it discards empty texels and
writes the whole G-buffer. Stay within the common GLSL 3.30 / ES 3.00 subset
(float literals with a dot): the toolchain validates both, with your line
numbers in errors.

- **Varyings**: `v_uv` (addresses the atlas page, not the image),
  `v_emissive`, `v_color`, `v_facing`, `v_normal_sign`, `v_normal_turn`, `v_haze`
  (the layer's haze; `genie_finish()` applies it).
- **Helpers**: `genie_sprite_albedo(uv)` (tint times image),
  `genie_sprite_normal(uv)` (both follow the sprite's
  [texture filter](texture_filtering.md)), `genie_luma`, `genie_hash`, `genie_noise`.
- **Parameters**, by name. `usage: "Custom"` is set on each sprite in the
  Inspector; any other (`Time`, `CameraPosition`, `ViewportSize`,
  `PrimaryLightPosition`, `PrimaryLightColor`, `PrimaryLightIntensity`,
  `ImageRect`) is filled in every frame.
- **The place within the image**, 0 to 1: declare `{"name": "image",
  "component_count": 4, "usage": "ImageRect"}` and write
  `vec2 p = (v_uv - image.xy) / (image.zw - image.xy);`.
- **Textures**, by name: a texture path on each sprite. The image itself is
  always there as `albedo_tex` and `normal_tex`.

A source that starts with `#version` is a complete shader of the older form.
It still works on `sdl3_gpu`; on `sdl3_gl` its sprites are drawn with the
built-in shader, and the bake says so.

Assign the shader with `sprite_component::set_shader_name()` (scripts:
`sprite.shader_name = "shaders/tint.shader"`; in the editor, drop its tile on
the sprite's Shader slot). It is loaded when the sprite is first drawn. The sprite's `"shader_params"` and
`"shader_textures"` then follow the shader's declarations.

The shader's tile in the Assets panel shows it on a sprite of a built-in scene;
the **Preview** section in the Inspector plays the same scene and follows a
parameter while it is dragged. If its defaults show nothing, add a `"preview"`
block; see [post_processing.md](post_processing.md)'s "Previews".

![A sprite shader in the Inspector](images/shader_preview.png)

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

genie::coroutine attack_sequence(genie::pose_component& pose, genie::animated_sprite_component& anim, float tx, float ty) {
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

The editor's **Game** panel shows the game as the player does, on a screen of the project's resolution (`settings.video` in `genie.project`), scaled to the panel with black bars. The dropdown above it picks another aspect ratio (4:3, 3:2, 16:10, 16:9, 21:9, 32:9, 9:16) at the same height, or **Free**, which fills the panel.

`./build/app/genie --mode=game` runs the player instead of the editor: only the in-game view (`GameShell`), rendered through the scene's active `CameraComponent`.

Add `--perf` to start the player with the compact performance overlay; F3 cycles hidden, compact and full ([performance.md](performance.md)).

Two more player panels: F4 toggles the Debug panel (view mode: Lit, Wireframe, Albedo, Normals, Lighting Only, Shadow Buffer; overlays: grid, navigation, collision) and F5 toggles the engine Log panel. Config `debug.key`/`log.key` rebind them; `debug.allow: false`/`log.allow: false` disable them (as `perf.allow` does for F3). Closing the Debug panel restores the Lit view and hides the overlays.

F12 opens the **overlay** (config `overlay.key`, `overlay.allow`), like Steam's: the game is darkened and reads no keyboard, mouse or gamepad input (held actions end), a full-width menu bar toggles the panels (Panels menu; Performance has Compact and Full) and "Pause While Open" (Game menu; off by default), and the panels can be moved, resized and docked (drag a panel onto the window's edge; the game keeps its full size underneath). F12 or "Resume Game" closes it; the active panels stay visible over the running game but ignore the mouse. Note the game's own action maps still see F12 as a key while the overlay is closed, so do not bind it.
