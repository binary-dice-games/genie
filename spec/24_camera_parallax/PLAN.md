# 24_camera_parallax — implementation plan

Implements [DESIGN.md](DESIGN.md): a per-layer `"camera_distance"` and
`"screen_space"` flag, one `view_2d` projection used by every world-to-screen
conversion, and an editor active layer that drives the grid, pan/zoom and
object creation. Section references ("DESIGN 3.2") point into that document.
Follow the steps in order. Update this plan before diverging from it, and tag
each step with its result when done (`[done]`, `[done, deviated: ...]`).

Every step keeps the native build, the `wasm` preset and all existing tests
green. Steps 1-3 change no visible behavior; from step 4 on, a scene whose
layers are all at distance 1 and not screen-space must still render, pick,
snap and light exactly as before (DESIGN 8).

## Step 1: `view_2d` [done]

**Goal:** one tested projection type exists that every later step uses.

**Deliverables:**
- `src/math/view_2d.hpp` (header-only, `genie_math`): `camera`, `zoom`,
  `size`, `origin`; `to_screen()`, `to_world()`, `visible_rect()`,
  `to_clip()`, `for_scale(s)`, `fixed_to_camera()` (DESIGN 3.2). Doxygen on
  each member, including the Y-down and clip-space conventions it encodes.
- `src/math/tests/test_view_2d.cpp`, added to `genie_math_tests`.

**Tests:** `View2d.ToScreenMatchesLegacyFormula` (same numbers as the
current inline `(world - camera) * zoom + size / 2 + origin`);
`View2d.ToWorldInvertsToScreen`; `View2d.VisibleRectCoversViewport`;
`View2d.ToClipMapsCornersToUnitSquare` (top-left to `(-1, -1)`);
`View2d.ForScaleHalvesMotionAtScaleHalf` (a camera move of `d` moves a point
`d * zoom / 2` pixels); `View2d.FixedToCameraIgnoresCameraPosition`.

## Step 2: Layer fields and methods [done, deviated: methods take scalar `x`/`y`/`camera_x`/`camera_y` params and return `{x, y}` / `{value}` dynamics, the convention of other genie methods; layer `"objects"` marked `Hidden` for the layer Inspector; the scripting test was not added (scripts have no handle to a `Layer` object yet), `Scriptable` still exposes the field and methods]

**Goal:** layers carry `"camera_distance"`/`"screen_space"`, persist them,
and expose the projection helpers through bison.

**Deliverables:**
- `src/scene/layer.hpp/.cpp`: register both fields with defaults (DESIGN
  7.1); `camera_distance()` (cached field pointer, clamped per DESIGN 3.1),
  `screen_space()` (cached), `parallax_scale()`; bison methods
  `"parallax_scale"`, `"layer_to_view"`, `"view_to_layer"` (DESIGN 7.2);
  free function `view_2d layer_view(const view_2d& base, const layer&)`
  (DESIGN 3.2), the only place layer fields become a view. Update the
  class doc comment.
- Inspector-facing field attributes (description, range `>= 0.01`) in the
  same style as other registered fields.

**Tests (`genie_scene_tests`):** `Layer.CameraDistanceDefaultsToOne`;
`Layer.CameraDistanceClampsNonPositiveAndNaN`;
`Layer.ParallaxScaleIsInverseDistance`;
`Layer.ScreenSpaceParallaxScaleIsOne`;
`Layer.LayerToViewAndViewToLayerRoundTrip` (distance 2 and screen-space);
`Layer.LayerViewSelectsScaledOrFixedView`;
`SceneSerialization.LayerParallaxFieldsRoundTrip`;
`SceneSerialization.LegacySceneLoadsAtDistanceOne`. One
`genie_scripting_tests` case: a script reads `camera_distance` and calls
`layer_to_view`.

## Step 3: Renderer refactor onto `view_2d` (no behavior change) [done, deviated: implemented in one pass with steps 4, 5 and 7, verified by the pre-existing suites passing unmodified; `gizmo_view` replaced by `view_2d` plus `to_im()`/`to_vec()`/`on_item()` helpers]

**Goal:** every world/screen conversion in `genie_ui_renderer.cpp` goes
through `view_2d`, with the base view for every layer.

**Deliverables:**
- `render_viewport_forward()`/`render_viewport_deferred()` build one base
  `view_2d` (Viewport fields or `resolve_game_camera()`).
- Replace the `(camera_x, camera_y, camera_zoom)` parameters and local
  `to_screen`/`to_clip` lambdas of: the geometry/quad builders,
  `append_particle_quads_forward/_transparent()`, `render_text_overlay()`,
  `render_grid_overlay()`, `render_wireframe_overlay()`,
  `render_nav_overlay()`, `render_selection_outline()`,
  `render_viewport_icons()`/`collect_viewport_icons()`,
  `publish_pointer_events()`, `draw_and_handle_gizmo()` and the gizmo drag
  helpers. Remove `gizmo_view`.
