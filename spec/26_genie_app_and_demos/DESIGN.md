# 26_genie_app_and_demos — production genie application, demo asset pack and demo scenes

## 1. Purpose and scope

Replace the hard-coded demo application (`app/demo_client.*`) with a
data-driven, production-style `genie` application modeled on Unity's
editor/player and Godot's single `godot` binary. Ship a demo **project** with
it: an original 2D top-down pixel-art asset pack (terrain, environment,
characters, enemies, FX, UI, audio, music) carrying normal and depth maps for
the deferred pipeline, and one demo scene per engine component/system.

Three deliverables, one project, because each one validates the next: the app
runs projects, the asset pack feeds the scenes, the scenes prove the app and
the engine.

1. **The `genie` application** (section 3) opens a project directory, runs
   in **editor mode** (`EditorShell`) or **game mode** (`GameShell`), and is
   configured from the command line (scene, renderer, resolution, window,
   render mode, ...). It contains no content of its own: everything it shows
   comes from the project's files (`.scene`, `.prefab`, `.py`, input maps).
2. **The demo asset pack** (section 5): procedurally generated, original
   pixel art and audio, produced by committed, deterministic Python
   generators in `tools/demo_content/`, each image with color, normal and
   depth channels in the `texture_atlas` naming convention.
3. **The demo scenes** (section 6): a hub scene plus one scene per subsystem
   (rendering, lighting, particles, animation, physics, triggers, audio,
   input, navigation, scripting, prefabs, camera, text/UI, video).

Building these exposed engine gaps a pixel-art top-down game cannot work
around. Closing them is in scope, each as a minimal change to its own
subsystem (section 4).

### 1.1 Not in scope

- Export/packaging of standalone game builds (Godot export templates, Unity
  build settings), a project manager/creation wizard GUI, asset store.
- Tilemaps themselves: they are their own project
  ([spec/30_tilemaps](../30_tilemaps/DESIGN.md)), which added the `tiles`
  atlas, the demo tilesets and the four tilemap scenes below. The older
  scenes still build terrain from pre-composed ground chunks (5.4).
- A playable adventure demo, a player controller and enemy AI. Each needs
  its own design; the demos here use small, scene-local scripts (6.1) that
  are explicitly not reusable controllers.
- Y-sorting. Occlusion comes from the depth buffer: each object's
  `pose_component` depth plus its per-pixel depth texture (5.2, 5.3).
- Shadows, post-processing filters beyond the camera tint (now spec/34_post_processing), new renderer
  backends.
- Recreating any existing game. The art direction is "top-down action
  adventure in a modern pixel-art style"; every character, creature,
  item, name and tune is an original design.
- Embedding genie in another program (the C ABI and bindings were later
  removed entirely, spec/05_server).

### 1.2 Files owned or changed

| Path | Change |
|---|---|
| `app/main.cpp` | Rewritten: option parsing, project open, server start, mode dispatch. |
| `app/app_options.{hpp,cpp}` | New: CLI flag parsing and precedence into one `app_options` struct, unit-testable without `main()`. |
| `src/server/project.{hpp,cpp}` | New: `genie::project`, the `genie.project` manifest parsing and validation (in `genie_core`: `genie::server::set_project()` takes one). |
| `app/app_client.{hpp,cpp}` | New: the generic `genie::client` (opens the startup scene, enables input maps, instantiates the shell). Replaces `demo_client`. |
| `app/demo_client.*`, `genie_demo_client` target | Removed (last plan step). |
| `projects/demo/` | New: the demo project (manifest, `assets/`, baked `resources/` gitignored). |
| root `assets/` demo content | Moved into `projects/demo/assets/` (fonts) or deleted (placeholder icons, demo scripts, `demo_tint` shader moves to the lighting demo). README logo path updated. |
| `tools/demo_content/` | New: Python art/audio/video generators, palette, sprite definitions, scene bootstrap scripts. |
| `src/toolchains/copy_toolchain.*` | New `"copy"` toolchain (G4). |
| `src/toolchains/texture_atlas_toolchain.*` | `"filter"`, `"padding"` options (G1). |
| `src/render/*`, `src/imgui/genie_ui_renderer.*`, `src/imgui/shaders/*` | Nearest sampling, ambient light, emissive, pixel snap (G1-G3, G5). |
| `src/scene/` | `light_component` Ambient type, `camera_component` pixel snap, `animated_sprite_component` emissive. |
| `src/assets/material_asset.*` (removed since: spec/42_sprite_surface) | `"emissive"` field, now on `sprite_component`. |
| `src/server/genie_server.*`, `src/server/genie_context.*` | Project-rooted session sandbox, source write-back (G6). |
| `src/config/config.*` | Layered load (G7). |
| `src/scene/layer.*`, `src/scene/scene.cpp` | Layers save their key's readable name (`"name"`), re-registered on load, so a scene loaded in a fresh process shows its layer names. |
| `src/logging/genie_log.*` | `parse_log_level()`, `set_log_echo_level()` for `--log_level`. |
| `tests/` | App, project, asset-pack validation, demo-scene smoke and screenshot tests. |
| `docs/examples.md`, `docs/demo_content.md` (new), `docs/building.md`, `README.md` | Updated. |

## 2. Design goals

