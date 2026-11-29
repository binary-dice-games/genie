# 28_unified_deferred_rendering — implementation plan

Implements [DESIGN.md](DESIGN.md): one Deferred pipeline on the two SDL3
backends, no depth buffer (painter's order from `sort_cells()`), a blended
two-target G-buffer, and particles drawn and lit as geometry. Section
references ("DESIGN 3.2") point into that document. Follow the steps in
order. Update this plan before diverging from it, and tag each step with
its result when done (`[done]`, `[done, deviated: ...]`).

Every step keeps the native build (both `sdl3_gpu` and `sdl3_gl`), the
`wasm` preset and all remaining tests green, and updates the spec/docs it
makes stale in the same change (spec 07, 19, 27, 01, `README.md`,
`docs/`, `CLAUDE.md`). Until step 4, rendered output is unchanged, so the
existing screenshot tests are the regression check.

## Step 1: Remove the Forward pipeline [done, deviated: the editor's "Render Mode" combo/"Lit" menu select debug views, not pipelines, so they stay; tests ported onto a shared `src/imgui/tests/mock_deferred_renderer.hpp`, and the renderer/gizmo test targets are now built only with a GPU backend; `TextOverlayRendersInDeferred` and `LegacyRenderModeFieldIsIgnored` live in the deferred test file; deferred geometry never carried the material tint, so the tint assertion returns in step 4]

**Goal:** `render_viewport()` always runs the Deferred pipeline and no
Forward code remains.

**Deliverables:**
- `src/imgui/genie_ui_renderer.cpp/.hpp`: delete
  `render_viewport_forward()`, `forward_quad_draw`,
  `append_emitter_quads_forward()`, `append_particle_quads_forward()` and
  the `"render_mode"` dispatch; a renderer without
  `deferred_capable_renderer` keeps the existing safe no-op.
- `src/ui/viewport.hpp/.cpp`: remove the `"render_mode"` field
  registration and docs (DESIGN 5).
- `src/editor/transform_toolbar.*`, `editor_shell.cpp`, `game_shell.cpp`,
  `editor_manager.hpp`: drop render-mode widgets, the `"render_mode"`
  literals in default layouts and the Forward degrade notes.
- Spec 07: delete the "Forward pipeline" section; move its still-true
  parts ("Post-process", "Frame events") under Deferred. Spec 06 and 01
  (render-mode parity policy) updated.

**Tests:** delete `ForwardModeIgnoresDeferredCapabilityEvenIfRendererHasIt`
and Forward-only cases in `test_genie_ui_renderer.cpp`; rename
`TextOverlayRendersUnderBothForwardAndDeferredRenderMode` to
`TextOverlayRendersInDeferred`; update `test_transform_toolbar.cpp` to the
remaining widgets. New `RenderViewportDeferredTest.LegacyRenderModeFieldIsIgnored`
(a Viewport with `"render_mode": "Forward"` still runs the geometry pass).

## Step 2: Remove `web_deferred_renderer` [done, deviated: the material-shader GLSL ES 3.00 path (`shader_asset::fragment_es300_source()`, the shader toolchain's `fragment_es300` role) only fed this backend and was removed too, so `sdl3_gl` keeps drawing material-shader materials with the built-in shader as before; `--web_bind` went with `--web_port`; `AppOptionsTest.RendererWebDeferredIsRejected` added; spec 07's leftover web notes are cleared by its step 8 rewrite]

**Goal:** genie builds and runs with only `sdl3_gpu_renderer` and
`sdl3_gl_renderer`.

**Deliverables:**
- Delete `src/render/web_deferred_renderer.*`, `web_gbuffer_protocol.*`,
  `web_gbuffer_shaders.hpp`, `web_input_source.hpp`,
  `resources/embedded/web_deferred/`, `tests/web/`,
  `src/render/tests/test_web_deferred_renderer.cpp`,
  `test_web_gbuffer_protocol.cpp`.
- `CMakeLists.txt`, `src/CMakeLists.txt`, `src/render/tests/CMakeLists.txt`:
  drop `GENIE_ENABLE_WEB_DEFERRED` and its `GENIE_WEB_DEFERRED_ENABLED`
  guards (also in `genie_ui_renderer.cpp`, `shader_asset.hpp`,
  `shader_toolchain.hpp`: no more GLSL ES sources in shader descs).
- `src/input/input_manager.*`: remove `ingest_web_touch_samples()` and
  the web touch bridge in `genie_ui_renderer.cpp` (DESIGN 5).
- `app/app_options.cpp`, `app/main.cpp`: remove `web_deferred` from
  `--renderer` and `--web_port`; an unknown renderer name errors as today.
- `CLAUDE.md`: rewrite "Automation" around native SDL3 automation only;
  `docs/building.md`, `README.md`, spec 07 "Renderer backends", spec 12,
  spec 19 and spec 20 updated.

**Tests:** `test_app_options.cpp`: `RendererWebDeferredIsRejected`.
Existing `sdl3_gl`/`sdl3_gpu`, wasm and demo-scene tests pass unchanged.

## Step 3: Ordered draw list (depth test still on) [done, deviated: `sort_order` has no texture information, so `Depth` ties break by object id only (`SortOrder.DepthLayerTiesBreakById`), and the emitter test is `DepthLayerEmitterCellFollowsItsObject`; Depth-layer picking is covered by the existing `GizmoTest.ClickPicksTopmostByDepthAmongOverlappingObjects`. Geometry draw calls per frame, before -> after: hub 5 -> 6, lighting 5 -> 12, sprites 4 -> 5, particles 4 -> 3; demo screenshots differ from the step 2 ones only by run-to-run animation noise]

**Goal:** geometry is submitted in exact `sort_cells()` order as
consecutive-state runs, `Depth` layers included, with output unchanged.

**Deliverables:**
- `src/scene/sort_order.hpp/.cpp`: `sort_cells()` orders `Depth` layers
  by pose depth descending, then object id, and adds
  `kEmitterCell` entries on `Depth` layers too (DESIGN 3.5, 3.6).
- `genie_ui_renderer.cpp`: replace the `geometry_batch_key` hash map with
  the ordered run list (DESIGN 3.1); picking uses `sort_cells()` on
  `Depth` layers.
- Record draw-call counts for the demo hub and `lighting.scene` before and
  after in this step's tag (DESIGN 6.1 cost).

**Tests:** `SortOrder.DepthLayerSortsByDepthDescending`,
`SortOrder.DepthLayerTiesBreakByTextureThenId`,
`SortOrder.DepthLayerEmitsEmitterCell`;
`RenderViewportDeferredTest.GeometryRunsFollowSortOrder` (A, B, A on one
texture page interleaved with another texture → three runs, in order);
`RenderViewportDeferredTest.ConsecutiveSameStateQuadsShareOneRun`
(replaces `GeometryPassBatchesQuadsSharingPipelineAndTexturesIntoOneDrawCall`).
Picking test: on a `Depth` layer the topmost drawn quad is picked.

## Step 4: Remove the depth buffer and the depth target [done, deviated: `gpu_pass_desc::depth_source` went here (it borrowed the removed depth attachment) and `sort_rank` went with rank depth; the particle pass keeps running after lighting but is no longer occluded by geometry until step 6, and particles are collected per emitter at their `kEmitterCell` place in draw order instead of a depth sort; backend test is `Sdl3GlRendererLifecycleTest.GeometryPassHasNoDepthAttachmentOrDepthTest`; deferred geometry now carries the animated-mesh colour as well as the material colour; spec 07's pass sections are rewritten once, in step 8]

**Goal:** the geometry pass has two colour targets and no depth
attachment; overlap comes from draw order alone.

**Deliverables:**
- `deferred_renderer.hpp`: remove `gpu_pass_desc::depth_stencil`,
  `gpu_pipeline_desc::depth_test`/`depth_write` (DESIGN 5);
  `sdl3_gpu_renderer.cpp`, `sdl3_gl_renderer.cpp`: no depth texture or
  renderbuffer for geometry groups.
- Geometry shaders (`src/imgui/shaders/geometry.*.glsl`,
  `gl_gbuffer_shaders.hpp`): vertex format `(x, y, u, v, r, g, b, a,
  emissive)` (DESIGN 3.2; implemented as `(x, y, u, v, emissive, r, g, b, a)`
  so uv + emissive form one `float3` attribute), material tint from the vertex colour, no
  `gl_FragDepth`, no depth sampler or output. Lighting shaders: two
  samplers, `frag_pos.z = 0` (DESIGN 3.4).
- `sort_order.hpp/.cpp`: remove `rank_depth()`, `depth_slice`,
  `layer_depth_slice()`; renderer drops slices and rank depths.
- Custom shader contract (DESIGN 3.7, without the step 5 packing yet):
  `shader_asset.hpp`, `material_geometry_pipeline_desc()`,
  `demo_tint.frag.glsl`.
- Editor: remove `viewport_debug_view::depth_buffer` and its menu item.
- Spec 07 "Geometry pass"/"Lighting pass", spec 27 section 6.3 (mark
  superseded by this project), `pose_component.hpp` `"depth"` doc.

**Tests:** `GeometryPassUsesThreeColorTargetsPlusDepthThenLightingUsesOne`
becomes `GeometryPassUsesTwoColorTargetsWithoutDepthThenLightingUsesOne`;
delete `DebugViewDepthBufferCompositesGeometryPassDepthChannel`,
`SortedLayerVerticesCarryRankDepth`, depth-slice tests;
`BackLayerWithSmallerDepthStaysBehind` kept (now holds by order).
`GeometryPassVertexDepthMatchesPoseComponentDepth` becomes
`GeometryVertexCarriesMaterialColorAndEmissive`. Backend:
`Sdl3GlRenderer.GeometryPipelineHasNoDepthAttachment`.
`tests/test_demo_lighting.cpp` passes on both backends with its existing
tolerances (DESIGN 6.4).

## Step 5: Blended G-buffer with packed normals [done, deviated: both backends already blended with separate colour/alpha factors, so only the geometry pipeline's `blend_enabled` changed; the lighting pass divides both targets by coverage (they are blended over a cleared target); the "Normal Buffer" view is the lighting pass with `gpu_lighting_uniforms::debug_view` = 1 (`DebugViewNormalBufferDecodesNormalsInTheLightingPass`); the screenshot test was replaced by a GL readback test of the MRT blend, `Sdl3GlRendererLifecycleTest.GeometryBlendIsSeparateColorAndAlpha`, since no demo scene has a half-transparent sprite; `test_demo_lighting` now fails instead of skipping when the app crashes]

**Goal:** translucent texels blend into both targets and lighting reads
the DESIGN 3.2 packing.

**Deliverables:**
- `deferred_renderer.hpp` doc and both backends: `blend_enabled` is the
  separate colour/alpha blend of DESIGN 3.3
  (`SDL_GPUColorTargetBlendState` per target with equal settings;
  `glBlendFuncSeparate`), enabled on the geometry pipeline.
- Geometry fragment shaders write `(n.x*0.5+0.5, n.y*0.5+0.5, emissive,
  alpha)` to target 1 and `(albedo.rgb, alpha)` to target 0; lighting
  decodes normal z and emissive, outputs coverage as alpha.
- `demo_tint.frag.glsl` and the `shader_asset.hpp` contract updated to the
  packing.
- Editor `normal_buffer` debug view decodes to an RGB normal.

**Tests:** `RenderViewportDeferredTest.GeometryPipelineUsesCoverageBlend`;
`Sdl3GlRenderer.GeometryBlendIsSeparateColorAndAlpha`; screenshot test
`DemoLighting.HalfTransparentSpriteBlendsOverLitSprite` (both backends:
the overlap pixel is between the two lit colours, not either one).

## Step 6: Particles in the geometry pass [done, deviated: `particle_manager` keeps particles unordered, so `particle_draw_info` gained `age` and the renderer sorts each emitter oldest first; `gpu_pass_desc::load_existing_color` went too; the screenshot test is `DemoScreenshotTest.ParticlesSceneShowsTheCampfireFlames` (random particle positions make a per-particle "is lit" check flaky), lighting of particles is covered by them sharing the sprite vertex/pipeline path in the unit tests; the demo's fire, embers, sparks, sparkles and explosion burst emitters are now `"emissive": 1` (`tools/demo_content/scenes/particles.py`, `scripts/demos/burst.py`) so they keep their own colour]

**Goal:** particles draw at their emitter's sort position, oldest first,
lit, and the particle pass is gone.

**Deliverables:**
- `genie_ui_renderer.cpp`: at each `kEmitterCell`, append the emitter's
  particles oldest first as geometry quads (DESIGN 3.6); delete
  `transparent_particle_entry`, `append_particle_quads_transparent()`,
  `particle_vertex`, `particle_pipeline_desc()` and the particle pass.
- Delete particle shaders (`src/imgui/shaders/particle.*.glsl`, their
  `gl_gbuffer_shaders.hpp` entries, the CMake shader list).
- `deferred_renderer.hpp` and both backends: remove
  `gpu_pass_desc::load_existing_color`/`depth_source`.
- `src/particle/`: expose particles in age order if
  `particle_manager` does not already; `particle_emitter_component`
  `"emissive"` field (default 0, clamped to [0, 1]).
- Spec 19 "Rendering integration & scope" rewritten; its known limitation
  restated per DESIGN 6.3.

**Tests:** `RenderViewportDeferredTest.ParticlesDrawRightAfterTheirEmitter`
(in a `YSort` layer: object behind, emitter, object in front → particle
run sits between them); `ParticlesDrawOldestFirst`;
`ParticlesShareOneRunPerEmitter`; `NoParticlePassIsOpened`;
`ParticleEmissiveReachesVertex`. Screenshot
`DemoLighting.ParticleNearLightIsLit` (both backends: a white particle in
a coloured light's range takes the light's colour).

## Step 7: Remove the depth channel from assets and content [done, deviated: `material_asset` had no `"depth_texture"` field left (the atlas refactor removed it), so there was nothing to ignore there; the toolchain keeps `atlas_channel::Depth` only to recognize and skip legacy `*_depth` sources (it has no warning channel, so they are skipped silently); the video `Grid2x2` layout's depth cell is now unused and the portal clip was regenerated with a black cell; `pixelkit`'s depth writer and every generator's depth arguments were removed and the art regenerated (colour/normal PNGs byte-identical, 829 depth PNGs deleted); `DemoContentImages.DepthStaysWithinTheBandBudget` was removed and `EveryImageHasThreeEqualSizedChannels` became `EveryImageHasTwoEqualSizedChannels`; spec 26 got superseded notes instead of a rewrite]

**Goal:** no material, atlas, toolchain or demo asset carries depth
maps.

**Deliverables:**
- `material_asset.*`: drop `"depth_texture"`; a material that still sets
  it loads with one warning (DESIGN 5). `shader_asset.*` doc.
- `texture_atlas_toolchain.*`, `atlas_asset.*`: remove
  `atlas_channel::Depth` and `.depth.<n>.png` pages; `*_depth` source
  images are ignored with a warning.
- `tools/demo_content/`: stop generating `*_depth.png`; delete the
  existing ones under `projects/demo/assets/textures/`; rebake.
- `docs/demo_content.md`, spec 03, spec 13, spec 26 updated.

**Tests:** `MaterialAsset.DepthTextureFieldIsIgnoredWithWarning`;
`TextureAtlasToolchain.DepthSourcesAreIgnored` (no depth pages emitted);
`AtlasAsset.ManifestWithDepthPagesStillLoads`; update tests that
expected depth pages. Demo-scene screenshot tests pass.

## Step 8: Final sweep [done, deviated: spec 07 was rewritten here once instead of per step; specs 04/09/10/14/16/21 were updated where they described current behaviour, finished projects (25-27) got superseded notes instead of rewrites; no doc or README image shows the viewport, so no screenshot was regenerated; the `wasm` preset was not built in this environment (no emsdk); instead the `to_gles300()` output of both programs was compiled and linked on Mesa's real GLES 3.0 driver (offscreen SDL context), which passed]

**Goal:** documents, indexes and screenshots describe the single path.

**Deliverables:**
- Spec 07 rewritten around the single pipeline (summary row in
  `spec/INDEX.md` updated); spec 01 decisions; spec 27 and 19 status rows.
- `README.md`, `docs/` and `CLAUDE.md` have no remaining Forward,
  `web_deferred` or depth-buffer references (`grep` clean).
- Regenerated screenshots for docs/READMEs that show the viewport or the
  removed menus.
- This project's `spec/INDEX.md` row set to Implemented.

**Tests:** full ctest run on both backends and the wasm preset.

## Completion Criteria

- Only `render_viewport_deferred()` draws scenes; `sdl3_gpu` and
  `sdl3_gl` are the only genie renderers.
- The geometry pass has two colour targets, no depth attachment, and
  submits quads in `sort_cells()` order for every layer mode.
- Particles are drawn and lit in the geometry pass at their emitter's
  sort position, oldest first; no particle pass exists.
- No depth maps remain in code paths, assets or demo content.
- All tests pass on both backends and the wasm preset; demo lighting
  screenshots within their existing tolerances.