- Lighting uniforms are filled from the base view.

**Tests:** all existing `genie_imgui_tests` (`RenderViewportTest`,
`RenderViewportDeferredTest`, `GizmoTest`, ...) and
`tests/test_demo_lighting.cpp` pass unmodified. `grep` shows no remaining
inline world-to-screen formula outside `view_2d.hpp`.

## Step 4: Per-layer views in the render passes [done; `ParticlesOnFarLayerUseLayerView` not added (no particle fixture in the deferred tests); added `LightOnScreenSpaceLayerFollowsTheCamera`]

**Goal:** layers render with their own view in Forward and Deferred
(DESIGN 4, 5 steps 2-4).

**Deliverables:**
- In both pipelines, inside `for_each_layer_ordered()`: derive
  `layer_view(base, lyr)`, cull with its `visible_rect()`, build vertices
  with it; pass it to the particle builders and the text overlay.
- Deferred lights: project each light into the reference plane with its
  layer's view (position and range; screen-space rule, DESIGN 5 step 2).
  No shader or uniform-layout change.
- `render_nav_overlay()` keeps the base view.

**Tests (`genie_imgui_tests`):**
`RenderViewportTest.FarLayerQuadMovesHalfAsFarWhenCameraMoves` (distance 2);
`RenderViewportTest.NearLayerQuadIsDrawnTwiceAsLarge` (distance 0.5);
`RenderViewportTest.ScreenSpaceLayerIgnoresCameraPosition`;
`RenderViewportTest.FarLayerCullsWithItsOwnVisibleRect` (a quad outside the
base rect but inside the far layer's rect is drawn);
`RenderViewportTest.TextOnFarLayerFollowsLayerView`;
`RenderViewportDeferredTest.FarLayerGeometryVerticesUseLayerView`;
`RenderViewportDeferredTest.LightOnFarLayerIsProjectedToReferencePlane`
(uniform position and range);
`RenderViewportDeferredTest.ParticlesOnFarLayerUseLayerView`;
`RenderViewportDeferredTest.DistanceOneSceneUnchanged`.

## Step 5: Per-layer overlays, picking and gizmo [done; picking/gizmo tests live in `GizmoTest`; the scripting pointer-event test was not added. Pointer events report the hovered object's layer coordinates]

**Goal:** everything drawn or hit-tested for an object uses that object's
layer view (DESIGN 5 steps 5-6).

**Deliverables:**
- Wireframe overlay, selection outline and viewport icons use each object's
  layer view.
- `find_object_at_point()` (and its callers: click-to-select,
  `publish_pointer_events()`, icon picking) takes the mouse position in
  screen space and converts it per layer with `to_world()`; candidate
  ordering unchanged.
- Gizmo drag/draw for the selected object uses its layer view, so deltas
  are in layer units and handles keep their pixel size; Ctrl snap still
  snaps to `kGridSize` layer units.

**Tests:** `GizmoTest.MoveOnFarLayerConvertsMouseDeltaToLayerUnits`;
`GizmoTest.SnapOnFarLayerSnapsToLayerGrid`;
`GizmoTest.HandleSizeConstantInPixelsOnFarLayer`;
`RenderViewportTest.ClickSelectsObjectOnFarLayerWhereItAppears`;
`RenderViewportTest.ClickSelectsObjectOnScreenSpaceLayer`;
`RenderViewportTest.SelectionOutlineFollowsLayerView`;
one scripting pointer-event case on a far layer.

## Step 6: Editor active layer and layer editing [done, deviated: the active-layer fallback prefers the first reference-plane layer (DESIGN 3.3 updated); layer row labels show parallax and the active marker; added `ActiveLayerFallbackPrefersReferencePlaneLayer`, `LayerRowLabelShowsParallaxAndActiveMarker`]

**Goal:** the editor has an active layer and layers are selectable and
editable with undo (DESIGN 3.3, 7.3).

**Deliverables:**
- `editor_manager`: `set_active_layer()`/`active_layer()` (fallback rule
  and stale-key handling, DESIGN 3.3, 8), `select_layer()`/
  `selected_layer()` mutually exclusive with object and asset selection;
  selecting an object sets its layer active.
- `set_layer_field_command` in `editor_command.hpp/.cpp` (refreshes layer
  order on `"order"` edits).
- Hierarchy: clicking a layer row selects it and makes it active; the
  active layer row is highlighted. "Create" with nothing selected uses the
  active layer.
- Inspector: shows a selected layer's `"camera_distance"`, `"screen_space"`,
  `"order"`, `"visible"`, edited through `set_layer_field_command`.

**Tests (`genie_editor_tests`):**
`EditorManager.ActiveLayerFallsBackToFirstLayer`;
`EditorManager.SelectingObjectActivatesItsLayer`;
`EditorManager.SelectLayerClearsObjectAndAssetSelection`;
`EditorManager.RemovedActiveLayerFallsBack`;
`EditorCommand.SetLayerFieldUndoRedo`;
`EditorCommand.SetLayerOrderRefreshesLayerOrder`;
`HierarchyWindow.LayerRowClickSelectsAndActivatesLayer`;
`HierarchyWindow.CreateWithNoSelectionUsesActiveLayer`;
`InspectorWindow.ShowsLayerFieldsForSelectedLayer`;
`InspectorWindow.EditingCameraDistanceRecordsUndoableCommand`.

## Step 7: Active-layer grid, pan/zoom and framing [done; Frame Selected test is `EditorShell.FrameSelectedOnFarLayerFitsItsOnScreenSize`]

**Goal:** the grid, camera interaction and Frame Selected follow the active
layer (DESIGN 5, 6.3).

**Deliverables:**
- `render_grid_overlay()` uses the active layer's view; line decimation by
  powers of two below `kMinGridPixels` (4).
- Pan and wheel/drag zoom anchored to the active layer's scale (`1` for a
  screen-space layer).
