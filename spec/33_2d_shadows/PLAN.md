# 33_2d_shadows — implementation plan

> **Implementation status.** Steps 1-6 and 9 (tile casters) are implemented
> and tested; step 7 is
> partly done (docs, README, spec 07 note; editor overlays not done); step 8 is
> not done (demo scene, screenshot tests, measurements, `wasm`). Verified here
> with MSVC Debug builds and a real OpenGL context (`sdl3_gl`); `sdl3_gpu` and
> the `wasm` preset were not run. Deviations are tagged per step.

Implements [DESIGN.md](DESIGN.md): per-light shadow casting, per-sprite cast and
receive, height-aware projection (light depth/elevation sets shadow length),
shadows on other objects, soft shadows. Section references ("DESIGN 3.3")
point into that document.

**Ordering and dependencies.** Follow the steps in order. Steps 1-2 touch no
rendering. Step 3 changes both backends without changing any frame. Until step 5
nothing is drawn differently; a scene with no `"cast_shadows"` light behaves
exactly as before throughout (DESIGN 7). Every step keeps the native build and
the `wasm` preset building and all existing tests green, and lands on both
`sdl3_gpu` and `sdl3_gl`. Update this plan before diverging from it and tag each
step's result when done (`[done]`, `[done, deviated: ...]`).

## Step 1: fields and components

**Status: [done]**

**Goal:** the data model exists, saves, loads, clones and shows in the Inspector
(DESIGN 5.1, 5.2).

**Deliverables:**
- `light_component`: `"cast_shadows"`, `"shadow_range"`, `"shadow_max_length"`,
  `"shadow_strength"`, `"shadow_softness"` registered under category
  "Shadows" with `DisplayName`, `Description`, `Range` attributes, cached
  accessors; `light_component.hpp` doc comment updated.
- `mesh_component`: `"cast_shadows"`, `"receive_shadows"`, `"ground_orientation"`
  (`Enum` Upright/Flat), `"shadow_height"`, cached accessors, plus
  `shadow_card_height()` returning the resolved `H` (explicit, else
  `height * pivot().y`, 0 for `Flat`).
- Scripting exposure through the existing `Scriptable` reflection (no
  per-field code); `docs/mcp.md` needs nothing (reflection).

**Tests (`src/scene/tests`):** defaults, set/get, save/load round trip, clone,
`shadow_card_height()` for auto/explicit/Flat and for pivots at top, middle and
bottom; an old scene file without the fields loads with defaults.

## Step 2: projection math

**Status: [done]** `src/render/shadow_projection.hpp` (header-only), 13 tests.

**Goal:** all shadow geometry in one pure library (DESIGN 3.1, 3.2).

**Deliverables:** `src/render/shadow_projection.hpp/.cpp` (small static library
or part of `genie_render`'s CPU-only sources): light description (Point/
Directional), card description (base, axes, height), `project_to_ground()`,
`project_to_card_plane()`, `shadow_strips()` (strip count, per-strip corner
positions, per-strip alpha fade from `max_length`/`shadow_range`),
`light_facing_axis()` (stable at zero distance), `shadow_bounds()` for culling.
Doc comments carry the formulas.

**Tests (`src/render/tests/test_shadow_projection.cpp`):** the numeric
properties listed in DESIGN 8 "Pure math", plus an elevation-near-0 cap and a
`Lz <= H` clamp.

## Step 3: renderer primitives

**Status: [done, deviated: `gpu_pass_desc::slot` added so ping-pong passes of one shape get distinct targets; the GL backend binds samplers by the fixed names `uAlbedo`/`uNormal`/`uShadow` and finds a fragment uniform block named `LightingUniforms` or `ShaderUniforms`]** `sdl3_gpu` code written, not run.

**Goal:** the backends can express the shadow pass (DESIGN 5.3) with no frame
changing yet.

**Deliverables:**
- `gpu_pipeline_desc::blend_mode` (`None/Over/Max/Erase`) honored by
  `sdl3_gpu_renderer` (blend op `MAX`, factors for `Erase`) and
  `sdl3_gl_renderer` (`glBlendEquation`/`glBlendFunc`, both GL and GLES 3.0);
  `blend_enabled` kept as an alias for `Over`.
- Sub-resolution passes: `begin_gpu_pass` with a smaller width/height already
  works; verify clear-to-zero and sampling of a small target in a bigger pass
  on both backends.
- Lighting pipeline gains a third sampler slot; `render_viewport_deferred()`
  binds a cached 1x1 zero texture there (so output is unchanged).

