# 34_post_processing — implementation plan

Implements [DESIGN.md](DESIGN.md). Steps run in order; each ends with its
tests green on both backends (`sdl3_gpu` on lavapipe, `sdl3_gl` on
llvmpipe, headless as in `tests/test_demo_lighting.cpp`). Update this plan
before diverging from it and tag each step with its result.

## Step 1 — Renderer: persistent targets, formats, sampler state

**Goal.** The backend primitives the chain needs (DESIGN section 5.5).

**Deliverables.**
- `gpu_pass_desc::target_id` (persistent, never shared with another id),
  `gpu_pass_desc::format` (`RGBA8`/`RGBA16F`), `release_gpu_targets(id)`,
  `supports_target_format()`, `gpu_pipeline_desc::target_format`.
- `gpu_shader_desc::samplers` (per-binding filter/wrap overrides).
- Both backends: target creation per format, pipeline target formats,
  repeat/clamp × linear/nearest samplers (SDL_GPU) / texture parameters at
  bind (GL), `read_gpu_target()` for `RGBA16F` (converted to RGBA8).

**Tests.** Backend tests: two ids with the same shape are distinct and keep
their contents across frames; `RGBA16F` target stores values > 1; a
`Repeat` sampler wraps.

**Status: done.** Also added `gpu_shader_desc::glsl_sampler_names`/
`glsl_uniform_block` (`sdl3_gl` binds samplers and the uniform block by
name) and the `force_rgba8_targets()` test hook. Shared checks in
`src/render/tests/persistent_target_tests.hpp` pass on lavapipe and llvmpipe.

## Step 2 — `post_effect_asset`, prelude, `postfx` toolchain

**Goal.** Effects as data, compiled for both backends (sections 3.1, 5.2-5.4).

**Deliverables.**
- `ShaderParamDesc` metadata fields (`display_name`, `description`,
  `min`/`max`, `kind`, `options`).
- `src/render/post_shader_prelude.*`: prelude generator for both dialects,
  `PP_PRELUDE_VERSION`, the `post_frame_uniforms` C++ mirror of the block.
- `src/assets/post_effect_asset.*`: `"PostEffectAsset"`, `"PostPassDesc"`,
  `"PostTextureDesc"`, manifest loading, validation, presets (`base`).
- `src/toolchains/postfx_toolchain.*`: wraps sources, `glslc` to SPIR-V,
  GLSL 330 text, `glslangValidator` validation, `#line`-correct errors,
  `.postfx.json` manifest; presets copied as manifests.

**Tests.** Prelude unit tests (both dialects validate with
`glslangValidator` for each input set); asset parsing/validation/preset
tests; toolchain bake of a fixture effect, author error line numbers.

**Status: done, with deviations (DESIGN updated):** the `distance` frame
input is named `depth` (GLSL ES 3.00 rejects a sampler named after the
built-in `distance()`); a pass's source is the `.meta` source whose role is
the pass name; a preset is a `"preset"`-role source baked by the same
toolchain; effects are referenced by their baked manifest path
(`postfx/crt.postfx.json`); `"PostPassDesc"::"inputs"` is a comma-joined
string (bison has no string-vector field); `toolchain_input` gained
`meta_path`.

## Step 3 — Camera slots, fields and methods

**Goal.** The public camera API (sections 3.2, 5.1).

**Deliverables.** `camera_component` fields `post_effects`, `hdr`,
`tonemapper`, `internal_resolution`, `upscale_filter`, `distance_range`;
the slot methods as bison methods; `reset_history()` (a generation counter).

**Tests.** Method behaviour and bounds, override set/clear, persistence
round trip through `scene::save()`/`load()`.