- Frame Selected centres `camera = p` and fits zoom using the object's
  on-screen size on its layer.
- Scene bar shows the active layer's name and distance next to "Show Grid".

**Tests:** `RenderViewportTest.GridSpacingScalesWithActiveLayerDistance`;
`RenderViewportTest.GridDecimatesBelowMinimumPixelSpacing`;
`RenderViewportTest.GridOnScreenSpaceLayerIgnoresCamera`;
`GizmoTest.PanKeepsActiveLayerUnderCursor`;
`GizmoTest.WheelZoomKeepsActiveLayerPointUnderCursor`;
`EditorShell.SceneBarShowsActiveLayerDistance`;
one Frame Selected case on a far layer.

## Step 8: Demo, docs and real-app verification [done, deviated: verified by hand-driven screenshots of the native `web_deferred` editor (Node Playwright: a 150 px pan moved `L` 150 px, `Far` 50 px, `Near` 250 px, `Hud` 0 px; grid cells follow the active layer); no committed e2e test, `sdl3_gpu`/`sdl3_gl` and the `wasm` preset not run here (no GPU device or emsdk in this environment); `docs/scripting.md` needed no change; the demo's object count, which was already off by one text object, is now exact]

**Goal:** parallax is visible in the demo, verified in the running app, and
documented.

**Deliverables:**
- `app/demo_client.cpp`: give the demo scene a far background layer, a near
  foreground layer and a screen-space sky layer.
- Verify in the real app with automation (`CLAUDE.md`, "Automation"):
  screenshots before/after moving the camera in the Scene and Game views
  (`web_deferred`, and `sdl3_gpu`/`sdl3_gl` where a device is available),
  showing layers moving by different amounts and the active layer's grid.
  Add an e2e regression test if the automation harness supports it here.
- Update `spec/04_scene_graph/DESIGN.md` (layer fields),
  `spec/06_viewport/DESIGN.md` (camera fields are reference-plane),
  `spec/07_rendering/DESIGN.md` (per-layer views, light projection),
  `spec/09_editor/DESIGN.md` and `spec/21_editor_ux/DESIGN.md` (active
  layer, grid, pan/zoom, layer Inspector); a README iteration paragraph;
  `docs/scripting.md` if it lists `Layer` members; set this project's
  `spec/INDEX.md` status.

**Tests:** full native suite and `wasm` preset suites green; the
automation screenshots show the expected motion.

## Completion Criteria

- Moving the camera in the Scene view or through a `camera_component` in
  the Game view moves each layer by `1 / camera_distance` of the motion, and
  screen-space layers not at all, under both Forward and Deferred.
- A scene with every layer at distance 1 and not screen-space produces the
  same output, picking, snapping and lighting as before this project; all
  pre-existing tests pass unmodified.
- The editor grid shows `kGridSize` cells of the active layer; move snap,
  gizmo deltas, pan and zoom are in the active (selected object's) layer's
  units.
- Layers' `"camera_distance"` and `"screen_space"` are persisted, editable
  in the Inspector with undo, and reachable over RMI, from scripts and
  through the C ABI.
- No world-to-screen formula exists outside `view_2d`.
- The touched subsystem `DESIGN.md`s, README and `spec/INDEX.md` are
  updated.
