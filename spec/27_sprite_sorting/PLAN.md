# 27_sprite_sorting — implementation plan

Implements [DESIGN.md](DESIGN.md): atlas image pivots, a mesh pivot,
per-layer sort modes with sorting groups, one shared ordering used by
Forward, Deferred and picking, and the demo migration off hand-authored
y-depths. Section references ("DESIGN 3.4") point into that document.
Follow the steps in order. Update this plan before diverging from it, and
tag each step with its result when done (`[done]`,
`[done, deviated: ...]`).

Every step keeps the native build, the `wasm` preset and all existing tests
green. Until step 9, the demo content is untouched, so every existing scene
must render, pick and light exactly as before (DESIGN 2.1, 8).

## Step 1: Atlas pivots in the toolchain [done, deviated: added `CentrePivotIsNotWritten` and `MalformedPivotFails` tests; a duplicate `"pivots"` entry is also an error]

**Goal:** an atlas `.meta` can declare pivots, and the baked `.atlas`
manifest carries a normalized `"pivot"` per image that has a non-centre
one.

**Deliverables:**
- `src/toolchains/texture_atlas_toolchain.cpp`: parse `"default_pivot"`
  and `"pivots"` (array of `{image, pivot | pivot_px}`) from the `.meta`;
  resolve each logical image's pivot by most specific match (logical
  image, animation, base name, default, centre; DESIGN 3.4); convert
  `"pivot_px"` with the image's own size; reject unknown image names,
  both/neither pivot forms and non-finite values with a clear error;
  `serialize_images()` writes `"pivot": [x, y]` only when it is not
  `{0.5, 0.5}`.
- `texture_atlas_toolchain.hpp`: document the new `.meta` fields and
  manifest field in the class doc comment.

**Tests (`test_texture_atlas_toolchain.cpp`):**
`TextureAtlasToolchain.NoPivotsBakesUnchangedManifest` (no `"pivot"` keys
emitted); `TextureAtlasToolchain.BaseNamePivotAppliesToAllFrames`;
`TextureAtlasToolchain.MostSpecificPivotWins` (frame over animation over
base over default); `TextureAtlasToolchain.PivotPxIsNormalizedPerImage`;
`TextureAtlasToolchain.DefaultPivotAppliesToUnlistedImages`;
`TextureAtlasToolchain.UnknownPivotImageFails`;
`TextureAtlasToolchain.PivotWithBothFormsFails`.

## Step 2: `atlas_asset` reads pivots [done]

**Goal:** a loaded atlas reports each image's pivot.

**Deliverables:**
- `src/assets/atlas_asset.hpp/.cpp`: `atlas_image_entry::pivot` (`vec2`,
  default `{0.5, 0.5}`), parsed from the manifest's optional `"pivot"`;
  doc comment updated.

**Tests (`test_atlas_asset.cpp`):** `AtlasAsset.PivotDefaultsToCentre`
(an existing manifest without `"pivot"`); `AtlasAsset.ReadsImagePivot`;
`AtlasAsset.MalformedPivotFallsBackToCentre`.

## Step 3: Mesh pivot [done, deviated: `field_pivot()`/`image_pivot()` accessors added; vec2 fields read through a new type-tolerant `read_vec2_or()` in `src/math/field_vector_view.hpp`; quad-tree tests are `QueryFindsMeshByPivotedBounds` and `SetImagePivotMovesQueriedBounds`, plus `MeshComponentImagePivotIsNotCloned` and `ReadVec2OrAcceptsIntegerAndFloatVectors`]

**Goal:** a mesh is placed around its pivot, and every consumer of
`local_cell_rect()` follows it.

**Deliverables:**
- `src/scene/mesh_component.hpp/.cpp`: `"pivot"` (vec2 field, default
  `{0.5, 0.5}`) and `"pivot_source"` (`Mesh`/`Image`, default `Mesh`)
  registered with descriptions; cached accessors; `pivot()` returning the
  effective pivot (image pivot cache when `Image` and resolved, else the
  field); `set_image_pivot(vec2)` that stores the cache and marks the
  owner dirty only on change; `local_cell_rect()` per DESIGN 3.5. The cache
  is not cloned or serialized.

