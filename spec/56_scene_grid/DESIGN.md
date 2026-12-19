# 56_scene_grid — one scene grid and (x, y, z) positions

Status: implemented (all steps of [PLAN.md](PLAN.md): the scene grid, one
slice rule, snapped and subdivided maps, (x, y, z) positions, no depth
field or `Depth` sort mode, `TileSpriteComponent`, one space, docs).

Builds on [../53_view_directions/DESIGN.md](../53_view_directions/DESIGN.md)
(volume maps, faces), [../54_tilemap_levels/DESIGN.md](../54_tilemap_levels/DESIGN.md)
(levels, ramps, one physics world per level),
[../55_side_view/DESIGN.md](../55_side_view/DESIGN.md) (one 3D grid, two
pitches, physics plane), [../27_sprite_sorting/DESIGN.md](../27_sprite_sorting/DESIGN.md)
and [../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md). Project-wide
decisions: [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

## 1. Purpose and scope

Physics (54 D4, 55 3.4) and navigation (54 3.5) are per scene: one Box2D
world per **slice** (a level in the `Floor` plane, a depth row in the
`Vertical` plane) and one navigation volume. Today nothing makes the maps of
a scene agree on those slices:

- each map has its own `"cell_size"` and a free float position, so two maps
  can put their floors half a level apart, and only a warning fires when a
  volume map's cell height differs from the scene's `"level_height"`;
- a map's level is its object's rounded `"elevation"` (in levels), but its
  depth rows come from `floor(world y / level_height)` of each row's centre:
  two rules, and an offset map can land its rows in neighbouring worlds;
- objects carry a 2D `"position"`, an `"elevation"` in levels and a
  `"depth"` that is a sort key (documented, wrongly, as a light height
  too), so the same idea (where
  along the third axis) has three fields and three units.

This project makes the grid a scene property, snaps every map's cells onto
it, and gives every object one `(x, y, z)` position in world units, the same
in every view.

In scope: the scene grid; snapping map cells; `(x, y, z)` poses replacing
`"elevation"` and `"depth"`; the slice rule for objects, tiles and lights;
subdivided map cells; `TileSpriteComponent` for upright tile art that moves
freely; removing `"space"` (every scene is a 3D grid) and the `Depth` sort
mode; converting the existing demo scenes and prefabs once.

Not in scope: free rotation in 3D, moving maps (platforms, lifts), new view
pitches, isometric or hex maps on the grid's levels beyond their slice.

Owns or changes: `src/scene` (scene, pose, tilemap_*, new
`tile_sprite_component`, sort_order, layer, scene_codec, prefab_codec, floor agent, camera, light),
`src/math` (vec3 field view, `view_2d` inputs), `src/physics`,
`src/navigation`, `src/imgui` and `src/render` (projection inputs, lighting),
`src/audio`, `src/net`, `src/scripting`, `src/editor` (gizmo, Inspector,
snapping), `src/mcp`, `src/toolchains/scene_toolchain`, demo content and
`tools/demo_content`, `docs/`.

## 2. Design goals

1. **One grid per scene.** Every map's cells are cells of the scene grid, so
   a cell, a level and a depth row mean the same thing for every map,
   physics world and navigation cell.
2. **One position.** An object is at `(x, y, z)` in world units. Top views
   show the XY plane (z toward the viewer), side views the XZ plane (y toward
   the viewer, -y farther). No other field says where an object is.
3. **One slice rule** for objects, tiles and lights, used by physics,
   navigation, culling, lighting and picking alike.
4. **Authored values are kept.** Snapping decides which cells a map
   occupies; the map's float position is stored as authored.
5. **Existing scenes behave as before**, converted once (section 6).

## 3. Key abstractions

### 3.1 The scene grid

`Scene` field `"cell_size"` (`float`, world units, default 32): the edge of
the grid's cubic cell. It replaces `"level_height"` (55 section 2 already
requires cubes). The grid's origin is world `(0, 0, 0)`; cell `(i, j, k)`
spans `[i, i+1] x [j, j+1] x [k, k+1]` cells. `k` is the level (54), `j` the
depth row (55). Levels and rows are signed (-256..255, 55 section 3.4).

`scene::cell_of(vec3)` returns `floor(p / cell_size)` per axis;
`scene::cell_origin(int3)` its corner. `"nav_grid_cell_size"` stays an
in-plane resolution and must divide `"cell_size"` (warning otherwise); nav
levels and rows are grid slices.

### 3.2 Positions