**Status: done** (`src/render/tests/test_post_chain.cpp`; persistence is
checked through `clone_ptr()`, the scene save path's deep copy).

## Step 4 — Chain planner

**Goal.** `plan_post_chain()` (section 4 step 1), pure and GPU-free.

**Deliverables.** `src/render/post_chain.*`: resolved slot list → ordered
passes, input bindings, sizes/formats, required inputs, history depth,
feedback, limits; effective parameter values (override > preset > base).

**Tests.** Stage partition, sizes with scale and internal resolution,
required inputs, invalid/unloaded slots skipped, limits, value precedence.

**Status: done** (`src/render/tests/test_post_chain.cpp`).

## Step 5 — Chain execution, resolve, history, feedback

**Goal.** The Game view runs the chain (section 4 steps 5-8 except overlay).

**Deliverables.** Per-(Viewport, camera) post state; scene pass (lit over
background); passes with uniform block and bindings; weight; resolve
(exposure, tonemappers, colour filter, gamma); history ring; feedback;
invalidation; `"post_processed"` event; composite and offscreen capture of
the chain output; the no-chain path unchanged; HDR lit target and
fallback; internal resolution with a present/upscale pass.

**Tests.** Both backends: `passthrough` equals no chain; invert; weight
0.5; history fixture equals the previous frame; feedback accumulates;
resolve tint matches the old composite tint; HDR fallback forced;
internal-resolution nearest upscale.

**Status: done** (`src/imgui/post_processing.*`, built-in passes
`src/imgui/shaders/post_{compose,resolve,present}.frag.glsl` + GL ports in
`src/render/post_builtin_shaders.hpp`; tests
`src/imgui/tests/test_post_processing_render.cpp`, 10 cases x 2 backends).
Notes: offscreen renders key their chain state by scene and size (the
transient node has no stable address); `sdl3_gpu_renderer::
create_gpu_pipeline()` now returns null on a failed compile; game time is
the same clock as real time until genie has a pausable game clock; the
resolve tints the background too (the old composite tint did not), as
DESIGN 6.8 intends.

## Step 6 — Light target and aux pass

**Goal.** Optional inputs `light`, `motion`, `distance`, `mask` (section 3.5).

**Deliverables.** Lighting pass second output when required; aux pass and
pipeline; previous-position cache; `"post_mask"` on `mesh_component` and
`particle_emitter_component`.

**Tests.** Mask and distance values read back through a fixture effect;
a moving sprite has non-zero velocity, a static one zero; inputs unused
cost no pass (pass count instrumentation).

**Status: done.** Light: the lighting shaders gained a second output
(`out_light`); a chain's lit target is a reserved persistent group (a
shape-keyed 2-target group would alias the G-buffer). Aux: quads record aux
vertices in runs parallel to the geometry runs while the walk sets a
per-cell context (layer views now/last frame, the object's motion, depth,
mask). Deviation: particles and tiles get camera motion only (no
per-particle velocity). Tests: 4 more real-backend cases x 2 backends and
`PostProcessingCostsPassesOnlyForWhatIsUsed` (mock pass counts).

## Step 7 — Text in the frame

**Goal.** Section 3.8.

**Deliverables.** `text_layout` (pure), `glyph_atlas` (SDF/Bitmap) per
renderer, `text.frag.glsl` + GL port, `kTextCell`, `text_component` fields,
`font_asset::"rendering"`, removal of `render_text_overlay()` and
`font_asset`'s `ImFont*`.

**Tests.** Layout unit tests; render tests: sprite covers a later-sorted
label and vice versa, unlit colour, HUD text inverted by an effect.

**Status: done** (`src/render/text_layout.*`, `src/imgui/shaders/text.frag.glsl`
+ GL port, `kTextCell = 0xFFFB`; tests `test_text_layout.cpp` and 5 more
real-backend cases). Deviations: shadows are a second set of glyph quads
(works for bitmap fonts too) instead of a second sample; in the aux pass a
glyph's coverage is its SDF alpha, so text masks are slightly fatter than
the glyphs; click-to-select already used the text box and is unchanged; the
font registry is per renderer and dropped with it (a new
`add_renderer_forget_hook()`). The old overlay tests were rewritten to
assert glyph quads.

## Step 8 — Layers drawn after post-processing

**Goal.** Section 3.9.

**Deliverables.** `layer::"after_post_processing"`; split of overlay
layers, their geometry/lighting passes, present pass; resolve-only chain
for tinted cameras; picking order; Inspector warning.