**Tests (`genie_scene_tests`, `genie_scene_serialization_tests`,
`genie_quad_tree_tests`):** `MeshComponent.CentrePivotMatchesLegacyRect`;
`MeshComponent.FeetPivotPlacesRectAboveOrigin` (`{0.5, 1}`: rect spans
`[-h, 0]` in y); `MeshComponent.GridCellsFollowPivot`;
`MeshComponent.ImageSourceUsesImagePivotOnceSet`;
`MeshComponent.ImageSourceFallsBackToFieldPivot`;
`MeshComponent.SetImagePivotMarksDirtyOnlyOnChange`;
`SceneSerialization.MeshPivotFieldsRoundTrip`;
`SceneSerialization.LegacyMeshLoadsCentred`;
`QuadTree.QueryFindsMeshByPivotedBounds`.

## Step 4: `sync_image_pivots()` [done, deviated: test `UnresolvedImageKeepsLastPivot` uses an unknown image name rather than an unloaded atlas]

**Goal:** meshes with `pivot_source == Image` show their current image's
pivot every frame, in edit and play mode.

**Deliverables:**
- `src/imgui/image_pivot_sync.hpp/.cpp` (new):
  `sync_image_pivots(scene&, asset_manager&, const animation_manager*)`
  per DESIGN 6.5 (material image; animation current frame, else first
  frame, else base name; keep last value when unresolved).
- `src/imgui/genie_ui_renderer.cpp`: call it once per loaded scene per
  frame after the (gated) simulation ticks, ungated by play mode, before
  any Viewport renders.

**Tests (new `src/imgui/tests/test_image_pivot_sync.cpp`, target
`genie_image_pivot_sync_tests`):**
`ImagePivotSync.MaterialImagePivotReachesMesh`;
`ImagePivotSync.AnimationFramePivotChangesWithFrame` (per-frame pivots,
`animation_manager::debug_step()`);
`ImagePivotSync.EditModeUsesFirstFrame`;
`ImagePivotSync.MeshSourceIsLeftAlone`;
`ImagePivotSync.UnresolvedAtlasKeepsLastPivot`.

## Step 5: Sort fields and `sort_order` [done, deviated: the sort point is the free function `sort_point(object&)` in `sort_order.hpp`, not a `pose_component` method (a pose has no direct handle on its object's world transform); `layer_sort_mode()` parses the key; `"sort_depth_range"` was implemented and then removed when step 7 changed to per-layer depth slices]

**Goal:** layers and poses carry the sort fields, and `sort_cells()`
produces the order of DESIGN 4 with groups (DESIGN 3.3).

**Deliverables:**
- `src/scene/layer.hpp/.cpp`: `"sort_mode"`, `"sort_axis"` fields and
  cached, validated accessors
  (DESIGN 3.1, 7.2); class doc comment replaces "no particular guaranteed
  order" with the sort-mode contract.
- `src/scene/pose_component.hpp/.cpp`: `"sort_order"`, `"sort_offset"`,
  `sort_point()`.
- `src/scene/sort_order.hpp/.cpp` (new): `sort_mode`, `sort_key`,
  `sort_rank`, `group_root()`, `group_key()`, `sort_cells()`,
  `rank_depth()` (DESIGN 7.1).

**Tests (new `src/scene/tests/test_sort_order.cpp`, target
`genie_sort_order_tests`; serialization cases in
`genie_scene_serialization_tests`):**
`SortOrder.YSortOrdersByFeetY`; `SortOrder.SortOrderBeatsY`;
`SortOrder.EqualYTieBreaksByXThenId`;
`SortOrder.ResultIndependentOfInputOrder` (shuffled input, same output);
`SortOrder.ChildrenStayWithTheirGroup` (a sprite between parent and child
in y is never drawn between them); `SortOrder.ChildrenOrderBySortOrderThenHierarchy`;
`SortOrder.SortOffsetFollowsScaleAndRotation`;
`SortOrder.AxisModeIsometric` (`{1, 1}`);
`SortOrder.ZeroAxisFallsBackToY`; `SortOrder.IndexModeFollowsObjectsOrder`;
`SortOrder.DepthModeLeavesCellsUntouched`;
`SortOrder.RankDepthStaysInsideRangeFrontNearest`;
`SceneSerialization.SortFieldsRoundTrip`;
`SceneSerialization.LegacyLayerLoadsInDepthMode`.

## Step 6: Forward and picking use the shared order [done, deviated: emitters join `sort_cells()` as `kEmitterCell` cells (tested in `SortOrder.EmitterCellSortsAfterItsObjectsCells` instead of a renderer particle test); picking now also orders by layer first, front layer winning, matching both render modes; the picking test is `GizmoTest.ClickPicksFrontmostByYSortOnASortedLayer`]

