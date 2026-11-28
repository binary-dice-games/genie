# 25_genie_app_and_demos — implementation plan

Implements [DESIGN.md](DESIGN.md). Follow the steps in order; each ends
green (build plus the named tests) before the next starts. Update this plan
before diverging from it, and tag each step with its result when done.
Steps that change an existing subsystem update that subsystem's `DESIGN.md`
in the same step (DESIGN section 4's "Owning design" column).

The order front-loads the risky parts: the lighting conventions the whole
asset pack depends on (step 1), then the engine gaps (steps 2-3), then the
app (steps 4-5), then content (steps 6-9), then scenes (steps 10-13), and
removes the old demo only once the new app covers everything it did
(step 14).

## Step 1. Conventions spike and pixel-art sampling (G1)

**Goal:** pin the normal/depth encoding the generators will use, and make
pixel art render sharp.

**Deliverables:**
- Throwaway generated test sprites in a scratch atlas: a lit sphere from a
  height map, a 32×32 checker, and a tree and a character with candidate
  depth ramps (DESIGN 5.2). Screenshots under a point light placed
  left/right/above/below and at two depths, and with the character at the
  front and back depth of the tree, on sdl3_gl and web_deferred. The
  resulting normal axis/sign convention, depth direction and standing-object
  depth ramp written into DESIGN section 5.2 (replacing "verified, not
  assumed" with the result).
- Confirm `parse_atlas_image_name()` keeps `walk-down` as one animation
  token; if not, change DESIGN 5.1's naming rule before step 8.
- Atlas `.meta` `"filter"` and `"padding"` (edge extrusion), manifest
  `filter` key, per-page sampler selection in `sdl3_gpu`, `sdl3_gl` (both
  profiles) and `web_deferred` (wire flag).
- spec/13 and spec/07 updated.

**Tests:** toolchain: padding extrudes edge pixels, rects keep their size,
manifest records the filter; render: a 1-texel checker magnified 4× has no
intermediate colors with `nearest` (screenshot, skipped without readback).

**Result:** done. Conventions recorded in DESIGN 5.2 from a throwaway spike
(Python `Session` on `sdl3_gpu` via lavapipe: lit dome, depth pair,
checker). `sdl3_gl` cannot open a context under SDL's offscreen driver in
this environment and `web_deferred` needs a browser, so the spike ran on
`sdl3_gpu` only; the other backends share the same shader math and are
covered by unit tests of their protocol/shader text. The checker rendered
at 7× with exactly two gray levels. The automated checker screenshot test
moves to step 11 with the other screenshot tests (it needs the
project-based app to load content). Padding defaults to 1, the border every
atlas already had. Tests: `genie_toolchains_tests` (filter/padding,
hyphenated animation token), `genie_assets_tests` (manifest filter),
`genie_ui_renderer_deferred_tests` (nearest registration, filter registry).

## Step 2. Ambient light, emissive, pixel snap (G2, G3, G5)

**Goal:** dark scenes with glowing objects and a readable HUD.

**Deliverables:** `"Ambient"` light type and directional `"elevation"`
(added: directional lights could not light flat surfaces); `"emissive"` on
`material_asset` (and `.material`/`.mat`) and `animated_mesh_component`;
the normal target's alpha carries `1 - emissive` (revised from "albedo
alpha", see DESIGN section 4); lighting pass mixes it; `web_deferred`
vertex field; Inspector shows the fields; `camera_component."pixel_snap"`.
spec/04, 03, 07, 13, 14, 21 updated.

**Tests:** ambient-only scene lights a quad by `color*intensity`; two
ambients add; emissive 1 renders the albedo unchanged with no lights;
emissive 0 is unchanged from today (existing lighting tests stay green);
Forward and Deferred agree; pixel snap rounds position and zoom.

**Result:** done, except "Forward and Deferred agree": the forward path
draws nothing on genie's real backends (DESIGN section 4), so there is
nothing to compare. Tests: `genie_ui_renderer_deferred_tests` (ambient type,
elevation packing, horizontal default, per-vertex emissive),
`genie_scene_tests` (`snap_to_pixels`), `genie_toolchains_tests` (material
emissive). The spike's checker material (`emissive: 1`) rendered at full
white under a dim light.

## Step 3. Copy toolchain and layered config (G4, G7)

**Deliverables:** `"copy"` toolchain registered in `toolchain_registry`;
`genie::config::load_layers()`, `load()` reimplemented on it. spec/13 and
spec/01 (config) updated.

**Tests:** copy is byte-identical and stale-checked like other toolchains;
layers override key by key, nested objects merge, arrays replace; missing
file layer is skipped as today.

**Result:** done. `genie_toolchains_tests` (copy), `genie_config_tests`
(layers). String arrays load from JSON as indexed dynamics, recognized by
their key 0 and replaced whole.

## Step 4. Project model and project-rooted sandbox (G6)

**Goal:** a server session works directly on a project's files.

**Deliverables:** `app/project.*` (`project::open`, DESIGN 3.1);
`genie::server::set_project()` rooting each session's `resource_dir` at
`resources_dir` and calling `set_assets_dir(assets_dir)`; scene and prefab
save write-back to the mapped source file. If wish has no sandbox-root hook,
use `wish::context::adopt_persistent_resource_dir()` (wish already has it,
so W2 is not needed). spec/05 updated.

**Result:** done. The model lives in `src/server/project.*` (in
`genie_core`) instead of `app/`, since `genie::server` takes one.
`genie_project_tests`: manifest parsing/validation, `list_scenes()`,
project-rooted session loading a scene with no upload, write-back of a saved
scene with its `"copy"` meta, rejected write-backs, resources kept after the
session ends.

**Tests:** manifest good/missing key/wrong type/future format/missing
startup scene; a session with a project loads a scene by its project path
with no upload; saving a scene that maps to `assets/scenes/x.scene` writes
both files; an unmapped save writes only `resources/`; a session without a
project keeps the per-session sandbox.

## Step 5. The application (options, client, main)

**Goal:** `genie --project <dir> --mode editor|game --scene ...` works;
the old demo still builds alongside.

**Deliverables:** `app/app_options.*` (every flag of DESIGN 3.2,
precedence, validation, exit codes); `app/app_client.*` (DESIGN 3.3 step 5,
`[genie] project ready` marker); `app/main.cpp` rewritten on both;
`--render_mode` applied to shell viewports; `--rebake`; `--exit_after_frames`
and `--screenshot`; `--list_scenes`, `--version`; `genie.app.quit()` script
API; window fullscreen/vsync (G8; W1 in wish if it lacks the hook, same
commit order as W2). A minimal `projects/demo/` (manifest, one scene with a camera and a
text object) so the app has something to open. Wasm: preload the project at
`/project`. `demo_client` is no longer linked into `genie` but still
compiled for its tests. spec/20 updated.

**Tests:** option precedence and every invalid value; `app_client` against a
headless server builds the editor shell and the game shell for the minimal
project; e2e: `--mode game --exit_after_frames 30` exits 0, a missing scene
exits 3, an unknown renderer exits 4, a bad project exits 2.

**Result:** done. `app/app_options.*` (flags, validation, the command line
as the top config layer), `app/app_client.*`, `app/main.cpp`; exit codes
0-4; `--version` is gflags' own; `--vsync` defaults off (some GL drivers
hang on swap interval 1). Revisions: rebaking runs `genie_asset_processor`
as a subprocess (in-process would link a second stb copy); W1 was not
needed (genie's renderers own their windows: `set_window_options()`);
input maps are `.json`/`.yaml` (the input manager's formats), not
`.inputmap`. Also needed and done: frame counter and `request_close()` on
`deferred_capable_renderer`, `genie.app.quit()` (ignored inside the
editor), `--log_level` echo threshold, `audio.mute`, a chrome-free
GameShell (no tab bar: whole zoom steps), EditorShell `"scene_path"`,
layer names persisted in scenes, `genie_resource_dir()` /
`Session.resource_dir` for the scene bootstrap scripts, and a fix for
`editor_manager::ui_attached_` being uninitialized. The minimal
`projects/demo` (manifest, fonts, a bootstrap-built `hub` scene) runs in
both modes. Tests: `test_app_options`, `test_app_client`,
`genie_app_*` ctest cases running the real binary (exit codes, list,
30-frame game run), `GenieLogLevelTest`, `SceneSerializationLayerNames`,
`ScriptManagerTest.AppQuitCallsTheQuitService`, `genie_project_tests`.
`demo_client` is still built for its old tests (removed in step 14).

## Step 6. Generator framework and palette

**Goal:** the pipeline from text definitions to committed color/normal/depth
PNGs.

**Deliverables:** `tools/demo_content/` with `generate.py`, `palette.json`,
the sprite-definition format (layered palette-indexed grids with region
tags, frame deltas for animation so 64×64 multi-frame sheets stay
reviewable), height primitives, chunk composition from the tile sheet,
Sobel normal and depth derivation using step 1's conventions,
`--check`, deterministic PNG writing; `docs/demo_content.md` (conventions,
how to add a sprite, how to regenerate) with its README row; the
asset-pack validation test target (`tests/demo_content/`).

**Tests:** `--check` passes twice in a row; validation test passes on a
first handful of sprites (one terrain tile, one prop, one character frame).

**Result:** done, revised: sprite definitions are Python drawing code over
`pixelkit.Canvas` (shapes with analytic heights, palette ramps, selective
outlines), not palette-index text grids, which do not scale to 64 px
multi-frame sheets. `generate.py` (`--only`, `--atlas`, `--check`),
`contact_sheet.py`, `palette.json`, `docs/demo_content.md`,
`tests/demo_content/` (`test_demo_content`, plus the optional
`demo_content_generators_are_deterministic` ctest case, skipped without
the Python modules). `--check` reports 0 differing files.

## Step 7. Art content

**Deliverables:** every atlas of DESIGN 5.4 with its `.meta` (`nearest`,
`padding: 2`), including the terrain tile sheet and the composed ground
chunks (animated water and lava), and the pixel font. Delivered in three
reviewable batches: terrain and environment; characters and enemies; fx,
items and UI. Reviewed by screenshot: a contact sheet
scene showing every image lit by one moving light.

**Tests:** asset-pack validation over everything; every atlas bakes; every
animation named by a prefab or scene resolves (checked again in step 13).

**Result:** done. Seven atlases (~2,500 source PNGs incl. channels,
~12 MB): terrain (11 tile materials, 42 edge transitions, 5 ground chunks,
8-frame water/lava tiles and 128 px pools), environment (trees, bush, rocks,
flowers, fence, sign, house, well, statue, pillar, chest/door/plate/lever
animations, crystal, brazier, torch, campfire, flame/bonfire), characters
(hero: idle/walk/run/attack/cast/hurt x 4 directions + death; villager,
merchant, sage: idle/walk x 4 + talk), enemies (moss slime, cave bat,
spitter plant, fire wisp, bone knight on the humanoid rig, 128 px stone
golem), fx, items, ui; the GenieSpritePx font (original glyphs). Reviewed
with contact sheets; every atlas bakes.

## Step 8. Audio and music

**Deliverables:** SFX, loops and music of DESIGN 5.5 as generated WAVs with
`"copy"` metas; the note-pattern scores under `tools/demo_content/audio/`.

**Tests:** validation test's audio checks (format, loop seam, size budget).

**Result:** done. 25 SFX, 6 ambient loops (8 s), 6 music tracks
(title, village, overworld, dungeon, boss loops of 17-40 s; victory sting),
~15 MB, with `"copy"` metas. `test_demo_content` checks formats, levels and
loop seams.

## Step 9. Video (optional when ffmpeg is absent)

**Deliverables:** the packed-grid portal clip and its hum track.

**Tests:** the clip opens with `video_asset`; skipped when
`GENIE_ENABLE_VIDEO` is off.

**Result:** done. `assets/video/portal.mp4` (512x512 Grid2x2, 96 frames,
AAC hum), 408 KiB.

## Step 10. Demo project foundation and hub

**Deliverables:** `genie.project` (startup `scenes/hub.scene`), input maps
(player, menu), common scripts (`demo_base`, `demo_mover`,
`follow_camera`), shared visual prefabs (hero, enemies, pickups, torch,
campfire, chest, door, house), the
`hub` scene with its menu listing all demos (entries for unbuilt scenes are
disabled), bootstrap script `tools/demo_content/scenes/hub.py`.

**Tests:** scene smoke test target, parameterized over the scene list,
running `hub`; selecting a menu entry by injected input loads that scene.

**Result:** done, revised. Common scripts are `scripts/common/{demo,mover,
follow,menu,menu_item,music}.py`; shared prefabs are `coin`, `slime`,
`torch`, `house` (the others are built per scene by the bootstrap helpers,
which proved simpler than prefab variants). Bootstrap scripts share
`tools/demo_content/scenes/genie_scene.py` (`SceneBuilder`: objects,
sprites, animations, lights, text, scripts; it writes `.material` files on
demand) and `build_all.py`/`run_scene.sh`. Every hub entry is enabled.
Tests: `demo_scene_<name>` (15 ctest cases, 120 frames, no error log);
`bindings/python/tests/test_demo_hub.py` (opt-in) clicks the "Lighting"
entry and checks that the lighting scene's script runs.

## Step 11. Rendering demos: sprites, lighting, camera, text_ui

**Deliverables:** the four scenes of DESIGN 6.2 with their scripts and
bootstrap scripts; the `demo_tint` shader moves here from the root assets.
`test_demo_lighting.cpp` is rewritten against the `lighting` scene.

**Tests:** smoke for each; screenshots: lights on/off differ, Forward and
Deferred agree on lit regions, the hero is drawn over or under the tree
canopy according to its depth, nearest sampling sharp.

**Result:** done, revised. `demo_tint` lives in `projects/demo/assets/
shaders/` and tints the lighting scene's statue; the root copy goes in step
14. `test_demo_lighting.cpp` runs the `genie` app on `lighting` and
`sprites` on sdl3_gpu and sdl3_gl: torch-lit ground vs dark corner,
emissive crystals bright at night, nearest sampling on whole 2x2 blocks.
Not done: the Forward/Deferred comparison (the forward path draws nothing on
the native backends, see step 2) and the canopy depth-occlusion screenshot.
The lighting scene's "G-buffer view" became light-group toggles. Writing it
fixed sdl3_gpu reading every light as Point (SPIR-V light struct layout).

## Step 12. Simulation demos: particles, animation, physics, triggers

**Deliverables:** the four scenes with scripts and bootstrap scripts.

**Tests:** smoke for each; particles: every emitter has live particles after
60 frames; physics: a pushed crate moves and a collision event fires;
triggers: entering a plate opens its door; animation: each listed animation
plays and fires its end event.

**Result:** done; tests are the smoke tests only. The behaviour checks
(live particles, pushed crate, plate opens door, animation end events)
need keyboard input, and native automation injects into ImGui, not SDL's
keyboard state; they stay manual (per-scene instructions on screen).

## Step 13. Systems demos: audio, input, navigation, scripting, prefabs, video

**Deliverables:** the six scenes with scripts and bootstrap scripts (video
gated on `GENIE_ENABLE_VIDEO`).

**Tests:** smoke for each; audio: crossing the zone trigger starts a
crossfade; input: an injected `Move` updates the display; navigation: an
agent sent to a clicked point reaches it around a wall; scripting: the save counter
persists across two loads; prefabs: the spawner's instances are linked;
every animation, sound and prefab referenced by any demo scene resolves.

**Result:** done; smoke tests as in step 12, for the same reason. The
navigation bake is now `Scriptable` so `nav_agents.py` bakes at start. The
"every reference resolves" check has no separate test: the smoke tests
only catch references whose failure logs an error.

## Step 14. Remove the old demo

**Deliverables:** delete `app/demo_client.*` and `genie_demo_client`;
remove the old root `assets/` demo content (fonts moved, placeholders and
scripts deleted) and its `resources/` outputs; move `--game` to a
deprecated alias with a warning; migrate `tests/test_genie_app.cpp` to
`app_client` on the demo project and the wasm smoke test to the new
marker; update CLAUDE.md's automation section, README (status, quick start,
logo path), `docs/examples.md` (flags table, modes, project layout),
`docs/building.md`, and every spec that names `demo_client`
(spec/05, 09, 13, 20, 21, 23 and spec/01's core abstractions).

**Tests:** full test suite; `grep -r demo_client` finds only history in
spec plans; the wasm smoke test passes.

**Result:** done, revised. `app/demo_client.*`, `genie_demo_client`, the
root `assets/` tree and the `genie_assets` target are gone (the Genie logo
moved to `docs/images/genie_logo.png` for the README). `tests/test_genie_app.cpp`
was dropped rather than migrated: `tests/test_app_client.cpp` covers the
same editor/game wiring on a project. The wasm smoke test already waited
for the "project ready" marker (step 5); `tests/web/web_deferred_lighting.test.mjs`
now checks the lighting scene in game mode. `--game` prints a deprecation
warning. Full ctest suite passes; `demo_client` is named only in this
project's documents.

## Completion Criteria

- `genie` with no arguments opens the demo project's hub in the editor;
  `--mode game` plays it; every flag of DESIGN 3.2 works and is tested.
- No content is compiled into the app; `app/demo_client.*` is gone.
- Every scene of DESIGN 6.2 loads from the hub, runs 120 frames with no
  error log in game mode, and passes its scene-specific test.
- The asset pack passes validation and `generate.py --check`; it is
  original, committed and within the size budget.
- G1-G8 are implemented under render-mode parity on all backends, and the
  owning subsystem designs and `spec/INDEX.md` describe them.
- README, `docs/examples.md`, `docs/demo_content.md` and `docs/building.md`
  describe the app and the demo project.
