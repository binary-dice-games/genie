# 62_shader_thumbnails -- implementation plan

Implements [DESIGN.md](DESIGN.md). Section numbers below refer to it.

**Ordering.** Follow the steps in order. Steps 1-3 give `sdl3_gl` its sprite
shaders and stand on their own; steps 4-7 add the thumbnails, step 8 the live
preview in the Inspector, step 9 the demo content. Each step keeps
the native build and existing tests green. Update this plan before diverging
from it and tag each step's result when done.

## Step 1: sprite shader prelude and baking

**Status: done.** As planned; the function is `sprite_shader::build_shader()` and the
version `sprite_shader::kPreludeVersion`. The hand-made thumbnail test is in
`test_thumbnail.cpp`.

**Goal:** a sprite shader body bakes to SPIR-V and GLSL (3.1, 3.2).

**Deliverables:**
- `src/render/sprite_shader_prelude.hpp/.cpp`: `build_shader()`, name
  validation, `kPreludeVersion`; general helpers shared with the post
  prelude (whose output text must not change).
- `src/toolchains/shader_compile.hpp/.cpp`: command capture, `glslc`, and GLSL
  3.30 / ES 3.00 validation, moved out of `postfx_toolchain.cpp`.
- `shader_toolchain`: prelude-style and old sources, `.frag.glsl`,
  `output_version()` 2. Manifest first in `outputs`, here and in
  `postfx_toolchain` (7).
- `baked::shader_data`: `fragment_glsl`, `prelude_version`, format version 2.

**Tests:** new `test_sprite_shader_prelude.cpp`; `test_shader_toolchain.cpp`
(both forms, errors with author lines, reserved names, no parameters);
`test_baked_types.cpp` round trip; `test_postfx_toolchain.cpp` and
`test_asset_processor.cpp`: a hand-made thumbnail lands beside the manifest.

## Step 2: sprite shaders on `sdl3_gl`

**Status: done.** The guard is `src/imgui/pipeline_guard.hpp`. `uses_glsl()` on the
renderer tells which form of a shader it needs. A broken shader is tested on
`sdl3_gl` only: invalid SPIR-V is undefined behaviour for a Vulkan driver.

**Goal:** a shader sprite looks the same on both backends (3.3).

**Deliverables:**
- `shader_asset::fragment_glsl()`, prelude version check.
- `try_create_pipeline()` and its failure set move to a shared header;
  `surface_geometry_pipeline_desc()` sets the GL fields; fallback to the
  built-in pipeline with its own textures and no uniforms.
- The two-target mask applies to old sources only.

**Tests:** new `src/imgui/tests/test_sprite_shader_render.cpp`, run on both
backends: the *Sprite shader pixels* group of section 11. Update the
`MeshWithCustomShader*` tests.

## Step 3: demo shader and documentation of the new form

**Status: done**, except that the GLES profile was not verified (no Emscripten here).
The two texts of every test shader are validated as GLSL 3.30 and ES 3.00.

**Goal:** the reference shader uses the prelude.

**Deliverables:**
- `demo_tint.frag.glsl` rewritten; output on `sdl3_gpu` unchanged except for
  upright lighting.
- `docs/examples.md` "Authoring a sprite shader" (its hand-written JSON manifest
  is out of date as well); specs 03, 07 (both "no custom-shader support"
  passages), 13, 20, 28 section 3.7, and 34 section 11 item 4.
- The GLES profile built and the lighting scene viewed there, if Emscripten is
  available; otherwise record it as not verified.

**Tests:** `tests/test_demo_lighting.cpp`: the statue is tinted on both
backends.

## Step 4: repeatable offscreen renders

**Status: done.** `offscreen_view` also has `state_key`; `output` is `output_id`.
Offscreen renders no longer dispatch scene events or follow the "solo" slot.

**Goal:** an offscreen render can be repeated exactly and says what ran (5.1).

**Deliverables:** `fixed_inputs`, `readback`, `report`, `output` and `slot` in
`offscreen_view`;
shader frame number apart from `frame_index` in `post_frame_inputs`; pass-through
count in `post_frame_result`; `release_post_state()`.

**Tests:** `test_post_processing_render.cpp`: a feedback effect using time and
seed gives identical bytes twice; another viewport's chain running in between
does not reset it; a broken effect is reported; an `output` texture keeps its
picture after another view of the same size was drawn. Existing offscreen tests pass
unchanged.

## Step 5: preview scene

**Status: done.** The per-input tests are in `src/imgui/tests/test_asset_preview.cpp`,
with those of steps 7-9: they share the fixture that runs both backends.

**Goal:** a scene that feeds every frame input (4).

**Deliverables:**
- `resources/embedded/preview/` albedo and normal pages, with the script that
  draws them under `tools/`; embedded through `cmake/bundle2header.cmake`;
  installed to `genie/preview_v<N>/` with an atlas manifest.
- `src/editor/asset_preview_scene.hpp/.cpp`: build under a given scene name
  (thumbnails and the live preview each have one), set effect or shader, set frame
  pose, set looping pose.