**Goal:** in Forward, sorted layers draw in `sort_cells()` order, particles
follow their emitter's group, and click-to-select picks the frontmost item
of that same order.

**Deliverables:**
- `src/imgui/genie_ui_renderer.cpp`: in `render_viewport_forward()`, for a
  non-`Depth` layer, order the layer's quads by `sort_cells()` instead of
  the depth/texture sort (keep that sort for `Depth`); append each
  emitter's particle quads after its group's last cell (DESIGN 6.4).
  Picking (`render_viewport_*` click-to-select candidates) uses the same
  order for non-`Depth` layers.
- Update the comment at the existing forward `stable_sort` and the
  `forward_quad_draw::depth` doc comment.

**Tests (`test_genie_ui_renderer.cpp`):**
`RenderViewportTest.YSortLayerDrawsLowerSpriteLast` (draw-list order of two
overlapping sprites swaps when one walks past the other);
`RenderViewportTest.DepthLayerOrderUnchanged` (existing expectation, no
new fields set); `RenderViewportTest.ParticlesDrawWithTheirEmitterGroup`;
`RenderViewportTest.PickSelectsFrontmostByYSort`.

## Step 7: Deferred per-layer depth slices [done, deviated: slices leave a 1% gap at their far end so adjacent layers never tie; `ForwardAndDeferredAgreeOnOrder` is covered by `SortedLayerVerticesCarryRankDepth` asserting the same order as `RenderViewportTest.YSortLayerDrawsLowerSpriteLast`; web shaders (header mirror and `client.js`) validated with `glslangValidator`; the overlapping-trees screenshot check moved to step 9, where the demo actually uses a sorted layer]

**Goal:** in Deferred, layers keep their order like in Forward (each
visible layer owns a depth slice), and sorted layers resolve overlap by
rank depth inside their slice, while lighting still reads the unmapped
per-pixel depth (DESIGN 6.3, 6.4).

**Deliverables:**
- `src/scene/sort_order.hpp/.cpp`: `depth_slice`, `layer_depth_slice()`;
  `rank_depth()` returns a layer-local `[0, 1]` depth.
- Geometry vertex gains `depth_bias`, `depth_scale` on all three backends:
  `src/imgui/shaders/geometry.{vert,frag}.glsl` (SPIR-V, `sdl3_gpu`),
  `src/render/gl_gbuffer_shaders.hpp` (`sdl3_gl`, desktop and ES 3.0),
  `src/render/web_gbuffer_shaders.hpp`, `resources/embedded/web_deferred/client.js`
  and `src/render/web_gbuffer_protocol.hpp/.cpp` (`gbuffer_geometry_vertex`,
  `web_deferred`). Fragment depth
  `bias + scale * clamp(base + offset, 0, 1)`; depth colour target unchanged.
- Particle vertex/fragment shaders (all three backends) write the vertex
  depth as `gl_FragDepth`.
- `render_viewport_deferred()`: per visible layer, its slice; `Depth`
  layers pass the slice as bias/scale; sorted layers `sort_cells()` with
  `rank_out` (emitters joining as `kEmitterCell` cells) and pass the
  slice-mapped `rank_depth()` with scale 0; particle depths are mapped the
  same way.
- `projects/demo/assets/shaders/demo_tint.frag.glsl`: adopt the bias/scale
  inputs.
- `spec/07_rendering/DESIGN.md`: vertex format, "Geometry pass",
  "Draw-call batching" (layer order now holds), the material-shader
  contract and the depth `[0, 1]` limit note updated.

**Tests (`test_sort_order.cpp`, `test_genie_ui_renderer_deferred.cpp`,
web protocol tests):** `SortOrder.LayerDepthSlicesAreOrderedAndDisjoint`;
`SortOrder.DepthSliceMapClampsIntoSlice`;
`SortOrder.RankDepthStrictlyDecreasesInDrawOrder`;
`RenderViewportDeferredTest.BackLayerWithSmallerDepthStaysBehind` (a back
layer's quad with depth 0.1 maps farther than a front layer's with 0.9);
`RenderViewportDeferredTest.SortedLayerVerticesCarryRankDepth`;
`RenderViewportDeferredTest.ForwardAndDeferredAgreeOnOrder`;
`WebGbufferProtocol.GeometryVertexRoundTripsDepthBiasAndScale`. A
screenshot check on `sdl3_gl` (offscreen) of two overlapping trees whose
depth textures used to interleave: no interleaved pixels in the overlap.

