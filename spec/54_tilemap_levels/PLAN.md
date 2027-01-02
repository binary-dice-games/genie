# 54_tilemap_levels -- implementation plan

Implements [DESIGN.md](DESIGN.md); starts after
[../53_view_directions/PLAN.md](../53_view_directions/PLAN.md) is complete.

**Ordering.** Follow the steps in order. Every step keeps the native build,
the `wasm` preset and existing tests green; rendering steps land on both
`sdl3_gpu` and `sdl3_gl`. A scene using only level 0 behaves as after project
53 throughout. Update this plan before diverging and tag each step's result.
Do not run the full ctest (GUI abort dialogs) and keep build parallelism low.

## Step 1: levels, ramps and height data [done: ramp faces, run
detection, `floor_height_at()` and the one-floor-or-ramp rule, with tests;
`"level_height"` and `"elevation"` came with spec 55 and became the scene
`"cell_size"` and pose `z` in spec/56_scene_grid, whose `height_of()` (the sum
of `z` up the parent chain) is the effective height]

**Goal:** the data model (DESIGN 2, 3.1, 3.2).

**Deliverables:** level and ramp faces in `TilemapComponent`, run detection
and `floor_height_at()` as pure functions, the scene grid's cell
(`"cell_size"`), pose `z` and `height_of()` (spec/56_scene_grid 3.1, 3.2).

**Tests:** component tests of DESIGN 8, save and load round trip.

## Step 2: drawing levels [partly done: ramp geometry and order (level-0
ramps as ground) on both backends through the shared wall quads; storeys,
culling, tint and level visibility not done]

**Goal:** storeys and ramps are visible and ordered (DESIGN 3.3).

**Deliverables:** storey detection, elevated floor and ramp geometry, camera height, level and
row ordering, `"level_cull"`, the `"level_visibility"` tile property (tileset
asset, `.meta` and baked form, Tileset editor), whole-stamp storeys, `"lower_level_tint"`, covered culling, object,
particle and text height (pose `z`, placed in a storey by
`scene::slice_of()`), culling rects, picking.

**Tests:** render tests of DESIGN 8; screenshots, ortho and perspective, in
two view directions.

## Step 3: editing levels [partly done: Ramp face with a "Rises toward"
side, one-step undo of a ramp replacing a floor, uphill arrows on ramps in a
flat Scene view, `paint_tiles` ramp faces; the Rise setting not done]

**Goal:** a two-storey house with stairs can be built (DESIGN 4).

**Deliverables:** level control, tint and hide, painting per level,
ramp tool with rise, object placement and picking per level, `paint_tiles` level argument.

**Tests:** editor tests: paint, undo and redo per level; a staircase of several
levels.

## Step 4: collision and the floor agent [partly done, deviated: one Box2D
world per level instead of filter bits (DESIGN D4), also a world per depth
row of vertical-plane scenes; per-level floor and wall collision, ramp side
guards in both levels' worlds, `ray_cast` level, `FloorAgentComponent` and
`on_level_changed` done; an agent on a ramp is simulated in both levels'
worlds (companion body); drops fall under the scene's `"gravity"` with
`on_falling`/`on_landed`; ledge guards, replication checks and the camera as a
child not done]

**Goal:** the player walks between floors (DESIGN 3.2, 3.4).

**Deliverables:** one physics world per level, level-aware static colliders,
ledge and ramp guards, `ray_cast` level, `FloorAgentComponent`,
`on_level_changed`, replication of the height (pose `z`, replicated since
spec/56_scene_grid), camera following as a child.

**Tests:** agent and physics tests of DESIGN 8; a replica shows the same
level as its owner.

## Step 5: navigation [done, deviated: one grid with a `level` per cell (a
navigation volume) instead of separate grids, with drops (`allow_drops`) and
flight between levels added; static bodies, terrain, dynamic obstacles,
blocking floors and walls per level; the nav mesh window still queries level
0; MCP has no pathfinding tool]

**Goal:** paths cross floors (DESIGN 3.5).

**Deliverables:** level in nav coordinates, floor-driven walkability, ramp
links, `find_path` level arguments, `find_path_3d`, overlay, nav mesh window
using the endpoints' levels, MCP and script signatures.

**Tests:** navigation tests of DESIGN 8; existing single-level paths
unchanged.

## Step 6: lighting per level [done but for shadows, deviated: the height goes
in the facing target that was there; a light belongs to the storey under it and
only that level's occluders block it, so there is no `"all_levels"`; light
reaches lower levels; vision follows the same rule. Height-based shadows still
fall on level 0]

**Goal:** raised floors are lit correctly and light stays on its level
(DESIGN 3.6).

**Deliverables:** the G-buffer level and height target on both backends and
the GLES profile (record the chosen format here), a light's height from its
`z` above its storey's floor plus its floor pivot (spec/56_scene_grid 3.7),
light `"all_levels"`, level-filtered occluders, shadows and vision, each
level taken by `scene::slice_of()`.

**Tests:** lit screenshots of an upper floor on both backends and `wasm`; no
leak between levels.

## Step 7: docs and demo

**Deliverables:** `docs/tilemaps.md`, `docs/perspective.md`,
`docs/scripting.md`, README feature line, a demo scene with a two-storey house,
stairs and a controllable character; update the `DESIGN.md` of specs 11, 17,
30 and 49 and `spec/INDEX.md`.

**Tests:** a scripted run walks the demo character upstairs and back and
checks its level and screenshot.

## Completion criteria

- Floors and walls on several levels paint in the editor and show in
  perspective.
- Without perspective the camera shows its level and those below.
- The player and pathfinding move between floors by ramps only.
- Level 0 scenes are unchanged.