`PoseComponent."position"` becomes a `vec3` (one vector field, 01 "Vector-
valued fields"). `"elevation"` and `"depth"` are removed.

- `x` sideways, `y` depth on the floor (south +y), `z` height: 55 section 2,
  now in world units for every axis (an elevation of `e` levels is
  `z = e * cell_size`).
- **Rotation and scale act in `(x, y)`** in both physics planes, as before
  this project: `world_transform()` stays the 2D transform of `(x, y)`, and
  z only translates. A child's height is the sum of `z` along its parent
  chain, `height_of(obj)` (object.hpp). Turning `(x, z)` in the `Vertical`
  plane was planned but dropped: Box2D in that plane already maps height to
  its own axis (physics_manager's `plane_transform()`), and no content
  rotates a parent there.
- `pose_component::position()` returns `vec3` (an older 2-float field reads
  `z = 0`); `set_position(x, y)` keeps z and `set_position(x, y, z)` sets it;
  `set_z()` and `z()` reach the height alone. The bison method takes an
  optional `"z"`, so scripts, MCP and undo records may give two or three
  components.
- **Two-component writes keep z.** A script assigning a `vec2` to the
  3-float position keeps z (the setter, or the bridge's conversion for a
  loaded field); MCP `set_transform`/`create_object` take `[x, y]` or
  `[x, y, z]`; replication sends all three; an animation key of `[x, y]`
  blends against a `[x, y, z]` rest value on the shared components only;
  `read_vec2_or()` reads the `(x, y)` of a longer vector.
- **Reading** a 2-float position field (a raw field write) gives `z = 0`.
  Old-format files are not read (section 6).

### 3.3 Slices

A **slice** is one layer of cells across the physics plane: the level `k`
in `Floor`, the depth row `j` in `Vertical`. The coordinate across the plane
is the **depth coordinate**: `z` in `Floor`, `y` in `Vertical`. A top-down
game is seen in `Top` and a side-scroller in `Side`, so it is the axis toward
the viewer; when a scene is looked at in the other pitch (55 allows it), the
physics plane, not the view, still picks the axis.

| Thing | Its slice |
|---|---|
| Tile | the depth index of its scene cell (3.4) |
| Sprite, light, body, trigger, any object | `floor(depth coordinate / cell_size + 1e-4)` of its world position |

An object on the floor of level `k` is at `z = k * cell_size` and so on
level `k`; it stays there while it rises less than a cell above it. An object
in depth row `j` has `y` in `[j, j + 1)` cells. The tolerance keeps an object
standing exactly on a floor from dropping a slice through rounding. Its slice
places everything the object has: its collision (Box2D world), its
navigation slice, its storey for culling and the occluders it meets. No
system reads a slice any other way. `FloorAgentComponent` writes `z`.

On a ramp from level `k` to `k + 1` an object is on level `k` until it
reaches the top end, where the agent sets `z` to the upper floor (54 said it
changed worlds halfway up; the ramp's side guards are in both worlds, so
either point works).

### 3.4 Snapping maps

`TilemapComponent` is always on the scene grid. Its cell is the scene cell
divided by `"cell_divisions"` (`int32_t`, 1..8; default 0 picks it from the
map's old `"cell_size"`, now only a hint, or the tileset's tile height), the
same on all three axes, so 16 px detail tiles sit on a 32 px grid with `2`.
Volume maps always use 1. A map is placed by its **grid origin**, its world
position rounded to the nearest point of that finer lattice (ties away from
zero). The float position is saved and edited as authored; drawing,
collision, navigation, occlusion and picking use only the origin, so moving
the position smoothly moves the tiles one map cell at a time.

| Map | Map cell `(i, j)` / face `(i, j, level)` |
|---|---|
| Volume (53) | origin `+ (i, j, level)` map cells |
| Orthogonal, not volume | the floor face of origin `+ (i, j, 0)`: a volume map with floors only |
| Isometric, hex | their own cell size in the XY plane; only the depth coordinate snaps (Floor: z to a level; Vertical: y to a row) |

- Each map cell belongs to the scene cell that contains it, which gives its
  slice (3.3), collision world and the nav cells it opens or blocks. Only
  flat maps subdivide: a volume map's faces and ramps are whole levels (54
  3.1), so its divisions are always 1 and its level is its origin's.
- A map reaches the scene through its layer (`layer::owning_scene()`, set
  whenever the scene adds or iterates the layer); a detached map keeps its
  authored cell and transform.
- `"ground_orientation"` leaves `TilemapComponent`: a map is ground and
  walls; upright tile art that moves or stands as a prop is a
  `TileSpriteComponent` (3.5). Rotation and scale of a map's object are
  ignored with one warning (53 already refused them on volume maps).
  `"flip_x"`/`"flip_y"` mirror within the map's bounds, so cells stay on the
  grid.
- `tilemap_component::grid_origin(const scene&)` returns the origin in map
  cells; `cell_to_world()` and `world_to_cell()` work in map cells on the
  scene lattice. `row_slice(row)` gives the depth row of a map row (the
  scene cell holding its centre); physics, navigation and occluders place a
  volume map's rows in a `Vertical` scene with it, and objects with
  `scene::slice_of()`.
- Two maps may fill the same scene cell. Collision and navigation take the
  union; drawing orders them by layer order, then map order.

### 3.5 Tile sprites

`TileSpriteComponent` (new, `"genie"`, parent `TilemapComponent`) draws a
small grid of tileset tiles upright at its object's pose, like a
`SpriteComponent`: trees, houses' facades as props, walls, and characters or
vehicles built from tiles. It is never snapped; it moves smoothly with its
`(x, y, z)` and takes its slice from its depth coordinate like any object
(3.3).

- It is a subclass of `TilemapComponent` in bison and C++
  (`tile_sprite_component`), so it has the same tile storage, tileset, pages
  and playback (45), color, emissive, mirroring and stamp rules, fields,
  methods and editor tools. Its `component::alias_class()` is
  `"TilemapComponent"`: `object::find_component()` and
  `layer::for_each_component()` return it for that key, so every consumer
  of tilemaps sees it, and `tilemap_component::tile_sprite()` tells it
  apart. Its tile cell is the tileset's tile size, transformed by the whole
  pose (rotation and scale included). It is never a volume map.
- `"sort_per_tile"` off (the default for a new one): it draws and sorts as
  one unit, every tile standing on the bottom edge of its tiles' bounds and
  billboarded about the middle of that edge, which is also its sort point
  (27). On: each tile stands on its own row's bottom edge and sorts alone,
  as an `Upright` planar map did (53 3.3); long walls use it.
- Its tiles' collision shapes are added to the object's rigidbody when it
  has one (so they move with it), otherwise to a static body at its pose,
  in the world of its slice. Its tiles block navigation only when that body
  is static (a dynamic or kinematic one moves away from the bake).
- Rejected: a `tile_grid` base shared by two sibling components. Every field
  and tool would be duplicated or moved, and the name is taken by the grid
  geometry struct; a subclass with an alias shares everything for free.

### 3.6 One space

`"space"` (55 section 2.1) is removed: every scene is the 3D grid, seen in
`Top` or `Side`. Navigation follows `"physics_plane"` (`Vertical`: the
jump/fall graph; `Floor`: the level grid of 54 3.5), and `"nav_mode"` is
removed. A former `Planar` scene became a floor-plane scene with its
content at `z = 0` (section 6). A floor-plane scene keeps Box2D's gravity along +y, so a planar platformer
that never set `Sideview` plays unchanged in the floor plane. The Make
Volume Scene command is gone; the Scene view switches pitch on any scene.

### 3.7 Depth sorting and light height

- `"sort_mode": Depth` (27) is removed. Draw order along the view axis comes
  from the coordinates (54 section 3.3, 55 section 3.3); hand-authored order
  within a slice uses `Index` (now the default) with `"sort_order"`. A
  former `Depth` layer became `Index`: each list of siblings got
  `"sort_order"` from the rank of its depths (larger depth, lower order; the
  most common depth mapped to 0).
- A light takes its slice by the rule of 3.3, like any object. In `Floor`
  its height above the lit floor is its `z` above its storey's floor (54
  3.6) plus its floor pivot height (33, as today); in `Vertical` it lights
  its own depth row, as 55 section 3.6 built. `"depth"` never set a light's
  height in code (only its stale doc comment says so); it is fixed with
  this project.
