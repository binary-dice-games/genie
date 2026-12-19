# 56_scene_grid — implementation plan

Implements [DESIGN.md](DESIGN.md). Follow the steps in order; update this
plan before diverging and tag each step's result.

**Ordering.** Every step keeps the native build and the existing tests green
and lands rendering changes on `sdl3_gpu` and `sdl3_gl`. Each step converts
old content on load, so saved scenes keep working between steps. Do not run
the full ctest (GUI abort dialogs); run the affected test binaries and keep
build parallelism low.

## Step 1: the scene grid and one slice rule [done: `"cell_size"` with
`level_height` migrated on load (`scene_migrate`), `grid_index()`,
`scene::cell_of()`/`slice_of()`/`depth_coordinate()` and their bison
methods; physics, navigation, occluders and side-view focus rows use the
rule. Deviation: the floor agent keeps its nearest-level surface search, only
the slice placing its body changed, so its ramp still switches worlds at the
top end; existing physics and navigation tests needed no change]

**Goal:** one cubic grid per scene and one way to compute a slice
(DESIGN 3.1, 3.3).

**Deliverables:** `Scene."cell_size"` (default 32) read in place of
`"level_height"`, which loads into it; `scene::cell_size()`, `cell_of()` and
`slice_of(object)` (bison methods `cell_of`, `slice_of`); physics, navigation,
renderer culling and lighting, audio and occluders take an object's level
or row from `slice_of()` (`floor(depth coordinate / cell + 1e-4)`) instead of
`floor(elevation + 0.5)` or `floor(y / level_height)`.

**Tests:** `cell_of` and `slice_of` at level and row boundaries in both
physics planes; an object exactly on a floor stays on its level; an old
scene with `"level_height"` loads as `"cell_size"`; physics and navigation
tests updated for the ramp switching at its top end.

## Step 2: snapping maps and subdivided cells [done: `layer::owning_scene()`,
`"cell_divisions"` (0 = from the authored cell), `divisions()`,
`grid_origin()`, `grid_level()`, `grid_elevation()`, `placed_elevation()`;
the map's cell size and world/draw transforms are snapped, so drawing,
collision, navigation, occluders and picking follow. Deviations: an old
`"cell_size"` is kept as the divisions hint instead of being converted on
load; volume maps always use one division (ramps and levels stay whole), so
the subdivided-ramp warning is not needed; isometric and hex maps keep their
rounded level but do not snap their depth row in the vertical plane. Tests
with 1, 10 and 20 unit maps set their scene's cell to match]

**Goal:** every tilemap's cells are on the scene lattice (DESIGN 3.4).

**Deliverables:** `TilemapComponent."cell_divisions"` (1..8) and
`grid_origin()`; an orthogonal map's cell is the scene cell divided by it,
its origin the world position rounded to that lattice; drawing, collision,
navigation, occluders and picking use the snapped origin and lattice cell;
an old orthogonal map's `"cell_size"` loads as divisions; rotation and scale
of a snapped map ignored with one warning; ramps on subdivided maps ignored
with one warning; each map cell's slice is that of its containing scene
cell. Isometric and hex maps snap only their depth coordinate.

**Tests:** two maps, one offset by a fraction of a cell, share cells,
physics world and nav cells; a 16 px map on a 32 px grid collides in the
same world as a 32 px map; moving a map's position by less than half a map
cell does not move its tiles.

## Step 3: (x, y, z) positions [done: `vec3` (src/math/vec3.hpp);
`pose_component::position()` as `vec3`, `set_position(x, y[, z])`, `set_z()`,
`z()`; `height_of()` (the sum of z) replaces `elevation_of()` in physics,
the floor agent, navigation, occluders, renderer, audio, editor gizmo and
prefab drop; loading folds `"elevation"` into z on attach; the replicator,
MCP tools, prefab instantiation (`std::array<float, 3>`), reparenting,
animation blending, the script bridge and `read_vec2_or()` carry or tolerate
z; demo scripts that mixed `vec3` with `vec2` use `.xy`. Deviations:
rotation and scale stay in `(x, y)` in both planes and there is no
`world_position()` (DESIGN 3.2); demo content is converted on load, not
rewritten, so `tools/demo_content` is unchanged; save slots convert through
the same attach path and have no test of their own]