1. **The app has no content.** Every scene, script, prefab and asset is a
   project file. Removing `projects/demo/` leaves a working, empty-capable
   engine binary; pointing it at another project runs that project.
2. **One binary, two modes.** `--mode editor` and `--mode game` run the
   same project files through the same server; game mode is exactly what
   the editor's Play shows in its Game panel.
3. **Every flag is scriptable and testable.** Options parse into a plain
   struct with a documented precedence (CLI > project settings > `--config`
   file > built-in default); a bad value is a clear error and a non-zero
   exit code, never a silent fallback.
4. **The asset pack is reproducible and original.** Generators are
   deterministic (fixed seeds, pinned palette); outputs are committed so a
   build needs no Python; a test re-checks the channel invariants.
5. **Each demo isolates one system** and is reachable from the hub, so a
   regression is visible by opening one scene.
6. **Engine gaps are closed in the engine, under render-mode parity**
   (spec/01_core_architecture/DESIGN.md), not worked around in demo scripts.

## 3. The genie application

### 3.1 Projects

A project is a directory holding a `genie.project` manifest (JSON, read with
`bison::extensions::from_json()`):

| Key | Type | Default | Meaning |
|---|---|---|---|
| `name` | string | directory name | Window title and log tag. |
| `version` | string | `"0.0.0"` | Informational. |
| `format` | int | `1` | Manifest format; a higher value than the app knows is an error. |
| `startup_scene` | string | required | Resource-relative `.scene` opened by both modes. |
| `assets_dir` | string | `"assets"` | Source assets with `.meta` files. |
| `resources_dir` | string | `"resources"` | Baked output; the session sandbox root. |
| `folders` | (string \| `{path, name}`)[] | `[]` | External source folders, each mounted as the top-level folder `name` (default: its own). |
| `input_maps` | string[] | `[]` | Action maps loaded and enabled at startup, in order. |
| `platforms` | object | `{}` | Settings by platform tag (`mobile`, `browser`, `touch`, `low`, ...), merged over `settings` where the tag applies, in the order of `platform::info::tags()` (`src/platform/platform.hpp`, docs/platforms.md). An unknown tag fails the open. |
| `settings` | object | `{}` | Same dotted-key tree as `genie.json` (`video.width`, `render.mode`, `render.fps`, `audio.master_volume`, ...), lowest-precedence layer of `genie::config`. |

`genie::project::open(path)` (`src/server/project.hpp`) accepts the directory or the manifest file itself,
resolves `assets_dir`/`resources_dir` relative to the manifest, and throws
`std::runtime_error` naming the file and key on a missing required key, a
wrong type or a missing `startup_scene` file.

**External folders** (`src/source_tree/`) share assets between projects. A
folder is mounted *by name* into the source tree instead of being overlaid on
`assets/`: every resource path then names one file, and nothing is shadowed.
It bakes into `resources_dir/<name>/`, so the session sandbox, the loaders,
packaging and the player know nothing of folders; only code that reads or
writes *sources* does, through `genie::source_tree` (the asset processor,
which reads `folders` from the manifest itself, editor write-back, `.info`
sidecars, package declarations and script debugger paths). Consequences:

- Content refers to shared assets by `<name>/...`, so projects sharing a
  folder must use one name for it.
- An import in a folder has the folder as its project: its sources, outputs
  and lock file are inside it, and the lock reads the same in every project.
- Folders may not overlap the project's assets or resources or each other, so
  no file is baked twice.
- A built player project has no sources and drops the key.

Project resolution order when `--project` is unset: a `genie.project` in the
working directory, then the compile-time `GENIE_DEFAULT_PROJECT`
(`projects/demo` in a source build, `/project` in the wasm build), else
exit code 2. A relocatable release build (`GENIE_RELOCATABLE`,
`docs/releases.md`) compiles in no path: it looks for `projects/demo`, the
asset baker and the sketch resources beside its executable
(`app/install_layout.hpp`).

### 3.2 Command line

gflags, as today. Flags not listed keep their current meaning
(`--web_port`, `--web_bind`, `--mcp_*`, `--font_size`, `--config`).