- Audio uses the listener and source `(x, y, z)`; panning stays screen x.

### 3.8 Editor

- Dragging a map moves its float position smoothly; its tiles jump to the
  nearest lattice point as it goes. No ghost or extra outline is drawn.
- Painting addresses map cells on the scene lattice of the active slice;
  the grid overlay draws scene cells, and map cells when the edited map has
  `"cell_divisions"` above 1.
- The Inspector shows `"position"` as three floats. A tile sprite is edited
  with the tile tools like a map, in its own local grid.

## 4. Data flow

1. Load: `scene_codec`/`prefab_codec` read `"position"` of length 2 or 3 and
   fold old `"elevation"`/`"depth"` in (section 6), once, before components
   see the data. Baked scenes are rebaked with the new form.
2. Each step `physics_manager` assigns every body, trigger and static
   collider to the world of its slice (3.3), tiles by their snapped cell
   (3.4). A slice change rebuilds the body in the new world (54 3.4).
3. `nav_manager` bakes one navigation volume over the scene grid; tile
   floors, walls and ramps open or block nav cells by their snapped cells.
4. The renderer projects `world_position()` with `view_2d` (55 3.1: ground
   point and height); culling and lighting use the same slices.

## 5. Public API contract

| Surface | Change |
|---|---|
| `Scene."cell_size"` | new, `float`, default 32; replaces `"level_height"` |
| `Scene."space"`, `"nav_mode"`, `"level_height"` | removed |
| `PoseComponent."position"` | `vec3`; `set_position(x, y, z = 0)` (bison method, script setter) |
| `PoseComponent."elevation"`, `"depth"`, `set_elevation` | removed |
| `Layer."sort_mode"` | `Index` (default), `YSort`, `Axis`; an unknown value reads as `Index` |
| `Scene.cell_of(x, y, z)`, `Scene.slice_of(object)` | new bison methods |
| `TilemapComponent.grid_origin()` | new bison method, returns `int3` (map cells) |
| `TilemapComponent."cell_divisions"` | new, `int32_t` 0..8, default 0 (from `"cell_size"` or the tile size); `"cell_size"` stays as that hint |
| `TilemapComponent."ground_orientation"` | removed: maps are floors; upright art is a `TileSpriteComponent` |
| `TileSpriteComponent` | new component, subclass of `TilemapComponent` (found by its key); `"sort_per_tile"` default off; collision on the object's body |
| `component::alias_class()` | new virtual: the class key a component also answers to in lookups |
| Scripts | `pose.position` is `(x, y, z)`; `genie.physics.ray_cast(..., level)` and `find_path(..., start_level, end_level)` keep levels; `find_path_3d` returns world `(x, y, z)` |
| Network | `"position"` replicated and interpolated with z |
| MCP | object tools read and write 3-component positions; 2-component input means `z = 0` |

