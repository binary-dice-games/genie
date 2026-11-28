# 25_genie_app_and_demos — production genie application, demo asset pack and demo scenes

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
   input, navigation, scripting, prefabs, camera, text/UI, video) and a
   small playable adventure combining them.

Building these exposed engine gaps a pixel-art top-down game cannot work
around. Closing them is in scope, each as a minimal change to its own
subsystem (section 4).

### 1.1 Not in scope

- Export/packaging of standalone game builds (Godot export templates, Unity
  build settings), a project manager/creation wizard GUI, asset store.
- Tile painting in the editor. Tilemaps are edited through the Inspector's
  fields, MCP or scripts; a paint tool is a follow-up project.
- Shadows, post-processing filters beyond the camera tint, new renderer
  backends.
- Recreating any existing game. The art direction is "top-down action
  adventure in the style of 8/16-bit classics"; every character, creature,
  item, name and tune is an original design.
- Opening projects through the C ABI/bindings (`genie_create()` keeps its
  current behavior; a `project` parameter is a follow-up).

### 1.2 Files owned or changed

| Path | Change |
|---|---|
| `app/main.cpp` | Rewritten: option parsing, project open, server start, mode dispatch. |
| `app/app_options.{hpp,cpp}` | New: CLI flag parsing and precedence into one `app_options` struct, unit-testable without `main()`. |
| `app/project.{hpp,cpp}` | New: `genie.project` manifest parsing and validation. |
| `app/app_client.{hpp,cpp}` | New: the generic `genie::client` (opens the startup scene, enables input maps, instantiates the shell). Replaces `demo_client`. |
| `app/demo_client.*`, `genie_demo_client` target | Removed (last plan step). |
| `projects/demo/` | New: the demo project (manifest, `assets/`, baked `resources/` gitignored). |
| root `assets/` demo content | Moved into `projects/demo/assets/` (fonts) or deleted (placeholder icons, demo scripts, `demo_tint` shader moves to the lighting demo). README logo path updated. |
| `tools/demo_content/` | New: Python art/audio/video generators, palette, sprite definitions, scene bootstrap scripts. |
| `src/toolchains/copy_toolchain.*` | New `"copy"` toolchain (G6). |
| `src/toolchains/texture_atlas_toolchain.*` | `"filter"`, `"padding"` options (G1). |
| `src/render/*`, `src/imgui/genie_ui_renderer.*`, `src/imgui/shaders/*` | Nearest sampling, ambient light, emissive, y-sort, pivot, tilemap draw, pixel snap (G1-G5, G7, G8). |
| `src/scene/` | `light_component` Ambient type, `mesh_component` pivot, `layer` y-sort fields, `camera_component` pixel snap, new `tilemap_component`. |
| `src/assets/tileset_asset.*`, `material_asset` | New tileset asset; `"emissive"` field. |
| `src/physics`, `src/navigation` | Tilemap colliders and nav costs. |
| `src/server/genie_server.*`, `src/server/genie_context.*` | Project-rooted session sandbox, source write-back (G9). |
| `src/config/config.*` | Layered load (G10). |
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
   regression is visible by opening one scene; the adventure demo proves
   the systems compose.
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
| `input_maps` | string[] | `[]` | Action maps loaded and enabled at startup, in order. |
| `settings` | object | `{}` | Same dotted-key tree as `genie.json` (`video.width`, `render.mode`, `render.fps`, `audio.master_volume`, ...), lowest-precedence layer of `genie::config`. |

`project::open(path)` accepts the directory or the manifest file itself,
resolves `assets_dir`/`resources_dir` relative to the manifest, and throws
`std::runtime_error` naming the file and key on a missing required key, a
wrong type or a missing `startup_scene` file.

Project resolution order when `--project` is unset: a `genie.project` in the
working directory, then the compile-time `GENIE_DEFAULT_PROJECT`
(`projects/demo` in a source build, `/project` in the wasm build), else
exit code 2.