**Goal:** `"position"` is a `vec3` in world units; `"elevation"` is gone
(DESIGN 3.2).

**Deliverables:** `vec3` type and field view; `pose_component::position()`
as `vec3`, `set_position(x, y, z = 0)`, `world_position()`; z summed along
the parent chain and rotation/scale in the physics plane; loaders accept
2-component positions and fold `"elevation"` (`z = e * cell_size`) into z;
every reader of elevation (physics, floor agent, navigation, renderer,
audio, editor, net replication and interpolation, prediction, scripts, MCP,
animation tracks, prefab overrides, persistence) uses z; demo content and
`tools/demo_content` write 3-component positions.

**Tests:** pose round trip and child world position in both planes; old
scenes, prefabs and save slots convert; replication and interpolation of z;
script `pose.position` and `set_position` with and without z.

## Step 4: dropping `"depth"` and the `Depth` sort mode [done: pose
`"depth"` and `depth()` removed; `sort_mode` is `Index`, `YSort` or `Axis`,
default `Index`; `migrate_scene_document()` turns a `Depth` layer (or one
with no `"sort_mode"`, the old default) into `Index`, ranking each sibling
list's depths into `"sort_order"` (the most common depth is 0, so content
that never set depth is unchanged), and erases every pose depth; prefabs and
save slots lose theirs on attach. The TMX and Aseprite importers write no
depth (a prefab's Tiled layers keep their order by sibling order). The sort
point marker shows in every mode. Deviation: an object whose depth put it
behind its parent, or interleaved it with another group's children, now
draws in its group's place: `Index` orders whole groups]

**Goal:** no depth field (DESIGN 3.7).

**Deliverables:** `"depth"` and `sort_mode: Depth` removed; a `Depth` layer
loads as `Index` with `"sort_order"` from the rank of `-depth` among
siblings; other `"depth"` values dropped; editor, MCP, scripts and docs
updated.

**Tests:** a `Depth` layer's draw order is unchanged after loading;
`"depth"` is not saved.

## Step 5: `TileSpriteComponent`

**Goal:** upright tile art that moves freely (DESIGN 3.5).

**Deliverables:** the shared `tile_grid` base for tile storage, tileset,
pages, playback, color and mirroring; `TileSpriteComponent` drawn as one
upright card, sorted by its floor pivot, collision on the object's rigidbody
or a static body at its pose in its slice's world; tile tools edit it; an
`Upright` planar `TilemapComponent` loads as one; `"ground_orientation"`
removed from `TilemapComponent`.

**Tests:** a tile sprite on a moving rigidbody keeps its collision with it;
an old `Upright` map loads as a tile sprite and draws the same.

## Step 6: one space

**Goal:** every scene is the 3D grid (DESIGN 3.6).

**Deliverables:** `"space"` and `"nav_mode"` removed; a planar side-scroller
loads through 55's Make Volume Scene conversion (`"physics_plane":
Vertical`); planar-only code paths in physics, navigation and rendering
removed; the Make Volume Scene command removed.

**Tests:** existing planar top-down and side-scroller tests pass through the
volume paths; demo screenshots unchanged on both backends.

## Step 7: docs and other specs

**Deliverables:** `docs/tilemaps.md`, `docs/perspective.md`,
`docs/scripting.md`, README feature lines; the `DESIGN.md` of 04, 27, 53,
54 and 55 lose `"space"`, `"level_height"`, `"elevation"` and `"depth"`;
`spec/INDEX.md`.

## Completion criteria

- Every map of a scene agrees on cells, levels and rows; physics and
  navigation slices come from one rule.
- Every object has one `(x, y, z)` position; no `"elevation"`, `"depth"`
  or `"space"` field remains.
- Existing scenes load, draw, collide and navigate as before.