Failure behaviour: a map on a rotated or scaled object logs once and is
snapped ignoring them; an authored cell that does not divide the scene cell
logs once and takes the nearest division; a position field of another length is a load
error naming the object.

## 6. Converting existing content

Content was converted once, when this project landed: the demo scenes and
prefabs were loaded through temporary load-time converters and saved in the
new form, then the converters (`scene_migrate`, `volume_convert`) were
deleted. Loaders read only the new form; older scene, prefab and save-slot
files are not supported. The conversion applied was:

| Old | New |
|---|---|
| `"position": [x, y]`, `"elevation": e` | `[x, y, e * cell_size]` |
| `"level_height": h` | `"cell_size": h` |
| `Planar` scene with `"nav_mode": Sideview` | objects `(x, y)` to `(x, 0, -y)` as 55's Make Volume Scene did, `"physics_plane": Vertical` |
| Any other `Planar` scene | the floor plane, content at `z = 0`; `"space"` and `"nav_mode"` dropped |
| Map `"cell_size": c` (orthogonal) | kept; with `"cell_divisions"` 0 it picks scene cell / `c`, rounded to 1..8 (warning if not exact) |
| Planar map with `"ground_orientation": Upright` | the same component as a `TileSpriteComponent` with `"sort_per_tile"` on (scenes and prefabs); `"collision"` on its tiles becomes a static body at its pose |
| `"depth"` elsewhere, layer `Depth` | layer `Index`, `"sort_order"` = rank of `-depth` within each sibling group |
| `"depth"` elsewhere, other modes | dropped (it did not affect them) |

## 7. Design decisions