**Tests:** extend `src/render/tests/test_sdl3_gl_renderer.cpp` (and the gpu
test where a device exists): `Max` keeps the larger value, `Erase` multiplies
by `1 - alpha`, `Over` is unchanged; screenshot parity of
`tests/test_demo_lighting.cpp` unchanged.

## Step 4: shadow light selection and draw-list records

**Status: [done, deviated: `render.shadow_quality`/`shadow_scale`/`shadow_max_casters` are read from `genie::config` each frame; no separate `shadow_collect` file (the code is in `render_viewport_deferred()` and `shadow_pass.cpp`); no test for quality `off` through config]**

**Goal:** the CPU side decides what is drawn (DESIGN 3.3, 3.4, 7).

**Deliverables (`src/imgui/genie_ui_renderer.cpp`, a new `shadow_collect`
translation unit if the file grows):**
- Light collection assigns `shadow_channel`/`shadow_strength` (ranking, cap of
  4, one Log warning) and writes them into `gpu_light_uniform` `pos.w`/`dir.w`
  (lighting shader and its GL copy read them; with channel -1 they do
  nothing).
- While building the draw list, keep one record per geometry quad: cell, owner
  object, vertices, albedo texture, class (`Upright`/`Flat`/particle/tilemap)
  and the resolved caster silhouette image.
- Per light, per layer: collect candidate casters by quad-tree query with
  `shadow_bounds()`, nearest-first cap `render.shadow_max_casters`.
- Config keys `render.shadow_quality`, `render.shadow_scale`,
  `render.shadow_max_casters` with defaults (`genie::config`).

**Tests (recording renderer, `src/imgui/tests`):** selection order and cap,
channel uniform values, no records consumed when no shadow light, quality
`off`, candidate culling by range and by layer, determinism (same input, same
order).

## Step 5: hard shadows end to end

**Status: [done, deviated: shadow code is `src/imgui/shadow_pass.hpp/.cpp`; the pass is tested directly on a real GL context (`src/imgui/tests/test_shadow_pass_gl.cpp`) rather than with demo-scene screenshots]**

**Goal:** a light with `"cast_shadows"` darkens ground and receivers, hard
edged (DESIGN 3.3, 3.4).

**Deliverables:**
- Shaders `shadow_stamp` (ground variant and clipped receiver variant),
  `shadow_erase`, compiled by the existing `glslc` rule plus their
  `gl_gbuffer_shaders.hpp` ports (desktop GLSL 330 and the GLES 3.0 rewrite).
- The shadow pass: ground stamps for every shadow light, then the draw-order
  replay with erase and receive stamps; only cells overlapping a stamp are
  replayed.
- Lighting shader: sample the mask, apply `(1 - strength * mask[ch])` per
  shadow light inside the light loop; "Lighting" debug view needs no change.
- `viewport_debug_view::shadow_buffer` and its Transform Tools entry.

**Tests:** recording-renderer pass-shape assertions (half-size single-target
pass, blend-mode sequence, erase before receive for each upright cell);
screenshot tests on both backends for the DESIGN 8 cases that need no blur
(lit versus shadowed pixel, shorter under a higher light, wall versus floor,
`receive_shadows = false`, `cast_shadows = false`, Lighting view).

## Step 6: soft shadows

**Status: [done]**

**Goal:** penumbra (DESIGN 3.5).

**Deliverables:** `shadow_blur` shader pair, the two ping-pong half-res passes
with per-channel radius from `"shadow_softness"`, zoom and mask scale; skipped
when all radii are 0 or quality is `hard`/`off`; `render.shadow_quality`
`"hard"` forces softness 0.

**Tests:** recording renderer: blur passes only when needed; screenshot: the
soft edge ramp is monotonic and wider than the hard one, a hard light and a
soft light in one scene keep their own radii (channels do not bleed).

## Step 7: editor, MCP, docs

**Status: [partial]** Done: `docs/shadows.md`, README, spec 07 note, Inspector fields (reflection), `shadow_buffer` debug view. Not done: the Scene view overlays for a selected light's shadow range and a caster's card height.

**Goal:** authors can use and see it.

**Deliverables:**
- Editor: the Inspector shows the new fields under "Shadows" (automatic); the
  Scene view draws, for a selected shadow-casting light, its shadow range
  circle and a caster's card height line for a selected `cast_shadows`
  sprite (existing overlay mechanism, off in the Game panel).
- `docs/shadows.md`: authoring guide (enable on a light, enable on sprites,
  height and pivot, `Flat` surfaces, softness, ambient controls darkness,
  limits). `docs/mcp.md` mentions nothing new (reflection). Add the
  `docs/shadows.md` row to README's "Further Documentation" table and an
  iteration paragraph to README ("Status").