### 3.2 Command line

gflags, as today. Flags not listed keep their current meaning
(`--web_port`, `--web_bind`, `--mcp_*`, `--font_size`, `--config`).

| Flag | Default | Meaning |
|---|---|---|
| `--project` | see 3.1 | Project directory or `genie.project` file. |
| `--mode` | `editor` | `editor` (`EditorShell`) or `game` (`GameShell`). `--game` stays as a deprecated alias for `--mode=game`. |
| `--scene` | project `startup_scene` | Resource-relative scene to open instead. |
| `--renderer` | `sdl3_gpu` (`sdl3_gl` in wasm) | Unchanged values. |
| `--render_mode` | `deferred` | `deferred` or `forward`, applied to every shell `Viewport` (config `render.mode`). |
| `--width`, `--height` | `1280`, `720` | Window size (config `video.width`/`video.height`). |
| `--fullscreen` | `false` | Desktop-fullscreen window (config `video.fullscreen`). |
| `--vsync` | `true` | Present with vsync (config `video.vsync`). |
| `--max_fps` | `60` | Render rate cap (config `render.fps`). |
| `--title` | project `name` | Window title. |
| `--log_level` | `info` | Minimum engine log level (`src/logging/genie_log.hpp` levels). |
| `--mute` | `false` | Master volume 0. |
| `--rebake` | `true` in editor, `false` in game | Run `genie_asset_processor` on the project before opening it. |
| `--exit_after_frames` | `0` | Quit after N rendered frames (0 = never); for CI smoke runs. |
| `--screenshot` | `""` | With `--exit_after_frames`, write the last frame as PNG to this path (through the renderer's automation readback, spec/07_rendering/DESIGN.md). |
| `--list_scenes` | `false` | Print the project's `.scene` files and exit 0. |
| `--version` | — | Print engine and project format version, exit 0. |

`app_options parse_app_options(argc, argv)` applies precedence once
(`gflags::GetCommandLineFlagInfoOrDie(...).is_default` distinguishes "set on
the command line" from "default", as `main.cpp` already does for
`--width`); nothing else in the app reads `FLAGS_*`.

Exit codes: `0` ok, `1` runtime error, `2` bad option or project, `3` scene
failed to load, `4` renderer unavailable in this build or failed to start.

### 3.3 Startup sequence

1. `parse_app_options()`; `--version`/`--list_scenes` exit here.
2. `project::open()`; `genie::config::load_layers({project.settings,
   --config file})`, then CLI overrides already applied by step 1.
3. If `rebake`: run the asset processor on `assets_dir` → `resources_dir`,
   streaming its output to the log; a failure is fatal in game mode and a
   logged error in editor mode (the editor can still open what is baked).
4. Construct the renderer (`make_renderer()`, now taking `app_options`),
   `genie::server`, `set_project(project)` (3.4), theme, `start()`, optional
   MCP.
5. Run `app_client` over the in-memory transport:
   `scene_manager.load(scene, name)`, `input_manager` load+enable of each
   `input_maps` entry, then instantiate `EditorShell` or `GameShell` with
   `"scene"` and `"render_mode"`. Game mode starts the simulation running;
   editor mode starts in edit mode (spec/21_editor_ux/DESIGN.md section 11).
6. Wait for quit (window close, `--exit_after_frames`, or a script's
   `genie.app.quit()`), write `--screenshot`, `stop()`.

The browser build runs the same sequence; `run_in_browser()` keeps its
threading (spec/20_webassembly/DESIGN.md section 2) and the project is
preloaded at `/project`.

### 3.4 Project-rooted sandbox and write-back

Today the client uploads every resource into a per-session sandbox. With a
project, `genie::server::set_project()` makes each session's `resource_dir`
the project's `resources_dir` directly, so nothing is copied and large
assets (music, video) cost nothing at startup. `set_assets_dir()` (the
existing material write-back path) is set to the project's `assets_dir`.

Editor saves follow that write-back path: File > Save of a scene whose path
maps to a source asset (`assets/<path>` with a `"copy"` `.meta`) writes the
source file and its baked copy, so a saved scene survives a rebake and is
committed with the project. Prefab saves do the same. A file with no source
mapping (scratch saves) is written to `resources_dir` only.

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
updates that subsystem's `DESIGN.md`. Every one works in Forward and
Deferred and on `sdl3_gpu`, `sdl3_gl` (desktop and GLES) and
`web_deferred`.

| Id | Change | Contract | Owning design |
|---|---|---|---|
| G1 | Pixel-art sampling | Atlas `.meta` gains `"filter": "linear"\|"nearest"` (default linear) and `"padding"` (px, default 0; edge pixels extruded into the padding). The manifest records `filter`; the renderer picks a nearest or linear sampler per atlas page. | 13, 07 |
| G2 | Ambient light | `light_component.light_type` gains `"Ambient"`: adds `color * intensity` to every lit pixel, no position, no N·L. Several ambients add. Counts toward the 16-light cap. | 04, 07 |
| G3 | Y-sort | `layer` fields `"y_sort"` (bool, default false) and `"depth_range"` (vec2 `[near, far]`, default `[0.1, 0.9]`) plus `"y_range"` (vec2 world y mapped onto it). At draw time a y-sorted layer's object base depth = `pose.depth + lerp(near, far, inverse_lerp(y_range, world_y))`, larger y (lower on screen) nearer. Derived per frame; `pose.depth` is never rewritten. Picking uses the same value. | 04, 07 |
| G4 | Mesh pivot | `mesh_component` `"pivot"` (vec2, default `[0.5, 0.5]`; `[0.5, 1]` = feet). Rotation/scale and y-sort use the pivot as origin. | 04, 07 |
| G5 | Emissive | `material_asset` and `animated_mesh_component` gain `"emissive"` (float 0..1, default 0). Deferred: written to the albedo target's alpha; the lighting pass outputs `mix(lit, albedo, emissive)`. Forward: same mix. `1` = unlit (HUD, flames, lava, crystals). | 03, 07, 14 |
| G6 | Copy toolchain | `"copy"` toolchain: copies its `"file"` source unchanged to the output path. Used for `.wav`, `.scene`, `.prefab`, `.inputmap`, `.tileset`, `.mp4`, `.webm`. | 13 |
| G7 | Tilemap | `tileset_asset` + `tilemap_component`, section 4.1. | 04, 07, 11, 17 |
| G8 | Pixel snap | `camera_component` `"pixel_snap"` (bool, default false): rounds the camera position to a whole screen pixel and its zoom to an integer, so texels stay square. | 21 (section 15) |
| G9 | Project sandbox | Section 3.4. | 05 |
| G10 | Layered config | `genie::config::load_layers(span<dynamic>)`: later layers override earlier ones key by key; still immutable after load. `load(path)` stays as a one-layer wrapper. | 01 (config) |
| G11 | Window options | Renderer constructors take fullscreen and vsync. If wish's SDL window setup has no hook for them, that is a wish change (section 8). | 07 |

### 4.1 Tilemaps

**`tileset_asset`** (`.tileset`, JSON, `"copy"` toolchain): `"atlas"` (atlas
path), `"tile_size"` (vec2, px), `"tiles"`: an array whose index is the tile
id; each entry is `{"image": "<atlas image name>", "collision": "none" |
"solid" | "water", "nav_cost": float (default 1), "animation": "<atlas
animation name>" (optional), "frame_rate": float, "emissive": float}`.

**`tilemap_component`** (`"TilemapComponent"`), on an object with a
`pose_component` and no `mesh_component`:

| Field | Type | Meaning |
|---|---|---|
| `tileset` | string | Tileset path. |
| `cols`, `rows` | int32 | Map size in tiles. |
| `tiles` | int32[] | Row-major tile ids, `-1` = empty; length `cols*rows`. |
| `collision` | bool (true) | Build static colliders from `solid`/`water` tiles. |
| `color` | color4 | Tint. |

Methods: `set_tile(col, row, id)`, `get_tile(col, row)`, `fill(col, row, w,
h, id)`; out-of-range throws `std::runtime_error`. A tile change marks the
component dirty for render, physics and nav.

- **Render.** One quad-tree entry for the map's bounds; the draw loops
  iterate only the visible tile range and append quads into the existing
  batches (one draw per atlas page per layer). Animated tiles share
  `animation_manager`'s clock. Tiles take the object's base depth (a ground
  tilemap is not y-sorted).
- **Physics.** `physics_manager` builds one static body per tilemap from
  greedy-merged rectangles of collidable tiles, rebuilt when dirty.
  `water` tiles are colliders on a `"water"` collision category so a
  future swim/projectile rule can filter them.
- **Navigation.** `nav_manager` bakes collidable tiles as blocked cells (via
  the colliders above) and each tile's `nav_cost` as terrain cost, the same
  as a `nav_terrain_component` zone.
- **Editor.** Inspector shows the fields; the Hierarchy icon comes from the
  class icon map. Painting is out of scope (1.1).

Rejected: one object per tile. A 64×48 demo map would be 3072 objects in
the Hierarchy, RMI and the quad-tree, and per-tile physics bodies.

## 5. Demo asset pack

### 5.1 Art direction and conventions

- **Grid and scale.** 16×16 px tiles; characters 16×16 (32×32 for the boss
  and large props). One world unit = one source pixel. Reference view is
  320×180 world units (camera `orthographic_size` 90, `pixel_snap` on): 4×
  at 720p, 6× at 1080p.
- **Palette.** One fixed palette of at most 48 colors
  (`tools/demo_content/palette.json`), hue-shifted ramps (shadows cooler,
  highlights warmer), 1 px dark outline on characters and props, none on
  terrain.
- **Perspective.** Top-down 3/4: ground tiles seen from above, standing
  objects (trees, characters, walls) show their front face. Standing
  sprites use pivot `[0.5, 1]` (feet) and live on a y-sorted layer.
- **Directions.** Characters have explicit down/up/left/right frames. No
  sprite is mirrored at runtime: a negative x scale would flip the albedo
  but not the normal map's x component, so mirrored lighting would be wrong.
- **Atlases.** `filter: nearest`, `padding: 2`. One atlas per category so a
  scene loads only what it uses: `terrain`, `environment`, `characters`,
  `enemies`, `fx`, `items`, `ui`.
- **Naming.** `texture_atlas` convention (spec/13_asset_toolchains/DESIGN.md):
  `<base>_<channel>[_<anim>_<frame>]`, where `<anim>` is one token
  `<action>-<direction>` (e.g. `hero_color_walk-down_02.png`). Step 1 of
  the plan confirms `parse_atlas_image_name()` keeps hyphenated tokens whole.

### 5.2 Normal and depth maps

Each sprite is authored as a palette-indexed pixel grid plus a **height map**
of the same size; normal and depth channels are derived from height, never
painted:

- **Height.** From shape primitives assigned per sprite region (dome for
  slimes, bushes, canopies; cylinder for trunks, pillars, limbs; bevelled
  box for crates, walls, chests; flat for ground and UI), plus a small
  luminance term for surface detail (bark, cobbles, grass blades).
- **Normal.** Sobel gradient of the height map times a per-material
  strength (strong for stone and metal, soft for cloth and foliage),
  normalized, encoded `rgb = n * 0.5 + 0.5`. Transparent pixels get the
  flat normal.
- **Depth.** Height scaled into a small per-pixel depth offset (at most
  0.03, i.e. 8-bit values 0..8) so pixels raised toward the viewer are
  nearer. It refines occlusion inside an object's own depth band (a
  character's head over a bush top); the object's band comes from G3.
- **Conventions are verified, not assumed.** The normal axis orientation
  (screen +y up or down, sign of z) and the depth direction must match the
  lighting shader (spec/07_rendering/DESIGN.md "Lighting pass"). The plan's
  first step renders a generated lit test sphere under a light at each of
  four sides and fixes the generator's encoding from the screenshots; the
  chosen convention is then written into `docs/demo_content.md`.

Flat UI art ships with flat normal and zero depth maps and `emissive` 1.

### 5.3 Depth bands

All base depths stay inside `[0, 1]` (the geometry pass's known limit).

| Band | Depth | Contents |
|---|---|---|
| HUD | 0.00-0.04 | Camera-parented UI objects, emissive. |
| Overhead | 0.05 | Tree canopies, roofs, bridges over the player. |
| World (y-sorted) | 0.10-0.90 | Characters, enemies, props, walls. |
| Ground decals | 0.93 | Paths, shadows, flowers flat on the ground. |
| Ground | 0.95 | Terrain tilemap. |

### 5.4 Catalog

Counts are targets; the generator definitions are the source of truth.

| Atlas | Contents | Animated |
|---|---|---|
| `terrain` | Grass (3 variants), tall grass, dirt path, sand, stone floor, dungeon brick floor, cliff faces/edges/corners, wall tops/sides, stairs, bridge, 16-tile edge transitions (grass↔dirt, grass↔sand, grass↔water, floor↔wall) | Water and lava (4 frames), shoreline foam |
| `environment` | Oak and pine (32×32), bush, rocks (small/large), flowers, fence, sign, house pieces (walls, roof, door), well, statue, pillar, chest, pot, barrel, crate, pressure plate, lever, door (open/closed), crystal, brazier | Torch and campfire flames, flowers sway (2), chest open (3), door open (3), crystal pulse (4) |
| `characters` | Hero; villager, merchant, sage (original designs) | Hero: idle, walk, attack, hurt per direction; death. NPCs: idle, walk-down/up/left/right |
| `enemies` | Moss slime, cave bat, bone knight, spitter plant, fire wisp, stone golem boss (32×32) | Each: idle/move, attack, hurt, death; directional where it moves in 4 directions |
| `fx` | Particle sprites: flame, ember, spark, smoke puff (4 sizes), leaf, raindrop, splash, dust, sparkle, magic orb; hit flash; explosion; arrow, seed, fireball | Explosion (6), splash (4), sparkle (4) |
| `items` | Heart, gems (3 colors), key, coin, potion, bomb, sword, shield | Coin spin (4), gem glint (4) |
| `ui` | 9-slice panel and dialog frames, buttons (normal/hover/pressed), heart container (full/half/empty), icons (sword, shield, bomb, key, coin, gem), cursor, minimap frame, title logo | Cursor blink (2) |

Fonts: a generated pixel font (`GenieSpritePx`, 8 px cap height, ASCII
32-126) built to TTF from glyph grids with `fontTools`; Karla and Cousine
move from the root `assets/fonts/` for the editor-facing demos.

### 5.5 Audio

Generated by `tools/demo_content/audio/` (numpy synthesis, fixed seeds),
written as WAV (`sound_asset` accepts WAV/MP3/FLAC; WAV needs no encoder).

- **SFX** (22.05 kHz, mono, 16-bit): sword swing, hit, enemy hurt/death,
  hero hurt, pickup coin/gem/heart, key, chest open, door open/close,
  pressure plate, lever, footstep grass/stone, explosion, bomb fuse, arrow,
  fireball, splash, UI move/confirm/cancel, menu open.
- **Loops** (spatial sources): campfire crackle, river, waterfall, wind,
  dungeon drip, crystal hum.
- **Music** (22.05 kHz, stereo, 16-bit, seamless loops of 30-60 s): title,
  village, overworld, dungeon, boss, victory sting. Composed as note
  patterns in Python (square/triangle/noise voices with envelopes), so the
  score is reviewable text.

Size budget: the whole demo project's committed binary content stays under
30 MB; music is the bulk (~2.6 MB per minute of stereo 22.05 kHz).

### 5.6 Video

One packed-grid clip (spec/16_video/DESIGN.md: 2×2 color/mask/normal/depth)
of a swirling magic portal, 128×128 per cell, 4 s loop with a hum track,
rendered from the generators' frames and encoded with the `ffmpeg` CLI
(developer-time only). The video demo is skipped when `GENIE_ENABLE_VIDEO`
is off.

### 5.7 Generators

`tools/demo_content/` (Python 3, Pillow, numpy; `fontTools` for the font;
`ffmpeg` CLI for video):

- `generate.py [--only art|audio|font|video] [--check]` writes into
  `projects/demo/assets/` and is idempotent; `--check` regenerates into a
  temp dir and fails if any committed file differs (byte-identical output
  is required: no timestamps in PNG/WAV metadata).
- Sprite definitions are text (`sprites/*.txt` palette-index grids with
  region tags for the height primitives), so review diffs are readable.
- The build never runs the generators; outputs and their `.meta` files are
  committed. Only `resources/` is gitignored.

## 6. Demo scenes

### 6.1 Project layout

```
projects/demo/
  genie.project            startup_scene: scenes/hub.scene
  assets/
    textures/<atlas>/ + <atlas>.meta
    tilesets/*.tileset     scenes/*.scene      prefabs/*.prefab
    scripts/common/*.py    scripts/<demo>/*.py
    input/player.inputmap  input/menu.inputmap
    audio/sfx/*.wav  audio/loops/*.wav  audio/music/*.wav
    fonts/   video/
  resources/               baked, gitignored
```

Common scripts: `demo_base.py` (Esc/Back returns to the hub, a HUD title and
key-help line, F1 toggles the help), `player.py` (8-way movement from the
`Move` action, facing animation selection, sword attack), `follow_camera.py`
(smoothed follow with dead zone, clamped to the map). Shared prefabs:
`hero`, each enemy, each pickup, `torch`, `campfire`, `chest`, `door`.

### 6.2 Scene list

| Scene | Showcases | Content |
|---|---|---|
| `hub` | Text, UI art, menu input map, `genie.scene.load`, music | Title logo, a menu of every demo navigable by keyboard, gamepad, mouse and touch. |
| `sprites` | Tilemap, materials, atlases, batching, y-sort, pivot, pixel snap | A village map; walk around and behind trees and houses; an overlay prints draw calls and object count. |
| `lighting` | Point, directional, ambient lights; normal and depth maps; emissive; Forward vs Deferred; G-buffer debug views; material shader | Night camp: flickering torches (script), moonlight, glowing crystals, a day/night cycle on a key; keys switch render mode and G-buffer view. |
| `particles` | Emitters, curves, attractors, force fields, collision, bounds | Campfire (fire + embers + smoke), anvil sparks, wind field with leaves, rain with ground-collision splashes, magic orb with an attractor, click-to-explode burst. |
| `animation` | `animated_mesh_component`, frame rate, loop/iterations, start/end events | A gallery of every character and enemy animation, keys to cycle actions and directions, an end event playing a sound. |
| `physics` | Dynamic/kinematic/static bodies, shapes, impulses, collision events | Push crates and barrels, a kinematic moving platform-style log bridge, bombs applying radial impulses, collision sounds. |
| `triggers` | `trigger_component`, `on_enter`/`on_exit`, events | Pressure plates opening doors, a chest room, pickups that update the HUD. |
| `audio` | Spatial sources, listener, music crossfade | River, waterfall and campfire loops panned by position; crossing zone triggers crossfades village → forest music. |
| `input` | Action maps, composites, gamepad, touch gestures, map switching | Live display of every action's value; pinch zooms and pan drags the camera; Tab switches to the menu map. |
| `navigation` | Nav grid bake, weighted A*, terrain costs, dynamic blockers | Bats and knights chasing the hero around walls; a road vs mud cost difference; doors that block and unblock. |
| `scripting` | Behaviours, generator coroutines, messages, save data | NPC patrols and a coroutine-driven dialog (walk, face, talk, wait for input); a save counter persisted across runs. |
| `prefabs` | Instantiation, overrides, nested prefabs | Spawner instantiating enemy and pickup prefabs; houses as nested prefabs (house > door + torch) with per-instance overrides. |
| `camera` | `camera_component` priority, size, tint, pixel snap | Follow camera, zoom levels, a second camera switched by priority, underwater and night tints. |
| `text_ui` | Fonts, size, wrapping, rotation, HUD | Dialog boxes, a 9-slice panel, pixel and vector fonts, rotating and wrapped text. |
| `video` | `video_component`, packed grid, audio track | The magic portal lit by a moving light, with its hum spatialized. |
| `adventure` | Everything together | A small overworld and one dungeon room: hero combat, enemies with navigation, pickups, HUD hearts, a lever puzzle, the golem boss, music changes, a victory screen. |

### 6.3 Authoring

`.scene` files are the source of truth and are edited in the editor (or over
MCP); the editor's write-back (3.4) keeps the source copy current. Their
first version is produced by bootstrap scripts in
`tools/demo_content/scenes/`, which build each scene through the Python
bindings (`genie.Session`, RMI only) and call `scene_manager.save`. Re-running
a bootstrap script overwrites editor changes to that scene; each script says
so in its header, and is not run by any build or test.

Rejected: keeping the bootstrap scripts as the source of truth. Scenes would
then be uneditable in the editor, defeating the point of showcasing it.

## 7. Testing

- **Options and project.** `app_options` precedence (CLI over project over
  config over default), each invalid value → exit code 2 with a message;
  `project::open` on good, missing-key, wrong-type and future-format
  manifests.
- **Engine prerequisites.** Each G-item adds tests in its subsystem's suite
  (tilemap set/get/fill/range errors, merged colliders, nav costs, y-sort
  depth mapping, layered config, copy toolchain, atlas padding/filter
  manifest).
- **Asset pack validation** (`tests/demo_content/`, GoogleTest, reads the
  committed files): every logical image has color, normal and depth of equal
  size; normals decode to unit length (±2/255) and are flat where alpha is
  0; depth within the 0.03 cap; animation frames contiguous from 01; every
  `.meta` bakes; every WAV parses with the documented rate/channels; music
  loops start and end within a click threshold.
- **Generator determinism.** `generate.py --check` (Python, run in CI when
  Pillow/numpy are present).
- **Demo scene smoke.** Parameterized over every scene: open the demo
  project headless, load the scene, run it in game mode for 120 frames with
  scripts, assert no error-level log entries and the scene's expected
  objects exist.
- **Screenshots.** On a backend with automation readback (sdl3_gl or
  sdl3_gpu with a software device; skipped otherwise): the lighting scene
  differs measurably between lights on/off and Forward vs Deferred agrees
  within tolerance on lit regions; the sprites scene samples nearest
  (texel edges are sharp at 4×); y-sort puts the hero in front of a tree
  when below it and behind when above.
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
- **wish changes (need approval, propose-then-approve per CLAUDE.md):**
  - W1: renderer window options (fullscreen, vsync) if wish's SDL window
    creation exposes no parameter for them (G11).
  - W2: choosing a session's sandbox root per server (G9) if `wish::context`
    has no hook for it today.
  - Neither is needed for anything else in this project; both are checked
    against the wish checkout before the steps that use them.
- **bison:** no changes expected.
- **Depends on this project:** the bindings' future `project` parameter,
  a tile-painting editor tool, an export/packaging project.

## 9. Constraints and invariants

- Render-mode parity: every G-item renders in Forward and Deferred, on all
  three backends, including `web_deferred`'s wire protocol (emissive and
  nearest-filter flags must travel with the draw data).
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