| Flag | Default | Meaning |
|---|---|---|
| `--project` | see 3.1 | Project directory or `genie.project` file. |
| `--mode` | `editor` | `editor` (`EditorShell`) or `game` (`GameShell`). `--game` stays as a deprecated alias for `--mode=game` (it prints a warning). |
| `--scene` | project `startup_scene` | Resource-relative scene to open instead. |
| `--renderer` | `sdl3_gpu` (`sdl3_gl` in wasm) | Unchanged values. |
| `--width`, `--height` | `1280`, `720` | Window size (config `video.width`/`video.height`). |
| `--fullscreen` | `false` | Desktop-fullscreen window (config `video.fullscreen`). |
| `--vsync` | `false` | Present with vsync (config `video.vsync`). Opt-in: swap interval 1 hangs some GL drivers that never deliver a vblank, and the render loop's `--max_fps` cap already paces frames. |
| `--max_fps` | `60` | Render rate cap (config `render.fps`). |
| `--title` | project `name` | Window title. |
| `--log_level` | `info` | Minimum engine log level (`src/logging/genie_log.hpp` levels). |
| `--mute` | `false` | Master volume 0. |
| `--rebake` | `true` in editor, `false` in game | Run `genie_asset_processor` on the project before opening it. |
| `--exit_after_frames` | `0` | Quit N rendered frames after the project is ready (0 = never), so loading time does not change what they show; for CI smoke runs. |
| `--screenshot` | `""` | With `--exit_after_frames`, write the last frame as PNG to this path (through the renderer's automation readback, spec/07_rendering/DESIGN.md). |
| `--list_scenes` | `false` | Print the project's `.scene` files and exit 0. |
| `--new_project` | `""` | Create an empty project in this directory (`genie::create_project()`, `src/server/new_project.hpp`: manifest, one-layer startup scene, startup package `main`), then open it as `--project`. Conflicts with `--project`. |
| `--version` | — | Print engine and project format version, exit 0 (gflags' own `--version`, fed by `gflags::SetVersionString()`). |

`app/app_options.*` owns the flags. `collect_flags()` snapshots them into a
`flag_map` (value text plus "set on the command line"), and everything after
is plain, testable functions: `parse_app_options()` validates,
`command_line_config_layer()` turns the explicitly set config-backed flags
into the **top** `genie::config` layer, and `resolve_from_config()` reads
every config-backed option back from the layered config (project settings <
`--config` file < command line). Because the command line is a config layer,
engine code reading `genie::config` (the audio manager's `audio.mute`, the
server's `render.fps`) honors the flags too. Nothing else reads `FLAGS_*`.

Exit codes: `0` ok, `1` runtime error, `2` bad option or project, `3` scene
failed to load, `4` renderer unavailable in this build or failed to start.

### 3.3 Startup sequence

1. `parse_app_options()` (gflags handles `--version` itself).
2. `project::open()`; `genie::config::load_layers({project.settings,
   --config file, command-line layer})`; `resolve_from_config()`.
   `--list_scenes` prints `project::list_scenes()` and exits here.
3. If `rebake`: run `genie_asset_processor` on `assets_dir` →
   `resources_dir` as a subprocess (in-process baking would link the atlas
   toolchain's stb copy next to wish's); a failure is fatal in game mode
   and a logged error in editor mode. Then the scene must exist in
   `resources_dir`, else exit 3 before any window opens.
4. Construct the renderer (`make_renderer()`, taking `app_options`; window
   options via `set_window_options()`), `genie::server`,
   `set_project(project)` (3.4), `set_quit_handler()` (closes the
   renderer), theme, `start()`, optional MCP.
5. Run `app_client` over the in-memory transport:
   `scene_manager.load(scene, <file stem>)`, `input_manager` load+enable of
   each map in each `input_maps` file (baked `.inputmap`, spec/40), then instantiate
   `EditorShell` (`"scene"`, `"scene_path"` so Save writes back to the
   file) or `GameShell` (`"scene"`), and print `[genie] project ready`.
   Game mode starts the simulation running; editor mode starts in edit mode
   (spec/21_editor_ux/DESIGN.md section 11). The player is chrome-free: no
   tab bar, so the whole window height goes to the game view.
6. Wait for quit: window close, a script's `genie.app.quit()` (ignored
   while an editor UI is attached, like Unity's `Application.Quit`), or
   `--exit_after_frames` (counted by `deferred_capable_renderer::
   frames_presented()`; the idle editor is asked for frames meanwhile). The
   `--screenshot` is captured right then, while the session still draws.
   `stop()`.

The browser build runs the same sequence; `run_in_browser()` keeps its
threading (spec/20_webassembly/DESIGN.md section 2) and the project is
preloaded at `/project`.

### 3.4 Project-rooted sandbox and write-back (G6)

Today the client uploads every resource into a per-session sandbox. With a
project, `genie::server::set_project()` makes each session's `resource_dir`
the project's `resources_dir` directly (wish's
`context::adopt_persistent_resource_dir()`, before the managers attach), so
nothing is copied and large assets (music, video) cost nothing at startup.
`set_assets_dir()` (the existing source write-back path) is set to the
project's `assets_dir`.

Editor saves follow that write-back path: File > Save of a scene writes the
baked file, then `asset_manager::write_back_copy()` copies it to
`assets/<path>` and adds a `"copy"` `.meta` (named after the file's stem)
if there is none, so a saved scene survives a rebake and is committed with
the project. `prefab_manager`'s prefab writes do the same. Without a
project (no source directory) only the baked file is written. Play mode's
temporary scene saves go straight through `scene_manager` and are never
written back.

`app_client` therefore uploads nothing; `upload_file()` stays available for
remote clients over a socket transport, which keep the old per-session
sandbox (no project set).

### 3.5 Old demo deprecation

`demo_client` is deleted, not kept behind a flag: a second content path in
C++ would drift from the data-driven one. Its coverage moves to tests on the
demo project (section 7): `test_genie_app.cpp` drives `app_client` against
`projects/demo`, and `test_demo_lighting.cpp` becomes the lighting demo's
screenshot test. The wasm smoke test waits for a new marker,
`[genie] project ready`.

## 4. Engine prerequisites

Each is a small change owned by an existing subsystem; implementing it
updates that subsystem's `DESIGN.md`. Every rendering change works on
`sdl3_gpu`, `sdl3_gl` (desktop and GLES) and `web_deferred`, and in the
forward path's code as far as it has a counterpart. Note that the forward
path (`render_viewport_forward()`) draws nothing on genie's real backends:
none of them implements `begin_render_target()`, so it only runs against
test mocks. That is why the app has no `--render_mode` option and the
lighting demo compares lights and debug views, not render modes.

| Id | Change | Contract | Owning design |
|---|---|---|---|
| G1 | Pixel-art sampling | Atlas `.meta` gains `"filter": "linear"\|"nearest"` (default linear) and `"padding"` (px, default 1 -- the fixed border atlases always had; edge pixels extruded into it). The manifest records `filter`; a nearest atlas also gets point-sampled thumbnails and channel resampling. `deferred_capable_renderer::set_texture_filter()` registers each page texture's filter; `sdl3_gpu` binds a second (nearest) sampler, `sdl3_gl` sets the texture's filter at bind, `web_deferred` tags the texture id with bit 30 and `client.js` binds a WebGL2 sampler object, and the forward path brackets quads with ImGui's `DrawCallback_SetSampler*` callbacks. | 13, 07 |
| G2 | Ambient light, directional elevation | `light_component.light_type` gains `"Ambient"`: adds `color * intensity` to every lit pixel, no position, no N·L. Several ambients add. Counts toward the 16-light cap. Directional lights were purely horizontal (`light_dir = -normalize(dir.xy, 0)`), so they never lit flat surfaces; a new `"elevation"` field (degrees, default 0 = old behavior) tilts them toward the light side: the uniform's `dir.xy` is scaled by `cos`, `dir.z = sin`. | 04, 07 |
| G3 | Emissive | `material_asset` (and its `.material`/`.mat` files) and `animated_sprite_component` gain `"emissive"` (float 0..1, default 0; video stays 0). It rides in the geometry vertex (`uv_depth` grows to vec4) and the geometry pass writes `normal.a = 1 - emissive`; the lighting pass outputs `mix(albedo * lit, albedo, 1 - normal.a)`. The normal alpha (not albedo alpha, which carries transparency, nor the depth target, which custom material shaders fill with `final_depth` in every channel) keeps existing material shaders working: they write 1.0, i.e. fully lit. `1` = unlit (HUD, flames, lava, crystals). Particles stay unlit as before. Since spec/42_sprite_surface, `"emissive"` lives on `sprite_component` and materials are gone. | 03, 07, 14 |
| G4 | Copy toolchain | `"copy"` toolchain: copies its `"file"` source unchanged to the output path. Used for `.wav`, `.scene`, `.prefab`, `.mp4`, `.webm`. | 13 |
| G5 | Pixel snap | `camera_component` `"pixel_snap"` (bool, default false): rounds the camera position to a whole screen pixel and its zoom to an integer, so texels stay square. | 21 (section 15) |
| G6 | Project sandbox | Section 3.4. | 05 |
| G7 | Layered config | `genie::config::load_layers(span<dynamic>)`: later layers override earlier ones key by key; still immutable after load. `load(path)` stays as a one-layer wrapper. | 01 (config) |
| G8 | Window options and app control | `sdl3_gpu_renderer`/`sdl3_gl_renderer::set_window_options(fullscreen, vsync)` before `setup()`. `deferred_capable_renderer` gains `request_close()` (OR-ed into each backend's `should_quit()`) and `frames_presented()` (counted in each `end_frame()`), for `genie.app.quit()` and `--exit_after_frames`. | 07 |

## 5. Demo asset pack

### 5.1 Art direction and conventions

- **Modern pixel art.** No console-era limits: high-resolution sprites,
  rich palettes, smooth multi-frame animation, sub-pixel animation and
  selective (colored) outlines, in the style of current indie top-down
  games.
- **Grid and scale.** 32×32 px terrain grid; characters in 64×64 frames
  (hero and NPCs about 32×48 px of body), regular enemies 48-64 px, the
  large creature 128×128, trees up to 128×160, houses 192×192. One world
  unit = one source pixel. Reference view is 640×360 world units (camera
  `orthographic_size` 180, `pixel_snap` on): 2× at 720p, 3× at 1080p, 6× at
  4K.
- **Palette.** A curated master palette of up to 128 colors
  (`tools/demo_content/palette.json`) organized as hue-shifted ramps
  (shadows cooler, highlights warmer); every sprite draws from it so the
  pack stays coherent. Dithering only for textures (stone, sand), never for
  shading gradients.
- **Perspective.** Top-down 3/4: ground seen from above, standing objects
  (trees, characters, walls) show their front face.
- **Directions.** Characters have explicit down/up/left/right frames. No
  sprite is mirrored at runtime: a negative x scale would flip the albedo
  but not the normal map's x component, so mirrored lighting would be wrong.
- **Atlases.** `filter: nearest`, `padding: 2`. One atlas per category so a
  scene loads only what it uses: `terrain`, `environment`, `characters`,
  `enemies`, `fx`, `items`, `ui`. Page size 4096.
- **Naming.** `texture_atlas` convention (spec/13_asset_toolchains/DESIGN.md):
  `<base>_<channel>[_<anim>_<frame>]`, where `<anim>` is one token
  `<action>-<direction>` (e.g. `hero_color_walk-down_02.png`). Step 1 of
  the plan confirms `parse_atlas_image_name()` keeps hyphenated tokens whole.

### 5.2 Normal and depth maps

> **Superseded in part** by [../28_unified_deferred_rendering/DESIGN.md](../28_unified_deferred_rendering/DESIGN.md):
> there is no depth buffer and no depth map any more. Overlap comes from
> layer order and each layer's `sort_mode` (spec 27). Pose depth and the
> `Depth` mode were later removed
> ([../56_scene_grid/DESIGN.md](../56_scene_grid/DESIGN.md) section 3.7); a
> point light's height is its floor pivot (spec 33 section 3.7). The demo pack
> ships colour and normal maps only.


Each sprite is authored as a palette-indexed pixel grid plus a **height map**
of the same size; normal and depth channels are derived from height, never
painted:

- **Height.** From shape primitives assigned per sprite region (dome for
  slimes, bushes, canopies; cylinder for trunks, pillars, limbs; bevelled
  box for crates, walls, chests; flat for ground and UI), plus a small
  luminance term for surface detail (bark, cobbles, grass blades).
- **Normal.** Gradient of the height map times a per-material strength
  (strong for stone and metal, soft for cloth and foliage):
  `n = normalize(-dh/dx, -dh/dy, 1 / strength)` in image axes, encoded
  `rgb = n * 0.5 + 0.5`. Transparent pixels get the flat normal
  `(128, 128, 255)`.
- **Depth.** Per-pixel depth offset in the object's band (5.3), so two
  overlapping sprites interleave by the depth test, not by draw order. For
  ground and flat props it is the height map scaled toward the viewer. For
  standing objects (trees, walls, characters) it also encodes the object's
  footprint: pixels of the part that stands over the ground behind it
  (a canopy, a wall's top) are pushed back so a character standing in front
  of the trunk covers them, while the trunk base stays near: the offset
  rises linearly from 0 at the sprite's base row to the band budget at its
  top row (texels below the base row, e.g. a shadow, stay 0). A character
  then stands in front of a tree when its base depth is below the tree's,
  and is hidden by the canopy when its base depth exceeds the tree's base
  depth plus the canopy texels' offset. Per sprite class ramps are listed
  in `docs/demo_content.md`.
- **Conventions (verified by step 1's screenshots on `sdl3_gpu`).** The
  lighting pass places a fragment at `(world_x, world_y, depth)`, with world
  +y pointing down the screen. Normals therefore use image axes: +x = right,
  +y = **down** (green grows toward the image bottom, the DirectX-style
  convention), +z = toward larger depth, which is where lights sit (a flat
  surface's normal is (0,0,1)). A light at world (-200, 0) lit the test
  dome's left half and one at (0, -200) its top half. Depth: a larger value
  is further back (the depth test keeps the smaller one); a quad with base
  0.5 and a +0.2 depth-map half was covered by a 0.6 quad only on that
  half. Light z is the light's pose depth, so a point light at depth 40-80
  shows normal-map relief on 32-128 px sprites, while a light far above
  (depth 150+) flattens it.

Flat UI art ships with flat normal and zero depth maps and `emissive` 1.

### 5.3 Depth bands

> **Superseded in part** by [../28_unified_deferred_rendering/DESIGN.md](../28_unified_deferred_rendering/DESIGN.md):
> there is no depth buffer and no depth map any more. Overlap comes from
> layer order and each layer's `sort_mode` (spec 27). Pose depth and the
> `Depth` mode were later removed
> ([../56_scene_grid/DESIGN.md](../56_scene_grid/DESIGN.md) section 3.7); a
> point light's height is its floor pivot (spec 33 section 3.7). The demo pack
> ships colour and normal maps only.


All base depths stay inside `[0, 1]` (the geometry pass's known limit).

Since spec/27_sprite_sorting, layers no longer rely on these bands to stay
apart: Deferred gives each layer its own depth slice. The World layer is
`YSort`, so its standing sprites are ordered by their feet, not by the
World band below; their depth only feeds lighting and the depth textures'
per-pixel relief.

Scenes assign `pose_component` depths; the depth textures add at most the
band's per-pixel budget on top.

| Band | Base depth | Per-pixel budget | Contents |
|---|---|---|---|
| HUD | 0.00-0.04 | 0 | Camera-parented UI objects, emissive. |
| Overhead | 0.05-0.08 | 0.02 | Roofs, bridges and canopies the player always walks under. |
| World | 0.10-0.80 | 0.10 | Characters, enemies, props, walls, trees. |
| Ground decals | 0.90 | 0.02 | Paths, shadows, flowers flat on the ground. |
| Ground | 0.93 | 0.05 | Terrain chunks. |

### 5.4 Catalog

Counts are targets; the generator definitions are the source of truth.

| Atlas | Contents | Animated |
|---|---|---|
| `terrain` | 32×32 tile sheet on a regular grid (grass variants, tall grass, dirt, sand, stone floor, dungeon brick, cliffs, wall tops/sides, stairs, bridge, edge transitions grass↔dirt/sand/water, floor↔wall), and ground **chunks** (512×512) composed from those tiles by the generator: meadow, village square, forest floor, shore, dungeon room | Water and lava chunks and tiles (8 frames), shoreline foam |
| `environment` | Oak and pine (32×32), bush, rocks (small/large), flowers, fence, sign, house pieces (walls, roof, door), well, statue, pillar, chest, pot, barrel, crate, pressure plate, lever, door (open/closed), crystal, brazier | Torch and campfire flames, flowers sway (2), chest open (3), door open (3), crystal pulse (4) |
| `characters` | Hero; villager, merchant, sage (original designs) | Hero per direction: idle (6), walk (8), run (8), attack (8), cast (6), hurt (3); death (10). NPCs per direction: idle (6), walk (8); talk (4) |
| `enemies` | Moss slime, cave bat, bone knight, spitter plant, fire wisp, stone golem (128×128) | Each: idle (6), move (8), attack (8), hurt (3), death (8-12); per direction where it moves in 4 directions |
| `fx` | Particle sprites: flame, ember, spark, smoke puff (4 sizes), leaf, raindrop, splash, dust, sparkle, magic orb; hit flash; explosion; arrow, seed, fireball | Explosion (6), splash (4), sparkle (4) |
| `items` | Heart, gems (3 colors), key, coin, potion, bomb, sword, shield | Coin spin (4), gem glint (4) |
| `ui` | 9-slice panel and dialog frames, buttons (normal/hover/pressed), heart container (full/half/empty), icons (sword, shield, bomb, key, coin, gem), cursor, minimap frame, title logo | Cursor blink (2) |

Terrain chunks are drawn as plain textured quads (one object per chunk);
water and lava chunks use `animated_sprite_component`; collisions are static
`rigidbody_component`s placed in the scene.

Fonts: a generated pixel font (`GenieSpritePx`, 12 px cap height, ASCII
32-126 plus Latin-1) built to TTF from glyph grids with `fontTools`; Karla and Cousine
move from the root `assets/fonts/` for the editor-facing demos.

### 5.5 Audio

Generated by `tools/demo_content/audio/` (numpy synthesis, fixed seeds),
written as WAV (`sound_asset` also accepts MP3, FLAC and Ogg Vorbis; WAV needs no encoder).

- **SFX** (22.05 kHz, mono, 16-bit): sword swing, hit, enemy hurt/death,
  hero hurt, pickup coin/gem/heart, key, chest open, door open/close,
  pressure plate, lever, footstep grass/stone, explosion, bomb fuse, arrow,
  fireball, splash, UI move/confirm/cancel, menu open.
- **Loops** (spatial sources): campfire crackle, river, waterfall, wind,
  dungeon drip, crystal hum.
- **Music** (22.05 kHz, stereo, 16-bit, seamless loops of 17-40 s): title,
  village, overworld, dungeon, boss, and a victory sting. Composed as note
  patterns in Python (square/triangle/noise voices with envelopes), so the
  score is reviewable text.

Size budget: the whole demo project's committed binary content stays under
80 MB (art about 40 MB at three channels per image; music about 2.6 MB per
minute of stereo 22.05 kHz).

### 5.6 Video

One packed-grid clip (spec/16_video/DESIGN.md: 2×2 color/mask/normal/depth)
of a swirling magic portal, 256×256 per cell, 4 s loop with a hum track,
rendered from the generators' frames and encoded with the `ffmpeg` CLI
(developer-time only). The video demo is skipped when `GENIE_ENABLE_VIDEO`
is off.

### 5.7 Generators

`tools/demo_content/` (Python 3, Pillow, numpy; `fontTools` for the font;
`ffmpeg` CLI for video):

- `generate.py [--only art|font|audio|video] [--atlas <name>] [--check]`
  writes into `projects/demo/assets/` and is idempotent; `--check`
  regenerates art, font and audio into a temp copy and fails if any
  committed file differs (byte-identical output: seeded noise, no PNG/WAV
  timestamps, fixed TTF dates). Video is checked only on request, since its
  bytes depend on the local ffmpeg build.
- **Sprites are drawing code**, not hand-typed palette grids (revised from
  the first draft: grids do not scale to 64 px multi-frame sheets).
  `pixelkit.py` provides a `Canvas` whose shapes (dome, capsule, bevelled
  box, polygon, line) write a palette ramp + shade, an analytic height and a
  normal strength per pixel; `save()` derives the normal and depth channels
  from that height (5.2) and adds selective outlines. One module per atlas
  under `sprites/`; characters and humanoid enemies share one parametric
  rig with per-action pose functions, so frames stay consistent.
- Audio is a small numpy synthesizer (`audio/synth.py`); music is written
  as note patterns (reviewable text) and loops seamlessly (wrapped echo
  tails, crossfaded ambience).
- The build never runs the generators; outputs and their `.meta` files are
  committed. Only `resources/` is gitignored. `docs/demo_content.md` is the
  user guide.

## 6. Demo scenes

### 6.1 Project layout

```
projects/demo/
  genie.project            startup_scene: scenes/hub.scene
  assets/
    textures/<atlas>/ + <atlas>.meta
    scenes/*.scene         prefabs/*.prefab    fonts/ tilesets/ postfx/ video/
    scripts/common/*.py    scripts/demos/*.py  shaders/
    input/player.json  input/menu.json   (sources of player.inputmap, menu.inputmap)
    audio/sfx/*.wav  audio/loops/*.wav  audio/music/*.wav
    fonts/   video/
  resources/               baked, gitignored
```

Common scripts (`scripts/common/`): `demo.py` (Esc/Back returns to the
hub), `mover.py` (moves an object from the `Move` action and picks the
matching walk/idle animation by direction; no combat, no state machine),
`follow.py` (smoothed follow camera), `menu.py`/`menu_item.py` (the hub
menu), `music.py`. These are demo scaffolding, not the engine's player
controller (1.1). Shared prefabs: `coin`, `slime`, `torch`, `house`; the
other props are built per scene by the bootstrap helpers (6.3).

### 6.2 Scene list

| Scene | Showcases | Content |
|---|---|---|
| `hub` | Text, UI art, menu input map, `genie.scene.load`, music | Title logo, a menu of every demo navigable by keyboard, gamepad, mouse and touch. |
| `sprites` | Mesh images, atlases, batching, depth-texture occlusion, pixel snap | A village of ground chunks, trees and houses; walk in front of and behind them; an overlay prints draw calls and object count. |
| `lighting` | Point, directional (with elevation), ambient lights; normal and depth maps; emissive; sprite shader | Night camp: flickering torches (script), moonlight, glowing crystals, a statue drawn with the `demo_tint` shader, a day/night cycle on a key; keys toggle each light group. |
| `particles` | Emitters, curves, attractors, force fields, collision, bounds | Campfire (fire + embers + smoke), anvil sparks, wind field with leaves, rain with ground-collision splashes, magic orb with an attractor, click-to-explode burst. |
| `animation` | `animated_sprite_component`, frame rate, loop/iterations, start/end events | A gallery of every character, enemy and animated prop, keys to cycle actions and directions, an end event playing a sound. |
| `physics` | Dynamic/kinematic/static bodies, shapes, impulses, collision events | Push crates and barrels, a kinematic moving platform-style log bridge, bombs applying radial impulses, collision sounds. |
| `triggers` | `trigger_component`, `on_enter`/`on_exit`, events | Pressure plates opening doors, a chest room, pickups that update the HUD. |
| `audio` | Spatial sources, listener, music crossfade | River, waterfall and campfire loops panned by position; crossing zone triggers crossfades village → forest music. |
| `input` | Action maps, composites, gamepad, touch gestures, map switching | Live display of every action's value; pinch zooms and pan drags the camera; Tab switches to the menu map. |
| `navigation` | Nav grid bake, weighted A*, terrain costs, dynamic blockers | Click a point: agents follow `find_path` around walls to it (a path follower, not AI); a road vs mud cost difference; doors that block and unblock; the path overlay. |
| `scripting` | Behaviours, generator coroutines, messages, save data | NPC patrols and a coroutine-driven dialog (walk, face, talk, wait for input); a save counter persisted across runs. |
| `prefabs` | Instantiation, overrides, nested prefabs | Spawner instantiating enemy and pickup prefabs; houses as nested prefabs (house > door + torch) with per-instance overrides. |
| `camera` | `camera_component` priority, size, tint, pixel snap; layer parallax (spec/25_camera_parallax) | Follow camera, zoom levels, a second camera switched by priority, underwater and night tints, a foreground canopy layer at `camera_distance` 0.6. |
| `text_ui` | Fonts, size, wrapping, rotation, HUD | Dialog boxes, a 9-slice panel, pixel and vector fonts, rotating and wrapped text. |
| `video` | `video_component`, packed grid, audio track | The magic portal lit by a moving light, with its hum spatialized. |
| `tilemap` | Tilesets, terrain painting with transitions, stamps, YSort tiles, tile properties from scripts (spec/30_tilemaps) | Painted grass, pond, beach and dirt path; a village of sliced house stamps, props and tall pines the hero walks around; the ground's `footstep` under the hero, Space digs or fills a pond. Tab cycles the tilemap scenes; the hub has one "Tilemaps" entry. |
| `tilemap_platformer` | Ramp collision | Side-view ground with 45° and gentle two-tile ramps; barrels roll down them. |
| `tilemap_isometric` | Isometric View Pitch (spec/61_isometric_view) | The `view_directions` house, an ordinary tilemap with walls, two levels and shadows, seen as diamonds; T turns the view. |
| `tilemap_buildings` | Buildings and diamond ground (spec/75_buildings) | A town on one tilemap, drawn pixel for pixel in the isometric view: buildings with a picture for each side, a hall without art that shows as blocks; T turns the view. |
| `tilemap_shadows` | Upright wall tilemaps casting shadows (spec/33_2d_shadows section 5.3) | A stone-wall courtyard (`walls.tileset`) on a Flat floor map; the walls, trees and hero cast; the sun circles, T switches to a torch circling the courtyard. |
| `tilemap_ambient_occlusion` | Ambient occlusion from the tile grid (spec/60_tilemap_ambient_occlusion) | A brick room, a pillar, a raised plank floor with a ramp and loose blocks in one map (`dungeon.tileset`); T toggles the effect. |
| `world_village`, `world_forest`, `world_shore` | Worlds (docs/worlds.md): `genie.world`, scene changes with `load_async` | Three scenes of `worlds/demo.world` laid edge to edge. Walking over a shared edge enters the next scene at the matching place; the status line shows the scene and world coordinates. The forest's coordinates start at its corner, the others' at their centre. The hub's "Worlds" entry opens the village. |

### 6.3 Authoring

`.scene` files are the source of truth and are edited in the editor (or over
MCP); the editor's write-back (3.4) keeps the source copy current. Their
first version was produced by Python bootstrap scripts that built each scene
through genie's Python bindings; those scripts were removed with the
bindings (spec/05_server), so new and changed demo scenes are authored in
the editor or over MCP only.

Rejected: keeping the bootstrap scripts as the source of truth. Scenes would
then be uneditable in the editor, defeating the point of showcasing it.

### 6.4 Design decisions

- **No y-sort.** Rejected: deriving depth from screen y per layer. genie
  already resolves occlusion per pixel with the depth buffer and depth
  textures, so authored base depths plus depth maps are enough; sorting
  would duplicate that and fight hand-authored depths. A moving object that
  must change its depth relative to props sets its pose depth from a script
  (a player-controller concern, 1.1).
- **Ground chunks in the pre-tilemap scenes.** One object per 32×32 tile
  would flood the Hierarchy and RMI; 512×512 chunks keep scenes small and
  still exercise batching. Tilemap scenes store tiles in one component per
  tile layer instead (spec/30_tilemaps).
- **No mirrored sprites** (5.1).

## 7. Testing

- **Options and project.** `app_options` precedence (CLI over project over
  config over default), each invalid value → exit code 2 with a message;
  `project::open` on good, missing-key, wrong-type and future-format
  manifests.
- **Engine prerequisites.** Each G-item adds tests in its subsystem's suite
  (ambient and emissive output, pixel snap rounding, layered config, copy
  toolchain, atlas padding/filter manifest, project sandbox and
  write-back).
- **Asset pack validation** (`tests/demo_content/`, GoogleTest, reads the
  committed files): every logical image has color, normal and depth of equal
  size; normals decode to unit length (±2/255) and are flat where alpha is
  0; depth within its band's budget (5.3); animation frames contiguous from 01; every
  `.meta` bakes; every WAV parses with the documented rate/channels; music
  loops start and end within a click threshold.
- **Generator determinism.** `generate.py --check` (Python, run in CI when
  Pillow/numpy are present).
- **Demo scene smoke.** `demo_scene_<name>`, one per scene: the `genie`
  app runs it in game mode for 120 frames with scripts; any error-level
  log fails it. Scene-specific behaviour checks driven by keyboard input
  stay manual: native automation injects into ImGui, not SDL's keyboard
  state. `test_demo_hub.py` (opt-in) clicks a hub entry and checks the
  demo loads.
- **Screenshots.** On a backend with automation readback (sdl3_gl or
  sdl3_gpu with a software device; skipped otherwise): the lighting scene
  differs measurably between lights on/off and an emissive crystal keeps
  its albedo in the dark; the sprites scene samples nearest
  (texels land on whole 2×2 pixel blocks at 2×). The canopy occlusion
  screenshot is not implemented.
- **App end-to-end.** `genie --project projects/demo --mode game --scene
  scenes/hub.scene --exit_after_frames 60` exits 0; a missing scene exits 3.

## 8. Integration boundaries

- **Builds on:** spec/21_editor_ux/DESIGN.md (EditorShell, GameShell, play
  mode, camera), spec/13_asset_toolchains/DESIGN.md (meta, atlas naming),
  spec/07_rendering/DESIGN.md (deferred passes, depth limit, backends,
  automation readback), spec/14_animation, spec/19_particles,
  spec/11_physics, spec/17_navigation, spec/10_audio, spec/12_input,
  spec/16_video, spec/23_scripting, spec/24_prefabs, spec/20_webassembly,
  spec/05_server.
- **Updates:** each design named in section 4's table, plus
  spec/05_server/DESIGN.md and spec/20_webassembly/DESIGN.md for the app
  and sandbox change.
- **wish changes (approved for this project by the user):**
  - Neither turned out necessary. W1 (window options): genie's own
    renderers create their SDL windows, so fullscreen and vsync are
    `set_window_options()` on them. W2 (sandbox root):
    `wish::context::adopt_persistent_resource_dir()` already exists.
  - Any later wish change is made in the wish repository, committed and
    pushed there first, then the `extern/wish` submodule pointer is
    updated in genie (the order CLAUDE.md prescribes for bison).
- **bison:** no changes expected.
- **Depends on this project:** the tilemap project (reuses the terrain tile
  sheet), the player controller and enemy AI projects (reuse the character
  and enemy animations), a later playable adventure demo, the bindings'
  future `project` parameter, an export/packaging project.

## 9. Constraints and invariants

- Render-mode parity: every rendering G-item renders on all three backends,
  including `web_deferred`'s wire protocol (the emissive vertex component
  and the nearest-filter texture-id bit travel with the draw data), and the
  forward path's code handles it where it has a counterpart (section 4's note on
  the forward path).
- Every new capability is a bison field or method with `Description`
  attributes; vector values are single vector fields.
- The app reads options only through `app_options`; managers read settings
  through `genie::config`, never gflags.
- Generators are deterministic and their outputs committed; the build and
  tests never need Python or ffmpeg (except the optional `--check` test).
- All art, audio, fonts and names are original and licensed with the
  repository; no third-party game assets, characters or melodies.
- Depth values stay within the bands of 5.3.
- Platforms: Linux, MSYS2 and MSVC build the app and run all non-screenshot
  tests; paths in `genie.project` are `/`-separated and resolved with
  `std::filesystem`.