- Update [../07_rendering/DESIGN.md](../07_rendering/DESIGN.md): pass list,
  shaders, debug views, lighting-pass formula; and a "Superseded in part by
  33" note in section 7 of spec 28's invariants only where shadows add
  passes (the geometry pass invariants are unchanged).

**Tests:** editor overlay drawn only for the selection (unit test on the
overlay helper); documentation links resolve.

## Step 8: demo, performance, wasm

**Status: [not done]** No demo scene, no `tests/test_demo_shadows.cpp`, no frame-time measurements, `wasm` preset not built.

**Goal:** prove it on real content and measure (DESIGN 3.5, 6.3).

**Deliverables:**
- `projects/demo` scene `scenes/shadows.scene`: a low sun, a point light at two
  heights, a wall, trees, a character, a rug (`Flat`), baked by
  `tools/demo_content` like the other demo scenes.
- `tests/test_demo_shadows.cpp` (both backends) running the DESIGN 8 screenshot
  list on that scene.
- Measurements on the demo scene (frame time, draw calls, pass count) with
  shadows off, hard and soft, recorded in DESIGN section 3.5; adjust
  `kMaxShadowLights`, `shadow_scale` or `shadow_max_casters` defaults if the
  numbers demand it.
- Verify the `wasm` preset builds, runs the demo scene and that quality `hard`
  keeps an acceptable frame time.

**Tests:** the screenshot tests above; `test_demo_lighting.cpp` unchanged.

## Step 9: tile casters (per tilemap)

**Status: [done]** Verified on Linux: mock-renderer and real-GL tests, and the demo screenshot on `sdl3_gl` and `sdl3_gpu` (lavapipe); `wasm` not run.

**Goal:** wall tiles cast shadows and stand as walls (DESIGN 5.3, 6.6). The
setting is per tilemap, not per tile.

**Deliverables:**
- `tilemap_component`: `"cast_shadows"`, `"receive_shadows"`,
  `"ground_orientation"` (default `Flat`), `"shadow_height"` with cached
  accessors, under "Shadows".
- `shadow_pass`: `shadow_caster`/`shadow_receiver::part` (no self shadow per
  tile), `tile_shadow_part()`, `tile_card_world()`,
  `make_tile_shadow_caster()`, `make_tile_shadow_receiver()`,
  `shadow_receiver_matters()`.
- `render_viewport_deferred()`: tile casters from the reach query's chunk
  entries; tile receivers and the upright facing flag from
  `append_tile_quads()`; `sync_tilemap_geometry()` runs before both queries.
- `docs/shadows.md` "Tilemaps" section; spec 30 field table.
- Demo scene `scenes/tilemap_shadows.scene` (bootstrap
  `tools/demo_content/scenes/tilemap_shadows.py`, `walls.tileset`, a
  generated `stone-wall` tile, `scripts/demos/wall_shadows.py`), in the
  tilemap Tab tour after `tilemap_hex`; a screenshot test in
  `tests/test_demo_lighting.cpp` on both backends.

**Tests:** tilemap field defaults, accessors and clone; tile card geometry
(base, height, override, `Flat`/off, parts); mock-renderer frames: `Flat`
never casts, `Upright` adds the pass with ground, erase and tile-on-tile
receive stamps and the facing flag, one tile never shadows itself, an
`Upright` map that does not cast adds no pass. A frame with no `Upright`
casting tilemap is unchanged. Demo screenshot (`sdl3_gpu`, `sdl3_gl`): part
of the courtyard floor is in shadow whatever the sun's direction (with
`render.shadow_quality` off, none is).

## Completion Criteria

- A light with `"cast_shadows"` darkens the ground behind `"cast_shadows"`
  sprites; moving the light higher shortens the shadow, lowering it lengthens
  it; a Directional light's shadow length follows `"elevation"`.
- A shadow falls on a wall or character at the receiver's own height and
  never on the floor hidden behind it; `"receive_shadows"` off opts out.
- `"shadow_softness"` 0 gives a hard edge, above 0 a penumbra; the same
  scene runs with quality `off`, `hard` and `soft`.
- The "Lighting" debug view shows the shadows.
- Scenes without shadow lights render byte-identically to before, and all
  existing tests pass on `sdl3_gpu`, `sdl3_gl` and the `wasm` preset build.
- `DESIGN.md`, `docs/shadows.md`, README and `spec/INDEX.md` are current.
