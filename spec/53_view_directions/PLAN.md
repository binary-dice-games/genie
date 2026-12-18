# 53_view_directions -- implementation plan

Implements [DESIGN.md](DESIGN.md). Section references ("DESIGN 3.3") point
into that document.

**Ordering.** Follow the steps in order. Every step keeps the native build,
the `wasm` preset and existing tests green; rendering steps land on both
`sdl3_gpu` and `sdl3_gl`. A scene with `North` views and no volume map renders
as before throughout. Update this plan before diverging and tag each step's
result (`[done]`, `[done, deviated: ...]`). Do not run the full ctest (GUI
abort dialogs) and keep build parallelism low.

## Step 1: heading in `view_2d` [done, deviated: added `view_transform()`,
`facing_north()`, `turn_rect()` and `depth_at()`; drawing and picking turn each
object into view space and use a north view]

**Goal:** one rotated projection, tested as pure math (DESIGN 3.1).

**Deliverables:** `view_heading`, `view_2d::heading`, rotated `to_screen`,
`to_clip`, `to_world`, `depth`, upright mappings, `visible_rect`,
`is_identity()`; `layer_view()` behaviour for parallax and screen-space layers.

**Tests:** `src/math/tests/test_view_2d.cpp` as in DESIGN 8.

## Step 2: turned Game view [done, deviated: the lit-brightness test is a GL
normal-target test plus a vertex encoding test; screenshots checked by hand.
World-space UI widget picking does not follow a turned view]

**Goal:** a camera with `"view_direction"` draws, sorts, lights and picks
correctly (DESIGN 3.2), with planar maps.

**Deliverables:** camera field; renderer branches moved to `is_identity()`;
normal axis swap in both geometry shaders; lights, spot angles, occluders,
shadow cards, particles and text in view space; view-space sort points;
picking; audio panning; `genie.camera.direction`, `view_to_world`,
`world_to_view`; stamp floor centre on turned `Upright` planar maps.

**Tests:** mock-renderer vertex and sort order tests per direction; a lit
normal-mapped floor gives the same brightness in all four; screenshots of
`scenes/tilemap_perspective.scene` in four directions on both backends.

## Step 3: turned Scene view [done, deviated: the direction control is a menu
button in the Scene bar; the compass shows only in a turned view; no gizmo test
for undo beyond the direction setting not being tracked]

**Goal:** the editor works in every direction.

**Deliverables:** `editor_manager::view_direction`, toolbar control, keys,
compass; grid, gizmos, outlines, snapping, nav overlay, sketch layers, light
gizmos and click selection follow the heading; MCP view and screenshot tools
report and accept it.

**Tests:** editor tests for picking and gizmo drag in a turned view; state is
not undo tracked.

## Step 4: volume storage [done, deviated: chunk entries are read by their own
length, so changing the raw flag loses nothing; the undo of `make_volume` is a
`restore_storage` method taking `storage_snapshot()`]

**Goal:** tilemaps hold faces (DESIGN 3.3, 3.4).

**Deliverables:** `tile_face`, `"volume"`, `"wall_thickness"`, five-word chunk
header, face and level arguments on methods, `world_to_edge()`, mirrored bit, pages,
`make_volume()` and its undoable command.

**Tests:** component tests of DESIGN 8, including byte-identical planar saves.

## Step 5: drawing, sorting and picking faces [done]

**Goal:** walls are visible as DESIGN 2 describes (DESIGN 3.5, 3.6).

**Deliverables:** face geometry in `tilemap_draw`, face sort entries and the
row ordering in `sort_cells()`, culling padded by wall height, face picking.

**Tests:** the render tests of DESIGN 8; screenshots on both backends.

## Step 6: painting walls [done]

**Goal:** a user can build a house in the editor (DESIGN 4).

**Deliverables:** Floor/Wall selector, per-view edge targeting, ghost preview,
brush, rectangle, stamp (rows on successive levels), erase, pick, side-wall overlay, Make Volume button,
create entry, `paint_tiles` face argument.

**Tests:** editor tests: each view writes the slot in DESIGN 4's table; one
stroke is one undo step; a three-row stamp writes levels 0, 1 and 2.

## Step 7: collision and navigation [done, deviated: wall strips are grown by
the exact agent radius; sideview walk and fall edges ignore walls (volume maps
are ground maps); the overlay outlines the strips]

**Goal:** walls block (DESIGN 3.7).

**Deliverables:** merged wall strips in `tilemap_collision`; blocked edges in
`nav_grid`, `nav_manager` bake and overlay.

**Tests:** physics and nav tests of DESIGN 8.

## Step 8: shadows and occlusion [done, deviated: one card per wall face
(stacked cards join into the column's shadow and keep their silhouettes);
side walls are not shadow receivers]

**Goal:** walls of both axes cast and block light (DESIGN 3.7).

**Deliverables:** segment cards in the shadow pass; wall segments in
`tilemap_occluder`.

**Tests:** shadow and occlusion tests for a Y wall; lit screenshots.

## Step 9: docs and demo [done, deviated: the offscreen `demo_scene_*` smoke
tests cannot run on this Windows machine, so the two scenes were run by hand]

**Deliverables:** `docs/perspective.md`, `docs/tilemaps.md`, README feature
line, a demo scene with a room seen from four directions; update the
`DESIGN.md` of specs 27, 30 and 49 and `spec/INDEX.md`.

**Tests:** demo screenshot test in all four directions.

## Step 10: top faces and zero thickness [done]

**Goal:** walls have no thickness; thick walls are built from faces with a
painted top (DESIGN 4.1).

**Deliverables:** Side Walls overlay off by default; Level control; floor faces
above level 0 painted, drawn, ordered and picked.

**Tests:** draw order of a top face against its block's walls; render of an
elevated floor; editor painting on a level with undo.

## Step 11: one-sided faces per block [done]

**Goal:** a face is one side of a block, addressed by cell, level and
`north`/`east`/`south`/`west`/floor (DESIGN 3.3); replaces the `wall_x`,
`wall_y` line slots of steps 2-8.

**Deliverables:** face enum and names, conversion of mirrored faces on load,
back faces culled and not picked, painting the face turned to the viewer,
collision and occlusion merged per line, two-sided walls in the demo scene.

**Tests:** face names, load conversion, render of faces turned to and away
from the camera, editor painting in all four views.

## Completion criteria

- A room with X and Y walls can be painted by switching the editor's view.
- In a `North` perspective Game view the Y walls appear joined to the X walls
  and floor, with no gaps.
- Characters are blocked by, path around and sort correctly against walls.
- Existing scenes are unchanged.
