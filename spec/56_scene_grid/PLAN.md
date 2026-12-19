# 56_scene_grid — implementation plan

Implements [DESIGN.md](DESIGN.md). Follow the steps in order; update this
plan before diverging and tag each step's result.

**Ordering.** Every step keeps the native build and the existing tests green
and lands rendering changes on `sdl3_gpu` and `sdl3_gl`. Steps 1-7 convert
old content on load, so saved scenes keep working between steps; step 8
resaves the content and removes the converters. Do not run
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

## Step 5: `TileSpriteComponent` [done: `tile_sprite_component` is a C++
and bison subclass of `tilemap_component`/`TilemapComponent` (fields,
methods and tools inherited), reported to `"TilemapComponent"` lookups
through the new `component::alias_class()` (`object::find_component()`,
`layer::for_each_component()`), so the renderer, tile tools, occluders and
vision see it; `tilemap_component::tile_sprite()` tells them apart. It is
never snapped or a volume map; `"ground_orientation"` is gone. Its
`"sort_per_tile"` defaults to off: one card on the bottom edge of its tiles,
sorted and billboarded about that edge's middle (`tile_floor_y()`,
`tile_floor_point()`, `sort_point()`); on, each tile stands on its own row
as an `Upright` map did. `migrate_scene_document()` and the new
`migrate_prefab_document()` turn an `Upright` planar map into a tile sprite
with `"sort_per_tile"` on, so converted demo scenes render the same.
`physics_manager` adds its collision to the object's body, else to its own
static body at the pose in its slice's world; navigation bakes only static
ones. Deviations: no `tile_grid` base (the name is taken by the grid
struct; subclassing shares everything without one); Make Volume no longer
turns upright tiles into `south` faces (a tile sprite is never a volume, so
the conversion has no input)]

**Goal:** upright tile art that moves freely (DESIGN 3.5).

**Deliverables:** the shared `tile_grid` base for tile storage, tileset,
pages, playback, color and mirroring; `TileSpriteComponent` drawn as one
upright card, sorted by its floor pivot, collision on the object's rigidbody
or a static body at its pose in its slice's world; tile tools edit it; an
`Upright` planar `TilemapComponent` loads as one; `"ground_orientation"`
removed from `TilemapComponent`.

**Tests:** a tile sprite on a moving rigidbody keeps its collision with it;
an old `Upright` map loads as a tile sprite and draws the same.

## Step 6: one space [done: `"space"`, `"nav_mode"` and
`scene::volume_space()` removed; physics keeps a world per level and
navigation bakes levels in every floor-plane scene; navigation's graph
follows `"physics_plane"`. `migrate_scene_document()` erases both fields and
reports an old planar `Sideview` scene, which `from_scene_json()` converts
with `convert_side_scroller()` (the former Make Volume Scene, one-way, no
undo), resolving tilesets from the resource directory in `scene::load()`
for the cell height. Every other planar scene loads in the floor plane at
`z = 0`. The renderer always lifts by height and lets the Scene view pick
`Top` or `Side` without a prompt; the tile palette offers faces on every
flat orthogonal map (not on tile sprites). Make Volume Scene, its prompt and
the flat-scene Side prompt are removed. Demo screenshots differ only by
animation phase. Deviation: a planar platformer that used `Topdown` nav
(the demo's `tilemap_platformer`) stays in the floor plane, where Box2D
gravity still pulls along +y, so it plays as before; converting it would
break its scripts' `position.y`]

**Goal:** every scene is the 3D grid (DESIGN 3.6).

**Deliverables:** `"space"` and `"nav_mode"` removed; a planar side-scroller
loads through 55's Make Volume Scene conversion (`"physics_plane":
Vertical`); planar-only code paths in physics, navigation and rendering
removed; the Make Volume Scene command removed.

**Tests:** existing planar top-down and side-scroller tests pass through the
volume paths; demo screenshots unchanged on both backends.

## Step 7: docs and other specs [done: docs/tilemaps.md (tile sprites,
levels and set-up without `"space"`), docs/perspective.md, docs/shadows.md,
docs/scripting.md and the README's sorting and side-view lines; the
`DESIGN.md` of 04 (pose `(x, y, z)`), 27 (no `Depth` mode in the API,
invariants or editor), 53 (upright maps are tile sprites), 54 (height `z`,
`"cell_size"`, the slice rule) and 55 (one space, the load-time
side-scroller conversion) describe the current fields, keeping notes on
what they first introduced. Beyond the list: short notes in 17
(`"nav_mode"`), 25 and 28 (pose `"depth"`), 30, 33 and 49
(`"ground_orientation"` on tilemaps); `spec/INDEX.md`]

**Deliverables:** `docs/tilemaps.md`, `docs/perspective.md`,
`docs/scripting.md`, README feature lines; the `DESIGN.md` of 04, 27, 53,
54 and 55 lose `"space"`, `"level_height"`, `"elevation"` and `"depth"`;
`spec/INDEX.md`.

## Step 8: resave content, remove the converters [done: every demo scene
and prefab under `projects/demo/assets` resaved through the step 1-6
converters; `scene_migrate` and `volume_convert` deleted along with their
calls in `from_scene_json`, `from_prefab_json`, `scene::load`,
`layer::link_objects` and `object::add_child`, and their tests. A 2-float
position field still reads `z = 0`; 2-component script, MCP and network
writes still keep z (API features, not file compatibility)]

**Goal:** no backward compatibility: sources hold only the new form and
loaders read only it (DESIGN section 6).

**Deliverables:** resaved `projects/demo/assets/scenes/*.scene` and
`prefabs/*.prefab`; the converter sources and their tests removed; DESIGN
3.2, 3.6, 3.7, 5, 6 and 10 and docs/tilemaps.md describe a one-time
conversion.

**Tests:** every unit suite and the demo test binaries (which rebake) pass;
demo screenshots unchanged on both backends.

## Completion criteria

- Every map of a scene agrees on cells, levels and rows; physics and
  navigation slices come from one rule.
- Every object has one `(x, y, z)` position; no `"elevation"`, `"depth"`
  or `"space"` field remains.
- The resaved demo scenes draw, collide and navigate as before.
