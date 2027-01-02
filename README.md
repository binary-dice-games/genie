<img src="docs/images/genie_logo.png" alt="Genie" height="200"/>

# genie

A 2D game engine built on top of the [wish](https://github.com/binary-dice-games/wish)
remote UI framework. genie extends `wish::server` with game-specific
classes (scene graph, sprites, physics, ...) and reuses wish's
rendering/session infrastructure. Like any wish application, a genie
application is a `genie::server` (engine state + renderer) plus a
`genie::client` (application logic) talking over bison RMI -- the `genie`
app runs both in one process over the in-memory transport. See
[spec/01_core_architecture/DESIGN.md](spec/01_core_architecture/DESIGN.md#architectural-decisions).

## Features

**Scene and rendering.** Scenes hold layers of objects built from components.
One deferred pipeline on `sdl3_gpu` and `sdl3_gl`: normal-mapped lights, soft
2D shadows, [directional sprites](docs/perspective.md#directional-sprites)
(4, 8 or 16 sides, chosen by the view),
index/y/axis sprite sorting, camera parallax with haze, draw-call batching, text, sprite
shaders and video textures. Walls and props can block light ([occlusion](docs/occlusion.md));
[cull volumes](docs/cull_volumes.md) open a roof or show one room.
[Rendering](spec/07_rendering/DESIGN.md),
[sorting](spec/27_sprite_sorting/DESIGN.md), [shadows](docs/shadows.md)

**Post-processing.** A per-camera effect stack with HDR and tone mapping; the
demo project has a library of effects (bloom, depth of field, CRT, palettes,
transitions, ...). [Guide](docs/post_processing.md)

**Animation and particles.** Atlas sprite animation with per-frame named
pivots (script events) and colliders edited in the Inspector, keyframed property
animation with a timeline and bone tool, and lit particle systems.
[Animation](docs/animation.md),
[sprite sheet](docs/importing.md#sprite-sheets-png) and
[Aseprite import](docs/importing.md#aseprite-sprites-aseprite-ase),
[3D model import](docs/importing.md#3d-models-glb-gltf) (GLB rendered to sprites), [particles](docs/particles.md)

**Perspective and isometric views.** A fake ground perspective for top-down
games: flat objects lie in the ground, upright ones stand on it, tilemap floors
and walls still connect. The view turns in quarter turns, and tilemaps stand
walls along both grid axes. The camera's `Isometric` View Pitch shows any scene
or tilemap as 2:1 diamonds. [Guide](docs/perspective.md), designs:
[perspective](spec/49_fake_perspective/DESIGN.md),
[isometric](spec/61_isometric_view/DESIGN.md)

**Side view.** Every scene is one 3D grid and can be seen from the side;
for platformers physics and navigation run in the vertical plane and
perspective shows the blocks. The editor shows a scene in up to four dockable
views (top, side, isometric, 2D or 3D), and tiles can be painted in any.
Objects can snap to the scene grid, and a grid gizmo slices the scene by floor,
row or column. [Guide](docs/tilemaps.md#side-view-platformers),
[design](spec/55_side_view/DESIGN.md)

**Tilemaps.** Maps of square tiles with terrain transitions,
multi-tile stamps and per-tile collision, snapped to one scene grid (objects
sit at `(x, y, z)`); [tile sprites](docs/tilemaps.md#tile-sprites) are
upright tile art that moves freely and casts
[shadows](docs/shadows.md#tilemaps); maps add walls, raised floors and
[ramps](docs/tilemaps.md#walls-ramps-and-levels) that navigation paths and floor agents climb, each level its own physics world,
[blocks](docs/tilemaps.md#blocks) (stairs, columns, cones, ... in solid colors or painted with tiles),
[buildings](docs/tilemaps.md#buildings) (boxes of cells drawn pixel for pixel with isometric or top-down art, [design](spec/75_buildings/DESIGN.md)), and optional
[ambient occlusion](docs/tilemaps.md#ambient-occlusion) where floors and walls meet; paint a tileset's tile properties in the
Inspector ([editing](docs/tilemaps.md#editing-a-tileset)). [Guide](docs/tilemaps.md),
[Tiled import](docs/importing.md)

**Physics and navigation.** Box2D rigid bodies, collisions and triggers;
areas and paths made by dragging ([shapes](docs/shapes.md)): triggers, patrols, moving
platforms; weighted A* pathfinding (top-down or side-view) with dynamic obstacles,
async requests on a worker thread and hierarchical (HPA*) search for long paths.
[Physics](spec/11_physics/DESIGN.md),
[navigation](spec/17_navigation/DESIGN.md)

**Input and audio.** Action maps for keyboard, mouse, gamepad, touch and
gestures, [local players](docs/input.md#local-players) with a device each;
spatialized sound and music crossfades from WAV, MP3, FLAC or Ogg
Vorbis files. [Input](spec/12_input/DESIGN.md), [audio](spec/10_audio/DESIGN.md),
[sound formats](docs/importing.md#sounds-wav-mp3-flac-ogg)

**Scripting.** Sandboxed Python behaviours (PocketPy) with lifecycle, physics
and input callbacks, coroutines and Inspector parameters (captions, ranges,
dropdowns); C++ coroutines for engine-side logic.
[Guide](docs/scripting.md)

**Game UI and localization.** Menus, HUDs and dialogs from scene components:
anchored layout, buttons, sliders, dropdowns, text input, scroll views,
touch buttons and analog sticks, gamepad navigation, settings bindings, and
script handlers for widget events.
Text is translated live from `.lang` files; the demo's "Game UI" scene
shows a full localized menu and HUD. [UI](docs/game_ui.md),
[localization](docs/localization.md)

**Saving and loading.** Async save slots of scene subtrees, whole scenes and
a global object tree that survives level changes. [Guide](docs/persistence.md)

**Extensions.** A project's `src/` folder is compiled into genie, adding C++
components and game logic. [Guide](docs/extensions.md)

**Multiplayer.** Replicated objects, client-server or peer-to-peer, with
client-side prediction.
[Guide](docs/networking.md)

**Assets.** Sources in `assets/` are baked into `resources/` by toolchains
named in `.meta` files, which may also [import](docs/importing.md) art of
other tools first, again whenever it changes. Sources may be JSON; baked files are binary bison
objects ([format](spec/40_binary_baked_assets/DESIGN.md)): an old baked file
is rejected, and a rebake fixes it. Projects share assets through
[external folders](docs/examples.md#sharing-assets-between-projects) named in
`genie.project`.
Scenes load in the background, and content can ship as packages.
[Toolchains](spec/13_asset_toolchains/DESIGN.md),
[loading](docs/loading.md), [packages](docs/packages.md)

**Prefabs.** Linked, nestable object templates with per-instance overrides.
[Guide](docs/prefabs.md)

**Worlds.** Lay scenes out on one map, switch between them there, see the
neighbours around the open scene, and convert positions between them.
[Guide](docs/worlds.md)

**Editor.** A docked Unity/Godot-style workspace: layers, hierarchy, reflection-based
inspector, gizmos, assets with previews (fonts, text, sound, video, scenes,
worlds, localization strings), undo history, play mode, sketch layers for level
design and a performance panel. Drag an asset into the Scene view or the
Hierarchy to [create an object for it](docs/asset_templates.md).
[Editor](spec/09_editor/DESIGN.md), [UX](spec/21_editor_ux/DESIGN.md),
[sketches](docs/sketch.md), [performance](docs/performance.md)

**AI agents.** An in-process MCP server reads the editor and edits it through
undoable commands, guided by metadata on assets and objects. It can also play:
it sends mouse, keyboard and gamepad input, or input actions, to the game.
[MCP](docs/mcp.md), [metadata](docs/agent_metadata.md)

**Platforms.** A standalone application for Linux, Windows and the browser
(WebAssembly), not a library; layered runtime configuration, with
[settings per platform](docs/platforms.md) (phones, touch, weak devices) and
on-screen touch controls. A player-only
build (`GENIE_PLAYER_ONLY`, the browser's default) has game mode alone.
Tagged releases ship the engine for Linux and Windows, ready to make games
with. [Play the example games](https://binary-dice-games.github.io/genie/)
in the browser: GitHub Pages serves them from `main`.
[Releases](docs/releases.md), [building](docs/building.md),
[configuration](docs/examples.md#global-runtime-configuration)

## Quick Build

```sh
git submodule update --init --recursive
cmake -S . -B build
cmake --build build
```

See [docs/building.md](docs/building.md) for prerequisites and CMake options.

## Quick Start

The `genie` app is a `genie::server` and a `genie::client` in one
process, connected through bison's in-memory transport. With no arguments
it opens the demo project's hub in the editor:

```sh
./build/app/genie                                   # editor, projects/demo
./build/app/genie --mode=game                       # play the demo hub
./build/app/genie --mode=game --scene=scenes/lighting.scene --renderer=sdl3_gl
./build/app/genie --project=path/to/my_game         # any project
./build/app/genie --new_project=path/to/my_game     # create a project
```

No compiler needed: a [release](docs/releases.md) archive's `genie` does
the same.

See [docs/examples.md](docs/examples.md) for every flag and exit code.

## Core Concepts

| Concept | Description |
|---------|-------------|
| **`genie::server`** | Extends `wish::server`: owns the renderer and each session's `genie::context`, special-cases the managers for RMI lookup, and pumps editor events. |
| **`genie::client`** | Extends `wish::client`: the application logic, linking no engine code. Builds scenes and assets on the server with RMI calls (`instantiate`/`set`/`call`, objects passed by id), uploads binary content, builds UI from templates and editor windows. |
| **`genie::context`** | The per-session game state: the scene graph plus one manager per gameplay subsystem. |

See wish's own [README.md](extern/wish/README.md) for the underlying
object hierarchy, transports, and rendering model genie builds on.

## Further Documentation

| File | Contents |
|------|----------|
| [docs/building.md](docs/building.md) | Prerequisites, CMake options, platform notes. |
| [docs/examples.md](docs/examples.md) | Running the `genie` app. |
| [examples/README.md](examples/README.md) | Example games made with the editor and scripts alone, with their design documents and development notes. |
| [docs/platforms.md](docs/platforms.md) | Settings per platform and device, `video.fit`, touch controls, `genie.platform`, trying another platform. |
| [docs/releases.md](docs/releases.md) | Engine releases: the downloads, making a game with them, the browser player on GitHub Pages, cutting a release. |
| [docs/scripting.md](docs/scripting.md) | Writing game scripts: callbacks, the `genie` API, the sandbox. |
| [docs/cursors.md](docs/cursors.md) | Mouse cursors: still or animated images with a hotspot, drawn by the system or into the picture. |
| [docs/script_debugging.md](docs/script_debugging.md) | Debugging scripts from VS Code: breakpoints, watches, call stacks, stepping (`--script_debug_port`). |
| [docs/extensions.md](docs/extensions.md) | C++ project extensions: layout, hooks, options. |
| [docs/loading.md](docs/loading.md) | Background scene loading, loading screens, the active scene. |
| [docs/worlds.md](docs/worlds.md) | Worlds: laying scenes out on a map, previews, converting between scene and world coordinates. |
| [docs/persistence.md](docs/persistence.md) | Saving and loading game progress: slots, the global tree, `genie.Saved`, stashes, the file format. |
| [docs/packages.md](docs/packages.md) | Asset packages: declarations, linking packages to scenes, building, the packaged player. |
| [docs/mcp.md](docs/mcp.md) | MCP server: let an AI agent inspect and edit the editor (undoable). |
| [docs/asset_templates.md](docs/asset_templates.md) | Dropping assets into a scene: what each kind creates, per-project templates. |
| [docs/prefabs.md](docs/prefabs.md) | Prefabs: linked, overridable object templates (editor, scripts, RMI, MCP, file format). |
| [docs/agent_metadata.md](docs/agent_metadata.md) | Agent metadata: Agent Info component, `.info` sidecars, tags, search, protecting objects from agents. |
| [docs/sketch.md](docs/sketch.md) | Sketch layers: drawing tools, symbols, cells, several sketches, what the agent can read. |
| [docs/lights.md](docs/lights.md) | Lights: point/spot lights with inner and outer radius and angle, directional lights, the Scene view light gizmos. |
| [docs/shadows.md](docs/shadows.md) | 2D shadows: lights, sprites and tilemaps that cast/receive, light height and shadow length, softness, limits, settings. |
| [docs/occlusion.md](docs/occlusion.md) | Light occlusion: occluder components, tile occluders, light fields, soft edges, settings. |
| [docs/visibility.md](docs/visibility.md) | What the player can see: viewers, sight queries, hiding unseen objects, vision maps, fog of war. |
| [docs/shapes.md](docs/shapes.md) | Shapes: boxes, circles, polygons and splines dragged in the Scene view for triggers, nav zones and emitters; path followers; script methods. |
| [docs/particles.md](docs/particles.md) | Particles: emitter areas, live preview, bursts and one-shots, curves, wind and attractors. |
| [docs/cull_volumes.md](docs/cull_volumes.md) | Cull volumes: hiding a roof or all but one room while the player is inside, fades, what counts as inside. |
| [docs/post_processing.md](docs/post_processing.md) | Camera post-processing: effect slots, the built-in library, previews, writing effects, HUD layers. |
| [docs/animation.md](docs/animation.md) | Property animation: `.animation` assets, the Animation Component, playback and cross-fades; sprite pivots, pivot events and colliders. |
| [docs/networking.md](docs/networking.md) | Multiplayer: hosting and joining, client-server and P2P, NetworkComponent, scripts, the demo, the wire format. |
| [docs/performance.md](docs/performance.md) | The performance panel: opening it, reading timings and counters, advice, capturing a Perfetto trace. |
| [docs/texture_filtering.md](docs/texture_filtering.md) | Nearest, linear or antialiased pixel art per project, layer, component or atlas; mipmaps and atlas padding. |
| [docs/perspective.md](docs/perspective.md) | Ground perspective: the camera setting, Flat/Upright objects, tilemap floors and walls, limits. |
| [docs/tilemaps.md](docs/tilemaps.md) | Tilesets and tilemaps: terrains, transitions, stamps, blocks, buildings, collision, the tile tools, scripting. |
| [docs/input.md](docs/input.md) | Input maps, actions in scripts, local players with a device each |
| [docs/game_ui.md](docs/game_ui.md) | Game UI: canvases, layout, widgets, touch buttons and sticks, panels, widget events, settings bindings, the Rect tool. |
| [docs/localization.md](docs/localization.md) | Localization: `.lang` sources, `$$KEY` text, plurals, fonts, pseudo-localization, the string MCP tools. |
| [docs/importing.md](docs/importing.md) | Importing assets from other formats: sounds (WAV, MP3, FLAC, Ogg Vorbis), sprite sheets, Tiled `.tmx` maps (top-down and side view) and `.tsx` tilesets, Aseprite sprites and animations, GLB 3D models rendered to sprites and tilesets. |
| [docs/demo_content.md](docs/demo_content.md) | The demo project's generated asset pack: conventions, regenerating, adding sprites. |
| [docs/known-issues.md](docs/known-issues.md) | Confirmed but unresolved bugs, with reproduction notes. |
| [spec/INDEX.md](spec/INDEX.md) | Index of project designs (`DESIGN.md`) and implementation plans (`PLAN.md`). |