**Tests:** end pose. On both
backends, one test effect per input copies it to the output, and the picture has
the expected variety: three depths, three masks, non-flat normals, velocity on
the hero only, and three kinds of sight.

## Step 6: preview settings

**Status: done.** As planned.

**Goal:** the `"preview"` block (6).

**Deliverables:** `src/editor/asset_preview_settings.hpp/.cpp`: parse, merge with
the base's, default frame count from an effect's inputs.

**Tests:** new `test_asset_preview_settings.cpp`: precedence, clamping, unknown
names, wrong sizes, no source tree.

## Step 7: thumbnails

**Status: done.** A job that failed is tried again once its file was written again.

**Goal:** tiles show their effect or shader (5, 7).

**Deliverables:**
- Effect and shader jobs in `thumbnail_generator`, beside the scene jobs and not
  mixed into their branches.
- `postfx_toolchain::supports_thumbnail()`; `asset_window` requests `.postfx`
  and `.shader`, checks a preset's base and the version chunk, and hides a sprite
  shader's compiled files.
- Requests after Inspector edits, undo and redo included, with presets.

**Tests:** the *Generator* group of section 11 in
`test_genie_ui_renderer_deferred.cpp`; `test_asset_window.cpp`: requests, hidden
files, stale sidecars.

## Step 8: live preview in the Inspector

**Status: done.** `asset_preview_scene` holds the frame sequence that thumbnails and
the paused preview share. The tests use the real backends instead of the mock,
since they compare pictures.

**Goal:** a selected effect or shader plays in the Inspector and follows its
parameters (8).

**Deliverables:**
- `src/imgui/asset_preview.hpp/.cpp`: the `AssetPreview` element, registered and
  drawn like `SpritePivotEditor`, and the state in `context::asset_preview`:
  play, pause, restart, hold to compare, preview values, messages, release.
- The frame sequence of a thumbnail job (warm-up, reset, frames) in one function
  that `thumbnail_generator` and the paused preview share.
- `inspector_window::build_asset_preview_section()`, above the parameters of
  effects and shaders. It hands the preview the parameter rows (name and widget,
  held weakly; found through the `ObjectInspector`'s table, with no wish change).
  Rows keep committing on release.
- Specs 09 "Asset settings" and 34 section 5.6; `docs/post_processing.md` and
  `docs/examples.md`, each with a screenshot.

**Tests:**
- `test_inspector_window.cpp`: the section exists for effects, presets and
  shaders and for nothing else; it has every parameter's row, also after a
  rebuild; dragging still makes one undo step.
- New `src/imgui/tests/test_asset_preview.cpp`: requests
  frames only while playing and visible; paused, it renders once per change;
  state survives an Inspector rebuild; everything is released with the
  selection; a row's value reaches the render before any commit and overrides the
  preview value; undo brings the old picture back; each failure has its message.
- On both backends: paused equals the thumbnail job's picture at the same size;
  playing, two frames of `afterimage` differ; holding shows the plain scene; a
  thumbnail made in the same frame changes neither.

## Step 9: demo content and documentation

**Status: done.** All 45 effects, presets and shaders have thumbnails on both
backends, equal to within 1/255 per channel, and a second run in the opposite
order gives the same bytes. The whole library takes 5-7 s with software
renderers (llvmpipe, lavapipe; debug build) and its longest frame 0.6-1.2 s,
spent compiling pipelines. More effects than planned got preview values, because
their defaults are too subtle for a tile. `projects/packages` (genie-assets,
`assets/postprocess/`) has a copy of the library: 42 of its `.meta` still
have `"thumbnail": false`, and the same 14 need the demo's `"preview"` blocks. Not
changed here.

**Goal:** the demo library is recognisable in the Assets panel.

**Deliverables:**
- `"thumbnail": false` removed from the 44 demo effects; `"preview"` for those
  named in section 6, and for any other whose thumbnail does not show its point.
  Check `projects/packages` (a submodule) for effects and report what it needs
  rather than changing it.
- Contact sheets from both backends reviewed by eye. Record the time the whole
  library takes and the longest single frame (pipeline compiles run on the
  render thread).
- `docs/post_processing.md` and `docs/examples.md` ("preview" block); specs 13
  "Thumbnails" and 34 section 5.6; README if its summary changes; `INDEX.md`.

**Tests:** in `test_asset_preview.cpp`: the *Thumbnails* group of section 11, with an
environment variable that keeps the images, as the effect gallery has.

## Completion Criteria

- Every demo effect, preset and `demo_tint` has a thumbnail on both backends,
  and no two effects look alike except where their looks are.
- A shader sprite renders alike on `sdl3_gpu` and `sdl3_gl`.
- Selecting any of them in the Inspector shows it live, and dragging a parameter
  changes the picture while dragging.
- With the preview paused or not visible, an idle editor draws no frames.
- A second editor start makes no thumbnails; editing one effect remakes only it
  and its presets.
- A player-only build contains no preview code or textures.
- The full test suite passes; the documents listed in steps 3, 8 and 9 are current.

**Result:** all met on Linux, with one reservation: `DemoWorldsTest`'s two
walking tests fail now and then in a debug build (they walk by the real clock),
before this project as well.
