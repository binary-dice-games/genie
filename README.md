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

## Status

Iteration 1 (rendering) is implemented: a scene graph (objects, layers,
components), an asset manager, a `Viewport` UI element, and a render
pipeline that draws textured quads via the active renderer. `genie::server`
extends its wish counterpart with genie's own session-scoped
services (`asset_manager`, `scene_manager`, `event_manager`, ...).

Iteration 2 adds **deferred rendering** for the SDL3 platform
(`--renderer sdl3_gpu`, `GENIE_ENABLE_SDL3_GPU`): `light_component`s and
per-material normal maps feed a G-buffer geometry pass + lighting pass --
genie's only pipeline today. See [spec/07_rendering/DESIGN.md](spec/07_rendering/DESIGN.md).

Iteration 3 builds a Unity/Godot-style **editor** (`src/editor/`): a
Hierarchy window to visualize a scene's layer/object tree, select nodes,
and create/remove objects, an Inspector window that shows every attached
component's fields (name/description/type/value, via reflection over
`bison::dynamic`'s class registry) and lets the user edit them or
attach/detach components, and a transform gizmo -- a Move/Rotate/Scale
toolbar plus a click-and-drag gizmo overlay drawn in the `Viewport` for the
selected object (or, with no tool selected, click-and-drag camera pan/zoom).
Clicking an object directly in the `Viewport` also selects it, with
alpha-aware picking -- a click on a textured object's transparent pixel
falls through, in depth order, to whatever solid pixel is actually behind
it -- all backed by an undo/redo command queue (`editor_manager`) and stable
per-object ids that survive reparenting.