## Step 8: Editor sort-point marker [done, deviated: the marker is the group root's sort point; both plan tests are one test, `RenderViewportTest.SortPointMarkerDrawnForSelectionOnSortedLayer`, comparing a YSort and a Depth layer; the automation visual check moved to step 9]

**Goal:** a selected object on a sorted layer shows where it is sorted
from.

**Deliverables:**
- `src/imgui/genie_ui_renderer.cpp`: draw a small cross at `sort_point()`
  for each selected object on a non-`Depth` layer, with the selection
  outline, through the layer's view.
- Inspector: confirm enum dropdowns and vec2 editors appear for the new
  fields (no code expected; fix registration attributes if not).

**Tests:** `RenderViewportTest.SortPointMarkerDrawnForSelectionOnSortedLayer`;
`RenderViewportTest.NoSortPointMarkerOnDepthLayer`. Visual check through
native automation (`Session(renderer="sdl3_gl")`): select the hero in
`scenes/camera.scene`, screenshot shows the marker at the feet.

## Step 9: Demo migration [done, deviated: overlays (flames, fires, foam, particle emitters) sort at their prop's feet via a generator `sort_y` (pose "sort_offset"); flat images (flowers, plate) get sort order -1 and the camera +1000 so its HUD children stay on top; only World layers are YSort (Canopy/HUD layers unchanged); the scripting dialog hides by scale 0 (it used to hide behind the ground, which layer slices no longer allow) and explosions use a sort order; the follow camera now tracks the hero's feet, so that view sits ~28 world px higher; generator pivots come from the atlas .meta files written by `pixelkit.feet_pivots()`]

**Goal:** the demo scenes y-sort through the engine, with no hand-written
depth-from-y left, and look the same apart from fixed overlaps.

**Deliverables:**
- `projects/demo/assets/textures/*.meta`: pivots per DESIGN 10.
- `tools/demo_content/scenes/genie_scene.py`: `pivot_source: Image` for
  standing images and animations; placement converted from centres to
  feet; `world_depth()` removed; `demo_frame()` makes `World` a `YSort`
  layer, `Ground` stays `Depth`; overhead/HUD layers `Index`. Scene scripts that pass `depth=`
  for world props drop it.
- `projects/demo/assets/scripts/common/mover.py`: remove `depth_from_y`,
  `y_min`, `y_max`, `feet_offset` and the depth write.
- Re-bake all scenes (`tools/demo_content/scenes/build_all.py`).

**Tests:** existing demo tests (`tests/test_demo_*.cpp`) pass, updated
only where an expectation encoded a centre origin. Screenshots of every
demo scene in Forward and Deferred (`tools/demo_content/scenes/run_scene.sh`)
compared with the pre-migration ones: positions unchanged; the camera
scene's trunk-through-canopy stripes gone; the hero passes in front of and
behind a tree as it walks past. Physics and navigation demos: hero still
blocked by walls and crates, paths still reachable (DESIGN 6.7).

## Step 10: Documentation and wrap-up [done, deviated: spec 07 also documents the material-shader depth contract and the particle depth write]

**Goal:** documents describe the shipped behaviour.

**Deliverables:**
- `spec/04_scene_graph/DESIGN.md`: layer sort fields, pose sort fields,
  mesh pivot, sorting groups (link to this project).
- `spec/13_asset_toolchains/DESIGN.md`: atlas pivots in `.meta`/manifest.
- `spec/26_genie_app_and_demos/DESIGN.md` section 5.3: layers are kept
  apart by depth slices, not bands; content no longer authors World
  depths.
- `docs/demo_content.md`: how to set a pivot for new art.
- `README.md`: one paragraph on sorting and pivots linking here.
- `spec/INDEX.md`: status of this project.

**Tests:** none beyond the full suite and `wasm` preset build.

## Completion Criteria

- All new and existing tests pass on the native build; the `wasm` preset
  builds.
- A scene with no new fields set is unchanged in Forward, Deferred and
  picking.
- In `scenes/camera.scene`, in both Forward and Deferred, standing sprites
  overlap by feet position, the hero walks in front of and behind props,
  and no sprite interleaves pixel by pixel with another.
- No demo script or scene generator writes a depth derived from y.
- Pivots are authored only in atlas `.meta` files (or a mesh's
  `"pivot"`/pose `"sort_offset"` where an object needs its own).
