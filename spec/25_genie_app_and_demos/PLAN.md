# 25_genie_app_and_demos — implementation plan

Implements [DESIGN.md](DESIGN.md). Follow the steps in order; each ends
green (build plus the named tests) before the next starts. Update this plan
before diverging from it, and tag each step with its result when done.
Steps that change an existing subsystem update that subsystem's `DESIGN.md`
in the same step (DESIGN section 4's "Owning design" column).

The order front-loads the risky parts: the lighting conventions the whole
asset pack depends on (step 1), then the engine gaps (steps 2-5), then the
app (steps 6-7), then content (steps 8-11), then scenes (steps 12-16), and
removes the old demo only once the new app covers everything it did
(step 17).

## Step 1. Conventions spike and pixel-art sampling (G1)

**Goal:** pin the normal/depth encoding the generators will use, and make
pixel art render sharp.

**Deliverables:**
- A throwaway generated test sprite (lit sphere from a height map, plus a
  16×16 checker) in a scratch atlas; screenshots under a point light placed
  left/right/above/below and at two depths, on sdl3_gl and web_deferred.
  The resulting axis and sign conventions and the depth direction written
  into DESIGN section 5.2 (replacing "verified, not assumed" with the
  result).
- Confirm `parse_atlas_image_name()` keeps `walk-down` as one animation
  token; if not, change DESIGN 5.1's naming rule before step 8.
- Atlas `.meta` `"filter"` and `"padding"` (edge extrusion), manifest
  `filter` key, per-page sampler selection in `sdl3_gpu`, `sdl3_gl` (both
  profiles) and `web_deferred` (wire flag).
- spec/13 and spec/07 updated.

**Tests:** toolchain: padding extrudes edge pixels, rects keep their size,
manifest records the filter; render: a 1-texel checker magnified 4× has no
intermediate colors with `nearest` (screenshot, skipped without readback).

## Step 2. Ambient light and emissive (G2, G5)

**Goal:** dark scenes with glowing objects and a readable HUD.

**Deliverables:** `"Ambient"` light type; `"emissive"` on `material_asset`
and `animated_mesh_component`; albedo alpha carries emissive in the
G-buffer; lighting pass and forward path mix it; `web_deferred` protocol
field; Inspector shows both. spec/04, 03, 07, 14 updated.

**Tests:** ambient-only scene lights a quad by `color*intensity`; two
ambients add; emissive 1 renders the albedo unchanged with no lights;
emissive 0 is unchanged from today (existing lighting tests stay green);
Forward and Deferred agree.

## Step 3. Mesh pivot, layer y-sort, camera pixel snap (G3, G4, G8)

**Goal:** standing sprites occlude correctly by their feet; texels stay
square.

**Deliverables:** `mesh_component."pivot"`; `layer."y_sort"`,
`"depth_range"`, `"y_range"`; derived base depth in both draw loops and in
picking; `camera_component."pixel_snap"`. spec/04, 07, 21 updated.

**Tests:** pivot `[0.5,1]` places the quad above the pose position and
rotates about the feet; y-sort maps `y_range` ends to `depth_range` ends and
clamps outside; an object lower on screen draws in front of one above it
regardless of insertion order; picking returns the front one; pixel snap
rounds position and zoom.

## Step 4. Copy toolchain and layered config (G6, G10)

**Deliverables:** `"copy"` toolchain registered in `toolchain_registry`;
`genie::config::load_layers()`, `load()` reimplemented on it. spec/13 and
spec/01 (config) updated.

**Tests:** copy is byte-identical and stale-checked like other toolchains;
layers override key by key, nested objects merge, arrays replace; missing
file layer is skipped as today.

## Step 5. Tilemaps (G7)

**Goal:** terrain as data, with collision and navigation.

**Deliverables:** `tileset_asset` (`.tileset`), `tilemap_component` with
fields and methods of DESIGN 4.1; visible-range draw into existing batches
in Forward and Deferred; animated tiles on `animation_manager`'s clock;
merged static colliders in `physics_manager`; nav blocking and costs in
`nav_manager`; class icon; registration. spec/04, 07, 11, 17 updated (DESIGN
4.1 moves into spec/04 and stays referenced from here).

**Tests:** set/get/fill and range errors; `tiles` length validation;
collider merge produces the minimal rectangle count for an L-shaped wall;
rebuild on tile change; nav path avoids solid tiles and prefers low-cost
tiles; draw count for a 64×48 map is one per atlas page; a tilemap saves
and loads through `scene::save`/`load`.

## Step 6. Project model and project-rooted sandbox (G9)

**Goal:** a server session works directly on a project's files.

**Deliverables:** `app/project.*` (`project::open`, DESIGN 3.1);
`genie::server::set_project()` rooting each session's `resource_dir` at
`resources_dir` and calling `set_assets_dir(assets_dir)`; scene and prefab
save write-back to the mapped source file. Check the wish checkout for a
sandbox-root hook first; if missing, stop and propose W2 to the user.
spec/05 updated.

**Tests:** manifest good/missing key/wrong type/future format/missing
startup scene; a session with a project loads a scene by its project path
with no upload; saving a scene that maps to `assets/scenes/x.scene` writes
both files; an unmapped save writes only `resources/`; a session without a
project keeps the per-session sandbox.

## Step 7. The application (options, client, main)

**Goal:** `genie --project <dir> --mode editor|game --scene ...` works;
the old demo still builds alongside.

**Deliverables:** `app/app_options.*` (every flag of DESIGN 3.2,
precedence, validation, exit codes); `app/app_client.*` (DESIGN 3.3 step 5,
`[genie] project ready` marker); `app/main.cpp` rewritten on both;
`--render_mode` applied to shell viewports; `--rebake`; `--exit_after_frames`
and `--screenshot`; `--list_scenes`, `--version`; `genie.app.quit()` script
API; window fullscreen/vsync (G11; propose W1 first if wish lacks the
hook). A minimal `projects/demo/` (manifest, one scene with a camera and a
text object) so the app has something to open. Wasm: preload the project at
`/project`. `demo_client` is no longer linked into `genie` but still
compiled for its tests. spec/20 updated.

**Tests:** option precedence and every invalid value; `app_client` against a
headless server builds the editor shell and the game shell for the minimal
project; e2e: `--mode game --exit_after_frames 30` exits 0, a missing scene
exits 3, an unknown renderer exits 4, a bad project exits 2.

## Step 8. Generator framework and palette

**Goal:** the pipeline from text definitions to committed color/normal/depth
PNGs.

**Deliverables:** `tools/demo_content/` with `generate.py`, `palette.json`,
the sprite-definition format (palette grid + region tags), height
primitives, Sobel normal and depth derivation using step 1's conventions,
`--check`, deterministic PNG writing; `docs/demo_content.md` (conventions,
how to add a sprite, how to regenerate) with its README row; the
asset-pack validation test target (`tests/demo_content/`).

**Tests:** `--check` passes twice in a row; validation test passes on a
first handful of sprites (one terrain tile, one prop, one character frame).

## Step 9. Art content

**Deliverables:** every atlas of DESIGN 5.4 with its `.meta` (`nearest`,
`padding: 2`), tilesets for terrain (with collision and nav costs, animated
water and lava), the pixel font. Reviewed by screenshot: a contact sheet
scene showing every image lit by one moving light.

**Tests:** asset-pack validation over everything; every atlas bakes; every
animation named by a prefab or scene resolves (checked again in step 16).

## Step 10. Audio and music

**Deliverables:** SFX, loops and music of DESIGN 5.5 as generated WAVs with
`"copy"` metas; the note-pattern scores under `tools/demo_content/audio/`.

**Tests:** validation test's audio checks (format, loop seam, size budget).

## Step 11. Video (optional when ffmpeg is absent)

**Deliverables:** the packed-grid portal clip and its hum track.

**Tests:** the clip opens with `video_asset`; skipped when
`GENIE_ENABLE_VIDEO` is off.

## Step 12. Demo project foundation and hub

**Deliverables:** `genie.project` (startup `scenes/hub.scene`), input maps
(player, menu), common scripts (`demo_base`, `player`, `follow_camera`),
shared prefabs (hero, enemies, pickups, torch, campfire, chest, door), the
`hub` scene with its menu listing all demos (entries for unbuilt scenes are
disabled), bootstrap script `tools/demo_content/scenes/hub.py`.

**Tests:** scene smoke test target, parameterized over the scene list,
running `hub`; selecting a menu entry by injected input loads that scene.

## Step 13. Rendering demos: sprites, lighting, camera, text_ui

**Deliverables:** the four scenes of DESIGN 6.2 with their scripts and
bootstrap scripts; the `demo_tint` shader moves here from the root assets.
`test_demo_lighting.cpp` is rewritten against the `lighting` scene.

**Tests:** smoke for each; screenshots: lights on/off differ, Forward and
Deferred agree on lit regions, y-sort hero-in-front/behind, nearest
sampling sharp.

## Step 14. Simulation demos: particles, animation, physics, triggers

**Deliverables:** the four scenes with scripts and bootstrap scripts.

**Tests:** smoke for each; particles: every emitter has live particles after
60 frames; physics: a pushed crate moves and a collision event fires;
triggers: entering a plate opens its door; animation: each listed animation
plays and fires its end event.

## Step 15. Systems demos: audio, input, navigation, scripting, prefabs, video

**Deliverables:** the six scenes with scripts and bootstrap scripts (video
gated on `GENIE_ENABLE_VIDEO`).

**Tests:** smoke for each; audio: crossing the zone trigger starts a
crossfade; input: an injected `Move` updates the display; navigation: a
chaser's path length decreases over time; scripting: the save counter
persists across two loads; prefabs: the spawner's instances are linked.

## Step 16. The adventure demo

**Deliverables:** the `adventure` scene (overworld + dungeon room + boss)
using the shared prefabs and scripts; music changes per area; victory
screen returning to the hub.

**Tests:** smoke; a scripted playthrough with injected input reaches the
boss room trigger; every animation, sound and prefab referenced by any demo
scene resolves.

## Step 17. Remove the old demo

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

## Completion Criteria

- `genie` with no arguments opens the demo project's hub in the editor;
  `--mode game` plays it; every flag of DESIGN 3.2 works and is tested.
- No content is compiled into the app; `app/demo_client.*` is gone.
- Every scene of DESIGN 6.2 loads from the hub, runs 120 frames with no
  error log in game mode, and passes its scene-specific test.
- The asset pack passes validation and `generate.py --check`; it is
  original, committed and within the size budget.
- G1-G11 are implemented under render-mode parity on all backends, and the
  owning subsystem designs and `spec/INDEX.md` describe them.
- README, `docs/examples.md`, `docs/demo_content.md` and `docs/building.md`
  describe the app and the demo project.