- **D1. The grid is the scene's,** not a map's. Physics and navigation are
  per scene, so the cells that pick their worlds must be too. Rejected:
  checking per-map cell sizes against `"level_height"` (today's warning),
  which still lets offset maps disagree.
- **D2. Snap the cells, keep the float.** A map's stored position is
  authored data; snapping only decides its cells. Rejected: rewriting the
  position on every move, which loses sub-cell edits and fights the
  gizmo and animation.
- **D3. World units on every axis.** `z` in levels (today's `"elevation"`)
  made height the only axis in another unit. Cells are cubes (55 section 2),
  so converting is a multiply.
- **D4. Drop `"depth"`.** Its one use, the `Depth` sort key, is a
  coordinate once positions are 3D: the depth coordinate (3.3) orders slices
  along the view axis. Converting old depths into coordinates would move
  objects on screen and between physics worlds, so plain sort depths become `Index` order instead.
- **D5. Rotation stays in the physics plane.** Box2D simulates one plane and
  sprites are cards; a full 3D rotation has no consumer.
- **D6. No planar space.** With one coordinate system a planar scene is just
  a 3D scene at `z = 0`; keeping both doubles every system's code path.
- **D7. The depth coordinate places everything an object has.** Its slice
  (3.3) picks its collision world, navigation slice, storey and occluders,
  with no per-component level or row field. Rejected: 54's rounding of
  `elevation + 0.5`, which used a different rule for levels than for rows.
- **D8. Tile sprites are their own component,** not a flag on the map.
  A map is placed on the grid, a tile sprite moves freely like a sprite;
  one component with an orientation flag hid that two objects behave
  differently and would need snapping turned off per map.
- **D9. Subdivided maps keep one lattice.** A map's cell divides the scene
  cell and its origin snaps to that finer lattice, so every map cell lies in
  exactly one scene cell. Rejected: free map cell sizes, which reintroduce
  maps that disagree on levels.

## 8. Constraints and invariants

- A slice is computed only through 3.3; no system divides a coordinate by a
  cell size on its own.
- Snapping never writes the map's position field.
- Only `TilemapComponent` snaps; sprites, tile sprites and every other
  object keep their float position for everything.
- Top-down scenes at `z = 0` draw, collide and navigate exactly as before;
  converted side-scrollers behave as after 55's Make Volume Scene.
- Rendering changes land on `sdl3_gpu`, `sdl3_gl` and the GLES profile.
- Linux, MSYS2, MSVC and `wasm` builds stay green.

## 9. Integration boundaries

Depends on 53, 54 and 55 (whose `DESIGN.md` files lose `"space"`,
`"level_height"` and `"elevation"` when this lands; 04, 07, 26, 28 and 33,
which described pose `"depth"`, the `Depth` mode or `Upright` tilemaps, and
47, planned on a pose `"height"`, were updated after it), 27 (sort modes), 11 and
17 (worlds and nav volume), 39 and 46 (replicated pose), 23 (script pose
API), 24 (prefab overrides of `"position"`), 43 (saved games: old slot files
are not read). No bison or wish change expected: a `vec3` field is a flat
float array as `vec2` is (spec/02_math/DESIGN.md).

## 10. Testing

- Scene grid: `cell_of`, slice of objects at level boundaries and on ramps.
- Two maps, one offset by a fraction of a cell: same cells, same physics
  world, one nav volume.
- A flat orthogonal map and a volume map on the same level collide in one
  world; a map at another snapped level does not.
- Pose: child world position under rotation in both physics planes.
- The resaved demo scenes draw as before: demo screenshots unchanged on
  both backends.
- Slices: a sprite, body and trigger at the same depth coordinate share a
  physics world and nav slice; one exactly on a floor stays on its level.
- Lights: lit slice and height from position in both planes.
- Subdivided map: a 16 px map on a 32 px grid shares scene cells, world and
  nav cells with a 32 px map; moving its position snaps by 16 px steps.
- Tile sprite: moves smoothly with its rigidbody, its tile collision moving
  with it.

## 11. Open items

Found after the project landed; each is a deviation from the sections named.

- **Audio is still planar** (3.7). `audio_manager` hears sources and the
  listener at `(x, y)` in the floor plane (height ignored) and at
  `(x, -height)` in the vertical plane (depth ignored), not at `(x, y, z)`.
- **A light's `z` does not set its height** (3.7). In `Floor` a Point
  light's height is its floor pivot alone; its `z` above its storey's floor
  is not added. Planned with lighting per level
  ([../54_tilemap_levels/PLAN.md](../54_tilemap_levels/PLAN.md) step 6).
- **Prediction is planar** (section 5, Network). `"position"` is replicated
  and interpolated with `z`, but client-side prediction's correction
  smoothing (`pose_component::draw_offset`) and lag-compensated hit tests
  (`lag_history`) use `(x, y)`, so a mispredicted jump in `z` snaps.
- **Two tilemap models remain.** 3.4 treats a flat orthogonal map as a
  volume map with floors only, but the code keeps planar and volume storage,
  collision and drawing apart; [../57_one_tilemap_model/DESIGN.md](../57_one_tilemap_model/DESIGN.md)
  merges them.