Iteration 4 adds an **Asset window**: a Unity-Project-Window-style browser
for the session's asset files, shown as thumbnailed tiles, draggable onto a
compatible Inspector field (e.g. a material's texture) to set it -- built on
a new generic drag-and-drop primitive added to the `wish` UI framework.

Iteration 5 adds **text rendering**: a `font_asset` (a TTF/OTF file plus a
base pixel size) and a `text_component` (a box, a string, a tint, and a
font reference). Since iteration 36 text is geometry: drawn in the frame at
its object's sort position by genie's own glyph atlas (SDF or bitmap) --
see [spec/34_post_processing/DESIGN.md](spec/34_post_processing/DESIGN.md)
section 3.8.

Iteration 6 closes two of the editor's original non-goals: **reparenting
via drag-and-drop** in the Hierarchy window (drag a row onto another object
row to nest it, or onto a layer row to make it top-level) and
**multi-selection** (ctrl-click toggles, shift-click range-selects) --
backed by a new `reparent_object_command` and an `editor_manager` selection
that's now an ordered set, with every existing single-selection consumer
(Inspector, gizmo, viewport click-to-select) unchanged.

See [spec/09_editor/DESIGN.md](spec/09_editor/DESIGN.md) and
[spec/09_editor/PLAN.md](spec/09_editor/PLAN.md).

Iteration 7 adds an **audio subsystem** built on
[miniaudio](https://github.com/mackron/miniaudio) (vendored as
`extern/miniaudio`): an `audio_source` scene component (spatialized
playback positioned at its owning object), an
`audio_listener` component (the session's "ears"), and a
per-session `audio_manager` alongside `scene_manager`/
`asset_manager`/`event_manager` that mixes every `audio_source` relative to
the scene's `audio_listener` (distance attenuation, stereo panning) and
drives an independent music-playback path with crossfade control
(`play_music`/`crossfade_to`/`stop_music`). See
[spec/10_audio/DESIGN.md](spec/10_audio/DESIGN.md).

Iteration 8 adds **physics/collision** built on
[Box2D v3](https://box2d.org) (vendored as `extern/box2d`): a
`rigidbody_component` scene component (body type, box/circle shape,
material properties, velocity/impulse commands) and a
per-session `physics_manager` that steps each scene's own
Box2D world in fixed sub-steps, syncs body transforms back into
`pose_component`, and publishes `collision_begin`/`collision_end` events
through `event_manager` so collisions are a
script-visible feature, not just an internal solver detail. See
[spec/11_physics/DESIGN.md](spec/11_physics/DESIGN.md).

Iteration 9 adds `web_deferred_renderer` (removed again by
[spec 28](spec/28_unified_deferred_rendering/DESIGN.md); the browser build
now runs `sdl3_gl`): a WebGL2
multi-render-target backend bringing deferred rendering to the browser
(`--renderer web_deferred`, `GENIE_ENABLE_WEB_DEFERRED`), alongside the
existing SDL3 one (`sdl3_gpu_renderer`). genie now only targets renderers
it implements itself; wish's forward-only `sdl3_renderer`/`web_renderer`
are not a supported genie configuration. See
[spec/07_rendering/DESIGN.md](spec/07_rendering/DESIGN.md).

Iteration 10 adds an **input system** modeled on Unity's Input System
(`src/input/`): hand-authored JSON/YAML action-map assets bind device
controls (keyboard, mouse, gamepad, multitouch, accelerometer) to named,
typed actions -- `Button` (discrete press/release), `Axis1D`/`Axis2D`
(continuous, composite-capable, e.g. WASD driving a single 2D `Move`
action), or `Gesture` (tap/long_press/pan/swipe/pinch/rotate, recognized
from multitouch) -- each fanning out to one or more `event_manager`
channels. A per-session `input_manager` alongside
`scene_manager`/`asset_manager`/`event_manager`/`editor_manager`/
`audio_manager`/`physics_manager` loads any number of named action maps
and lets several stay enabled concurrently (e.g. a player map and a menu
map at once), resolving and dispatching every enabled map's actions once
per frame, before physics steps so a script reacting to input this frame
can still influence this frame's simulation. Keyboard/mouse/gamepad are
sampled via SDL3's polling APIs, as are touch/gesture/accelerometer. See
[spec/12_input/DESIGN.md](spec/12_input/DESIGN.md).

Iteration 11 adds a **material shader system**: a
`material_asset` can reference a `shader_asset` (pre-compiled SPIR-V for
`sdl3_gpu`) that customizes the
deferred geometry pass's fragment stage, with declared parameters/textures
bound to material fields via reflection -- two new bison attributes,
`ShaderParam`/`ShaderTexture`, mark which fields on a material instance are
shader inputs. A parameter can be author-set or auto-bound each frame
(`Time`/`CameraPosition`/`PrimaryLightPosition`/...); a texture is always
sampled after the material's fixed albedo/normal textures (so a backend
without material shaders, `sdl3_gl`, still draws every material's baseline
appearance correctly).
See [spec/03_assets/DESIGN.md](spec/03_assets/DESIGN.md) and
[spec/07_rendering/DESIGN.md](spec/07_rendering/DESIGN.md). Also closes a previously-open
editor gap: the Inspector now drills one level into a selected object's
referenced `material_asset`, making its fields -- including shader
parameters -- actually editable (see
[spec/09_editor/DESIGN.md](spec/09_editor/DESIGN.md)).

Iteration 12 adds a build-time **asset toolchain pipeline**
(see [spec/13_asset_toolchains/DESIGN.md](spec/13_asset_toolchains/DESIGN.md)): source content
lives under a new top-level `assets/` directory, each
asset carries a `.meta` JSON file naming which registered `toolchain`
bakes it, and the new `genie_asset_processor` CLI tool (`src/toolchains/`,
`tools/asset_processor/`) scans that tree, bakes anything stale -- judged
by a persisted timestamp/size signature over the `.meta` file and every
source it references -- via a thread pool, and writes the result into
`resources/`, unchanged from the engine's own point of view. CMake runs it
automatically on every build (the `genie` app depends on a
`genie_demo_assets` target); it's equally runnable by hand. The `"shader"`
toolchain replaces Iteration 11's manual `glslc` step.

Iteration 13 adds **texture atlases + draw-call batching**:
a new `"texture_atlas"` toolchain packs a directory of per-image
albedo/normal/depth PNGs into a handful of large pages plus a `.atlas` JSON
manifest, and `material_asset` now references one atlas image
(`"path/to.atlas#name"`) instead of three separate texture fields. The
Asset window expands an atlas into its per-image tiles, draggable onto the
Inspector's material Image field. The renderer merges consecutive quads
sharing GPU state (atlas page, pipeline, params) into one draw call. See [spec/13_asset_toolchains/DESIGN.md](spec/13_asset_toolchains/DESIGN.md) and
[spec/07_rendering/DESIGN.md](spec/07_rendering/DESIGN.md).

Iteration 14 adds a **render-mode debug view + viewport grid** to the
editor (see [spec/09_editor/DESIGN.md](spec/09_editor/DESIGN.md)): a dropdown
for Normal/Wireframe/Color/Normal Buffer (the last two visualizing a
G-buffer channel directly), a "Show Grid"
toggle, and grid/angle/scale snapping for the Move/Rotate/Scale gizmo while
holding Ctrl.

Iteration 15 lets the editor create, pick, and inspect **`genie::object`
subclasses** (see [spec/09_editor/DESIGN.md](spec/09_editor/DESIGN.md)): the Hierarchy window's "Create"
is now a category-grouped class picker (a new `MenuButton` wish widget),
and the Inspector shows the selected object's own concrete class plus its
full inherited field set, editable like any component's fields.

Iteration 16 adds **trigger volumes**: a
`trigger_component` -- a Box2D sensor shape, independent of
`rigidbody_component` (an object needs no rigidbody to have a trigger, and
may have both) -- that fires `on_enter`/`on_exit` directly on both the
trigger's object and the object entering/exiting it (bison method calling,
opt-in per object), and also publishes `trigger_enter`/`trigger_exit`
through `event_manager`, mirroring `rigidbody_component`'s own
`collision_begin`/`collision_end` events. See
[spec/11_physics/DESIGN.md](spec/11_physics/DESIGN.md).

Iteration 17 adds **animated mesh components**: an
`animated_mesh_component` selects one of a texture atlas's animations
(`enemy_attack_01`, `enemy_attack_02`, ... -- see
[spec/13_asset_toolchains/DESIGN.md](spec/13_asset_toolchains/DESIGN.md) for the naming
convention, picked from a dropdown in the Inspector) and plays it back at an authored
frame rate, looping or for a fixed number of iterations. A new
`animation_manager` (alongside `asset_manager`/`scene_manager`/.../
`physics_manager`) drives every scene's playback state and fires
`on_animation_start`/`on_animation_end` (bison method calling) plus
`animation_start`/`animation_end` (`event_manager`) as playback starts and
ends, mirroring `trigger_component`'s `on_enter`/`on_exit` notification
shape. See [spec/14_animation/DESIGN.md](spec/14_animation/DESIGN.md).

Iteration 18 adds **coroutines**: `genie::coroutine`
(`src/scripting/coroutine.hpp`), a C++20-coroutine-backed primitive for
writing multi-frame game logic -- move to a position, then play an
animation, then wait for a condition -- as one straight-line function
instead of a hand-rolled state machine, modeled on Unity's `IEnumerator`
coroutines. `co_await wait_seconds(...)`/`wait_frames(...)`/`wait_until(...)`
suspend until their condition is met; `co_await` on another
coroutine-returning call composes it directly. A new `coroutine_manager`
(alongside `asset_manager`/`scene_manager`/.../`animation_manager`)
resumes every running coroutine once per frame, cooperatively
on the render thread -- no OS thread or fiber involved. See
[spec/15_coroutines/DESIGN.md](spec/15_coroutines/DESIGN.md).

Iteration 19 adds **video playback**: a `video_component`
decodes a video file (via [FFmpeg](https://ffmpeg.org), `GENIE_ENABLE_VIDEO`)
frame-by-frame onto its owning object's mesh, with its audio track played
spatialized through `audio_manager` in sync with the decoded frames. Loops
or holds its last frame at end-of-stream; supports transparency and even a
normal/depth channel via a packed-grid video convention (no codec ships
those channels) -- a 1x2 grid for color+mask, or a 2x2 grid for
color+mask+normal+depth, matching `material_asset`'s own channel trio.
A new `video_manager` (alongside `asset_manager`/.../`animation_manager`)
owns each playing video's decode thread, mirroring `animation_manager`'s
"component holds no live state" pattern. Only renders on genie's own
`sdl3_gpu`/`sdl3_gl` backends (needs `deferred_capable_renderer`'s new
dynamic-texture primitive); requires FFmpeg dev packages at build time
(docs/building.md), gracefully absent otherwise. See
[spec/16_video/DESIGN.md](spec/16_video/DESIGN.md).

Iteration 20 adds a **navigation mesh**: `nav_manager`
bakes a cost-weighted grid per scene from `Static` `rigidbody_component`
geometry (plus `nav_terrain_component` cost zones for road/rough terrain),
and `find_path()` runs weighted A* over it between two arbitrary world
points. Supports both a Topdown (omnidirectional) and a Sideview
(ground/jump/fall-aware platformer) mode, and dynamic obstacles
(`nav_blocking_component`, e.g. doors/enemies) that mark/unmark cells
without a full rebake. Bake settings are scene fields (edited in the
Inspector); `NavMeshEditorWindow` bakes the grid and tests a path between two
objects dragged from the Hierarchy.
See [spec/17_navigation/DESIGN.md](spec/17_navigation/DESIGN.md).

Iteration 21 adds a **global read-only runtime configuration system**
(`src/config/`): `genie::config::load()` reads a JSON file (`--config`,
default `./genie.json`) once at startup into a process-wide `bison::dynamic`
tree; `genie::config::get_as<T>("video.width", 1280)` reads any dotted-path
parameter from anywhere in the engine, on any thread, with no locking --
the tree is never mutated after `load()` returns, and an unset or unknown
parameter simply yields the caller's default. See
[docs/examples.md](docs/examples.md#global-runtime-configuration).

Iteration 22 starts a **particle system** (`src/particle/`): a
`particle_manager` (alongside `asset_manager`/`scene_manager`/.../
`animation_manager`) spawns and simulates every `ParticleEmitterComponent`'s
live particle pool, with per-spawn randomness (a new `seeded_rng`,
`src/math/random.hpp`) over life/size/tint/speed/direction ranges, plus
tint/sprite-over-lifetime curves (a new `float_curve`/`color4_curve`,
`src/math/curve.hpp`) -- e.g. a particle can start as one atlas sprite and
fade/shift to a different tint or sprite by a given age -- plus point/line
`ParticleAttractorComponent`s and a `ParticleForceFieldComponent` (wind,
with optional per-tick turbulence) that pull, push, and blow every live
particle in the scene, world-space bounds (kill or clamp a particle that
leaves the play area), and optional Box2D collision (a new
`physics_manager::query_static_overlap()`) that bounces particles off
static/dynamic bodies in the scene. Particles render alpha-blended and
sorted (since iteration 34, as lit geometry at their emitter's sort
position). Curve
fields (`"frame_curve"`/`"tint_curve"`) are now drag-editable directly in
the Inspector via a new `CurveEditor` widget, instead of hand-edited as
comma-separated text -- the particle system's feature set is now complete.
See
[spec/19_particles/DESIGN.md](spec/19_particles/DESIGN.md).

Iteration 23 adds `sdl3_gl_renderer`: a desktop OpenGL 3.3 core sibling to
`sdl3_gpu_renderer` (`--renderer sdl3_gl`, `GENIE_ENABLE_SDL3_GL`), for
environments with a working OpenGL stack but no Vulkan driver (e.g. WSL
without a passthrough driver). Implements the same `deferred_capable_renderer`
interface against a plain `SDL_GL_CreateContext()` instead of `SDL_GPU`, with
hand-authored desktop GLSL (`src/render/gl_gbuffer_shaders.hpp`, no `glslc`
step) mirroring the existing SPIR-V/GLSL ES 300 shader pairs. See
[spec/07_rendering/DESIGN.md](spec/07_rendering/DESIGN.md).

Iteration 24 moves the `genie` app onto wish's client/server layout: a
`genie::server` (renderer + engine state, editor event pump) and a
`genie::client` over the in-memory transport. The
client links no engine code: it builds scenes and materials on
the server with RMI calls (`instantiate`/`set`/`call`, passing objects by
their RMI id) and uploads only binary content. The embedded C ABI and its
C++/Python bindings follow the same split, and `genie::standalone` is gone.
See [spec/05_server/DESIGN.md](spec/05_server/DESIGN.md).

Iteration 25 runs genie **in the browser as WebAssembly**: the whole app,
server and client, built with Emscripten (`cmake --preset wasm`), rendering
through a new GLES 3.0 / WebGL2 profile of `sdl3_gl_renderer`, with the
browser main thread driving wish's new externally paced render loop
(`wish::server::run_frame()`) and everything else on pthreads. See
[spec/20_webassembly/DESIGN.md](spec/20_webassembly/DESIGN.md) and
[docs/building.md](docs/building.md#webassembly-browser-build).

Iteration 26 gives the editor a **Godot/Unity-style workspace**: one
`EditorShell` docks the Hierarchy, Scene, Inspector, Assets, Navigation
and Log panels in a default layout under a menu bar (File/Edit/Create/View/Window)
and an icon toolbar, with app-wide shortcuts (Q/W/E/R, Ctrl+Z/Y, Ctrl+D,
Del, F, F2, Ctrl+S/O/N), a dark theme, a TreeNode scene tree with type icons
and context menus, a collapsible Inspector with X/Y and degree editors, a
folder-tree Assets browser, genie's own Material Symbols icon set, and
**play mode** (Play/Pause/Step; Stop restores the edit-time scene). The Log
panel shows the engine log (`src/logging/genie_log.hpp`: levels, components,
filters). See
[spec/21_editor_ux/DESIGN.md](spec/21_editor_ux/DESIGN.md).

Iteration 27 adds an **MCP server** (`--mcp_port`, `src/mcp/`): an AI agent
reads the editor's live state and edits it through undoable commands (one
tool call or `batch` = one undo step). See [docs/mcp.md](docs/mcp.md) and
[spec/22_mcp_server/DESIGN.md](spec/22_mcp_server/DESIGN.md).

Iteration 28 is an editor/camera pass: click-to-select works on text
objects and selected objects get an oriented outline; `text_component` gains
`font_size`, multi-line wrapping and rotation; the viewport zooms with the
mouse wheel; **Create** menus are driven by JSON templates
(`resources/editor/object_templates.json`, built-in fallback); Hierarchy rows
reorder by dragging onto a row's top/bottom edge; asset rebuilds run on a
worker thread with a progress bar; a new `camera_component` (priority, size,
background, gamma/exposure/filter) drives the **Game** panel and the
game-mode player (`GameShell`: only the in-game view). See
[spec/21_editor_ux/DESIGN.md](spec/21_editor_ux/DESIGN.md) section 15.

Hierarchy layer rows carry **visibility** and **lock** toggles: a locked
layer (`layer::"locked"`) and its objects cannot be edited -- the editor
refuses every command that would change them. See
[spec/09_editor/DESIGN.md](spec/09_editor/DESIGN.md) section 3.

Iteration 29 adds **game scripting**: Unity-style Python scripts, run by a
sandboxed [PocketPy](https://github.com/pocketpy/pocketpy) VM (vendored as
`extern/pocketpy`, works in the wasm build too). A `ScriptAsset` (`.py`) is
attached to an object through a multi-slot `ScriptComponent`; a per-session
`script_manager` calls its `Behaviour` callbacks (`on_start`, `on_tick`,
`on_enter`/`on_exit`, `on_collide`, `on_click`, ...), runs generator
coroutines, and gives it the `genie` API (spawn/destroy/load scenes,
messages, audio, input, save data). Engine objects reach scripts by bison
reflection (`Scriptable` attributes), with no per-class bindings. Scripts
cannot import modules, open files or reach the network outside the `genie`
API, and are stopped on runaway CPU or memory. See
[docs/scripting.md](docs/scripting.md) and
[spec/23_scripting/DESIGN.md](spec/23_scripting/DESIGN.md).

Iteration 30 adds **prefabs**: a saved object subtree (`.prefab`, JSON)
instantiated from the editor, scripts (`genie.scene.instantiate`), RMI and
MCP. Instances stay linked: prefab changes reach them except where they
override a value; overrides can be applied or reverted, prefabs nest, and a
prefab can be edited in isolation. See [docs/prefabs.md](docs/prefabs.md) and
[spec/24_prefabs/DESIGN.md](spec/24_prefabs/DESIGN.md).

Iteration 31 adds **camera parallax**: each layer has a `"camera_distance"`
(1 = the gameplay plane) and is drawn scaled by `1 / distance` around the
camera, so farther layers move less and look smaller, in the editor and in
game; `"screen_space"` layers ignore the camera. The editor grid, snapping,
gizmo, picking and pan/zoom follow the active layer (selected in the
Hierarchy). See [spec/25_camera_parallax/DESIGN.md](spec/25_camera_parallax/DESIGN.md).

Iteration 32 makes `genie` a **data-driven application** (Unity/Godot
style): it opens a *project* (`genie.project` + `assets/`) in editor or game
mode, with flags for scene, renderer, resolution and more, and no content
compiled in. The **demo project** (`projects/demo/`) ships an original
pixel-art asset pack (normal maps, audio, music, video) and a hub
of demo scenes, one per engine system. See [docs/examples.md](docs/examples.md),
[docs/demo_content.md](docs/demo_content.md) and
[spec/26_genie_app_and_demos/DESIGN.md](spec/26_genie_app_and_demos/DESIGN.md).

Iteration 33 adds **sprite sorting**: each layer has a `"sort_mode"`
(`Depth`, `Index`, `YSort`, `Axis`; an object sorts with its children), atlas
images carry a pivot (set in the atlas `.meta`) so standing sprites sort by
their feet. See
[spec/27_sprite_sorting/DESIGN.md](spec/27_sprite_sorting/DESIGN.md).

Iteration 34 **unifies rendering**: one deferred pipeline on the two SDL3
backends (`sdl3_gpu`, `sdl3_gl`; the browser build runs `sdl3_gl`), with no
Forward path, no `web_deferred` backend and no depth buffer. Draw order
(layer order, then each layer's sort mode) alone decides overlap; the
albedo + normal G-buffer is alpha-blended; particles are drawn and lit with
the sprites at their emitter's sort position (`"emissive"` for glowing
ones). See
[spec/28_unified_deferred_rendering/DESIGN.md](spec/28_unified_deferred_rendering/DESIGN.md).

Iteration 35 adds **tilemaps** (Tiled-style): a `.tileset` asset, generated
from a `.meta` and the image names of an atlas, groups tiles into terrains (random variants, automatic corner
transitions) and multi-tile stamps (a house sliced by the atlas toolchain),
with typed per-tile properties and `None`/`Full`/ramp collision; a
`TilemapComponent` draws orthogonal, isometric or hex maps, feeds physics
and navigation, and is painted in the editor's Scene view. See
[docs/tilemaps.md](docs/tilemaps.md) and
[spec/30_tilemaps/DESIGN.md](spec/30_tilemaps/DESIGN.md).

Iteration 37 adds **agent metadata**: what things *mean*, so an MCP agent picks
the right assets and leaves protected things alone. Assets get a `.info`
sidecar (description, tags, notes, per-part annotations; editing never rebakes),
objects get an **Agent Info** component (description, tags, role, notes, *Agent
Access: ReadOnly* freezes an object and its children against agents), and layers
and scenes get description/tags/notes. New MCP tools: `get_project_context`,
`get_info`, `set_info`, `search_metadata`, `list_tags`. See
[docs/agent_metadata.md](docs/agent_metadata.md) and
[spec/31_agent_metadata/DESIGN.md](spec/31_agent_metadata/DESIGN.md).

Iteration 36 adds **sketch layers**: named, hand-drawn overlays (rough
Excalidraw-style shapes, a palette of level-design SVG symbols, shapes painted
cell by cell, per-element name/role/tags/description, colors, onion-skin
fading of the inactive sketches) that an MCP agent can read, but never change,
together with a `get_selection` tool for what the user has selected. The editor
also gains Create > Layer, layer drag-reorder/rename/delete and an editable
scene root. See [docs/sketch.md](docs/sketch.md) and
[spec/32_sketch_layer/DESIGN.md](spec/32_sketch_layer/DESIGN.md).

Iteration 38 adds **2D shadows**: a light's `cast_shadows` makes every sprite
with `cast_shadows` throw its silhouette away from it, longer under a low light
(a Point light's pose depth, a Directional light's `elevation`) and shorter
under a high one; shadows fall on other sprites at their own height (up a wall,
across a character), opt out per sprite with `receive_shadows`, and are soft
(`shadow_softness`) or hard. The "Lighting Only" view shows them. See
[docs/shadows.md](docs/shadows.md) and
[spec/33_2d_shadows/DESIGN.md](spec/33_2d_shadows/DESIGN.md).

Design and plan documents live in [spec/](spec/INDEX.md), one folder per
project: [spec/01_core_architecture/DESIGN.md](spec/01_core_architecture/DESIGN.md)
for the overall architecture, then one folder per subsystem.

Iteration 35 adds an editor **History panel**: the undo/redo stack as one
newest-first list with descriptive labels (`Move "Player" to (120, 48)`),
the current state highlighted and redoable steps grayed. Click any row to go
to that state. Every Save / Save As / open is a highlighted save row you can
roll back to, and Collapse discards older steps. Dragging a value or typing
a name is one entry. MCP agents read and drive the same history
(`get_undo_history`, `jump_to_history`, `collapse_history`). See
[spec/29_undo_history/DESIGN.md](spec/29_undo_history/DESIGN.md).

Iteration 36 adds a camera **post-processing stack**: effects are
`.postfx` assets (GLSL passes compiled for both backends by the `postfx`
toolchain), owned by each project, edited by selecting the asset and
stacked in camera slots;
they see the lit scene, the G-buffer, optional motion/depth/mask inputs,
earlier frames and their own feedback. HDR, tone mapping, internal
resolution, text drawn in the frame and HUD layers drawn after
post-processing come with it; the demo project has a library of 35 effects
(`projects/demo/assets/postfx/`: bloom, depth of field, CRT, VHS, palettes,
transitions, ...). See [docs/post_processing.md](docs/post_processing.md)
and [spec/34_post_processing/DESIGN.md](spec/34_post_processing/DESIGN.md).

Iteration 39 adds **background scene loading**: only one scene is active, and
`load_async` prepares another on worker threads with progress events and an
optional loading screen. See [docs/loading.md](docs/loading.md) and
[spec/35_async_loading/DESIGN.md](spec/35_async_loading/DESIGN.md).

Iteration 40 adds **asset packages**: `<name>.package.meta` declares a
package per folder, scenes link the packages they use, and **Build**
(editor, `--build`, MCP) incrementally packs `resources/` into `.package`
zips plus a player project that mounts them, reference counted, as scenes
load. See [docs/packages.md](docs/packages.md) and
[spec/36_asset_packages/DESIGN.md](spec/36_asset_packages/DESIGN.md).

**Property animation** (`AnimationComponent`) plays named animations that
key any animatable component field, or visibility, over an object's subtree,
with cross-fades; the editor records and retimes them on a timeline and
poses skeletons with a bone tool. See [docs/animation.md](docs/animation.md).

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
```

See [docs/examples.md](docs/examples.md) for every flag and exit code.

## Core Concepts

| Concept | Description |
|---------|-------------|
| **`genie::server`** | Extends `wish::server`: owns the renderer and each session's `genie::context`, special-cases the managers for RMI lookup, and pumps editor events. |
| **`genie::client`** | Extends `wish::client`: the application logic, linking no engine code. Builds scenes and materials on the server with RMI calls (`instantiate`/`set`/`call`, objects passed by id), uploads binary content, builds UI from templates and editor windows. |
| **`genie::context`** | The per-session game state: the scene graph plus one manager per gameplay subsystem. |
| **C ABI / bindings** | `genie_client_dll` (C++/Python bindings on top): each session is an in-process `genie::server` driven as an RMI client; every engine object is a handle to the live server object. |

See wish's own [README.md](extern/wish/README.md) for the underlying
object hierarchy, transports, and rendering model genie builds on.

## Further Documentation

| File | Contents |
|------|----------|
| [docs/building.md](docs/building.md) | Prerequisites, CMake options, platform notes. |
| [docs/examples.md](docs/examples.md) | Running the `genie` app. |
| [docs/scripting.md](docs/scripting.md) | Writing game scripts: callbacks, the `genie` API, the sandbox. |
| [docs/loading.md](docs/loading.md) | Background scene loading, loading screens, the active scene. |
| [docs/packages.md](docs/packages.md) | Asset packages: declarations, linking packages to scenes, building, the packaged player. |
| [docs/mcp.md](docs/mcp.md) | MCP server: let an AI agent inspect and edit the editor (undoable). |
| [docs/prefabs.md](docs/prefabs.md) | Prefabs: linked, overridable object templates (editor, scripts, RMI, MCP, file format). |
| [docs/agent_metadata.md](docs/agent_metadata.md) | Agent metadata: Agent Info component, `.info` sidecars, tags, search, protecting objects from agents. |
| [docs/sketch.md](docs/sketch.md) | Sketch layers: drawing tools, symbols, cells, several sketches, what the agent can read. |
| [docs/shadows.md](docs/shadows.md) | 2D shadows: lights and sprites that cast/receive, light height and shadow length, softness, limits, settings. |
| [docs/post_processing.md](docs/post_processing.md) | Camera post-processing: effect slots, the built-in library, writing effects, HUD layers. |
| [docs/animation.md](docs/animation.md) | Property animation: `.animation` assets, the Animation Component, playback and cross-fades. |
| [docs/networking.md](docs/networking.md) | Multiplayer: hosting and joining, client-server and P2P, NetworkComponent, scripts, the demo, the wire format. |
| [docs/performance.md](docs/performance.md) | The performance panel: opening it, reading timings and counters, advice, capturing a Perfetto trace. |
| [docs/tilemaps.md](docs/tilemaps.md) | Tilesets and tilemaps: terrains, transitions, stamps, collision, the tile tools, scripting. |
| [docs/bindings.md](docs/bindings.md) | C++ and Python language bindings for genie's C ABI. |
| [docs/demo_content.md](docs/demo_content.md) | The demo project's generated asset pack: conventions, regenerating, adding sprites. |
| [docs/known-issues.md](docs/known-issues.md) | Confirmed but unresolved bugs, with reproduction notes. |
| [spec/INDEX.md](spec/INDEX.md) | Index of project designs (`DESIGN.md`) and implementation plans (`PLAN.md`). |