**Tests.** Invert leaves the overlay layer untouched; ignored on world
layers; history excludes it; screenshot includes it; tint does not reach it.

**Status: done**, except the Inspector warning, moved to step 10 (editor).
Overlay layers' quads go to their own runs during the one walk; their
G-buffer and lit target are reserved chain targets. Click-to-select keeps
layer order (the warning steers HUD layers to the top, where both orders
agree). Tests: 4 more real-backend cases x 2 backends.

## Step 9 — Built-in effect library

**Goal.** Section 9.

**Deliverables.** `resources/postfx/` sources and presets, baked at build
time into the engine's resources; `genie:` asset prefix resolution with
project override; `.info` sidecars.

**Tests.** Every built-in effect bakes; smoke test renders each on both
backends without errors and differing from its input.

> Later change: the built-in library and `genie:` paths were removed; effects
> are ordinary project assets (DESIGN section 9).

**Status: done.** 35 effects (`tilt_shift` is its own effect, not a
`depth_of_field` preset) and 8 presets in `resources/postfx`, baked by the
`genie_builtin_assets` target into `build/builtin_resources/postfx`;
`genie:` paths resolve through `src/assets/builtin_resources.*` (project
file at the same relative path wins; `$GENIE_BUILTIN_DIR` /
`set_builtin_resources_dir()` override the root). Palettes are tiny PNG
strips copied by the copy toolchain; everything else is procedural (no
bezel/noise/glyph textures). Deviation: no `.info` sidecars -- the metadata
manager only scans a project's `assets/`; descriptions live in each
manifest and step 10's MCP tools list them. `EveryBuiltinEffectRenders`
checks all 43 on both backends; the opt-in
`GalleryOfBuiltinEffectsOnTheDemo` (`GENIE_POST_SCREENSHOT_DIR`) renders
the lighting demo through each for review; defaults of crt (scanline
count), god_rays, lens_flare, underwater and toon_ink were tuned from it.

## Step 10 — Editor, MCP, scripting, docs

**Goal.** Section 5.6 and documentation.

**Deliverables.** Layer Inspector warning for an `"after_post_processing"`
layer with a post-processed layer above it (from step 8). Inspector slot
editor (groups, toggle, weight, reorder,
remove, add picker, parameter overrides), undoable commands; Scene-view
"Post FX" preview toggle; `post_slot` debug view; MCP `list_post_effects`/
`describe_post_effect`; `docs/post_processing.md`; README and spec updates
(07 composite and text sections, 03, 04, INDEX).

**Tests.** Editor command undo/redo; MCP tool output; script access to the
camera methods.

**Status: done, with gaps.** Inspector effect slots (drop/add, Library
combo, per-slot menu, typed parameter tables writing overrides marked `*`,
Clear Overrides) as undoable `set_field_command`s; layer warning; View >
Preview Post-Processing; "Solo Up To" as `editor_manager::post_solo_slot()`;
`.postfx.json` drag class in the Assets window; MCP `list_post_effects` /
`describe_post_effect`; scripts reach the camera methods by reflection;
`docs/post_processing.md`, README, docs/mcp.md, docs/building.md, spec 03,
04, 07 and 21 updated. Not done: `.postfx` thumbnails in the Assets window
and the Unity-style per-row override checkbox (an edit sets an override,
Clear Overrides removes them). Tests: `InspectorCameraEffectsTest` (4),
`McpPostfxTest` (2), `ScriptsDriveCameraEffectSlots`.

## Completion Criteria

**Status:** met except the two step-10 gaps above. The full suite passes on
both backends apart from four test executables that did not compile before
this project either (`test_agent_info`, `test_sketch_commands`,
`test_sketch_tool`, `test_sketch_panel`: glibc's `key_t` is ambiguous with
bison's).


All steps tagged; the full test suite passes on both backends; the demo
renders unchanged with no effects; every built-in effect renders; spec/07,
spec/03 and spec/04 describe the implemented behaviour; INDEX status
updated.
