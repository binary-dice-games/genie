# 54_tilemap_levels -- stacked floors and ramps

Status: in progress (ramps, level navigation, per-level physics and the floor
agent built, see the last section); needs [../53_view_directions](../53_view_directions/DESIGN.md)
first. Implementation steps: [PLAN.md](PLAN.md).

Builds on 53 (volume maps, faces, row ordering),
[../49_fake_perspective/DESIGN.md](../49_fake_perspective/DESIGN.md),
[../11_physics/DESIGN.md](../11_physics/DESIGN.md) and
[../17_navigation/DESIGN.md](../17_navigation/DESIGN.md). Project-wide
decisions: [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

Positions, the cell and the level rule follow
[../56_scene_grid/DESIGN.md](../56_scene_grid/DESIGN.md): an object's
height is `position.z` in world units (no `"elevation"`), a level is one
scene `"cell_size"` tall (no `"level_height"`), and an object's level is
`floor(height / cell_size)` (its slice, 56 section 3.3).

[../55_side_view/DESIGN.md](../55_side_view/DESIGN.md) builds on this with a
side view and vertical-plane games, and widens the level range.

## 1. Purpose and scope

A volume map (53) becomes a 3D grid: floor and wall faces on any **level**, so
a house can have storeys. **Ramp** faces join a level to the next, characters
walk up them, and navigation paths across levels.

In scope: levels in storage, drawing and the editor; object height; ramps;
collision, navigation and lighting per level.

Not in scope: sideview navigation on levels, moving platforms and lifts, fog of war above level 0, bodies of
different levels touching, levels for planar maps.

## 2. Model

- Levels are integers `0..31`, shared by the whole scene. A level is one cell
  tall: level `L` is at height `L * cell_size` (`scene` field
  `"cell_size"`, world units, default 32; spec 56 3.1). Volume maps use the
  scene cell, so stacked rows always meet.
- A floor or ramp face of level `L` lies at or starts at that height; a wall
  face of level `L` stands on it. A wall stamp puts its bottom row on the
  current level and each row above on the next one (53 section 3.3).
- A **storey** starts at a floor and contains the wall levels up to the next
  floor above, so a three-tile wall spans levels 0-2 and the floor above it is
  painted on level 3. A wall face belongs to the storey of the highest level,
  at or below its own, where a cell beside it has a floor (level 0 is ground).
- Height is drawn as screen up, as for walls (53 section 3.5): a vertex at
  height `z` projects from its ground point with `z - camera_z`, where
  `camera_z` is the camera's own height. The camera's level is therefore
  drawn at its natural position, lower levels shifted down.

## 3. Key abstractions

### 3.1 Faces

`tile_face` (53 section 3.3: `floor` and the one-sided `north`, `east`,
`south`, `west`) gains `ramp_north`, `ramp_east`, `ramp_south`, `ramp_west`, named
by the world direction the ramp **rises** toward. A cell has at most one of
`floor` and the ramps on a level: writing one clears the others. The
`level` word of the chunk header (53 section 3.4) is used, and methods take a
trailing `level` (default 0) after `face`.

A **ramp run** is the maximal line of contiguous ramp cells of one direction
and level. It rises exactly one level over its length, linearly, so longer
runs are gentler. The tile image's top points uphill.

The four ramp faces are stored as chunk header face values 5-8
(`ramp_south`, `ramp_west`, `ramp_north`, `ramp_east`: each side face value
plus 4). `tilemap_component::ramp_at()`, `ramp_run_at()` and
`floor_height_at()` read them; `set_tiles()` enforces the one-floor-or-ramp
rule, and editor and MCP writes clear the other face first as their own undo
step so that undo restores it.

### 3.2 Object height

An object's height is its pose's `z` (world units, replicated, saved; spec
56 3.2). Its effective height (`height_of()`) is the sum along its parent
chain, so a weapon or camera that is a child follows its owner. Its
**level** is the scene cell holding that height (spec 56 3.3). (This
project first added a pose `"elevation"` in levels, rounded with
`floor(elevation + 0.5)`; 56 replaced both.)

`FloorAgentComponent` (new, `"genie"`, parent `Component`) moves its object
between levels. After each physics step it reads the object's floor point:

1. On a ramp of the current level or the one below whose height there is
   within a quarter level of the current height (it walked onto the ramp's
   end): set its height to that height. A ramp's high end over the ground is
   walked under, not climbed.
2. Else on a floor at the current level: set its height to that floor's.
3. Else fall to the highest floor below (level 0 is always ground): its
   height drops over the following steps, accelerating by the scene's
   `"gravity"` (world units/s², default 980; 0 drops it at once), until it
   reaches the highest floor or ramp at or below it under its current
   position. It sends `"falling"` when it leaves the edge (scripts:
   `on_falling()`) and `"landed"` with the height fallen (scripts:
   `on_landed(height)`), so games can apply fall damage.

It changes `z` only, fires `on_level_changed(level)` and needs no input, so
AI, players and replicas use it alike. A jump (47) adds to `z` the same way.

### 3.3 What is drawn

`CameraComponent` gains `"level_cull"` (`Auto` default, `Below`, `All`). The
camera's level comes from its effective height.

| `level_cull` | Drawn |
|---|---|
| `Below` | The camera's storey and those below, walls at their full height. |
| `All` | Every storey. |
| `Auto` | Without perspective: `Below`. With perspective: `All`, but `Below` while the cell under the camera's focus has a floor on a higher level (indoors). |

Hiding goes by storey, not by level, so the upper rows of the current floor's
walls are not cut off. So a 2D game shows
the floor the camera is in and those below it, and a
perspective view shows a house's storeys from outside and cuts them away
inside. Camera field `"lower_level_tint"` (`color4`, default
`(0.75, 0.75, 0.8, 1)`) darkens levels below the camera's.

**Stamps are never cut in half.** Every face of an intact stamp (30 section
4.3) takes the storey of the stamp's bottom row, so a tree standing against a
house stays whole although its upper rows are level with the upper floor.

**Always visible tiles.** The built-in tile property `"level_visibility"`
(`key`; 30 section 3.4) says which tiles level hiding applies to:

| Value | Drawn |
|---|---|
| `Storey` (default) | When the camera is on the tile's storey or above, or `level_cull` shows every storey. |
| `Always` | From any camera level. |

It is set per tile or per group in the Tileset editor (51), usually on a whole
stamp group: trees, towers, cliffs, the facade of a house that must show its
upper storeys in 2D. It changes drawing and picking only. An `Always` tile is
also drawn when the camera is indoors below it, so it does not suit roofs or
upper floors that should open up on entering. Cull volumes (67) hide or fade
any face, whatever this says; a floor whose alpha is below 1 does not cover what
is under it.

**Draw order** extends 53 section 3.6. Level 0 floors are the ground, drawn
first. Then row by row from far to near. The floors above level 0 and the ramps
of a row join the objects of their column interval, from the lowest level up:
each comes after the objects below it and before those standing on it (an
object stands on the highest floor or ramp of its interval that is not above
it). The interval's side wall follows, and the face-on walls end the row. A ramp
is drawn as one quad whose corners take the run's heights at its low and high
edges.

Ramps sort as floors of their lower level, on level 0 too. They are not part of
the ground: a ramp rises, so it hides the foot of the walls behind and beside
it. The order is exact for blocks and ramps, because each fills one cell. A
depth buffer is not needed for it, and would not suit blended sprites
([../28_unified_deferred_rendering/DESIGN.md](../28_unified_deferred_rendering/DESIGN.md)
section 6.1). An object is drawn over the floor and ramp in front of it that cannot hide it
(no higher than what it stands on), so they do not cut its feet at a cell's
edge; in the row order such objects are held back past them. *Limit:* an object on the ground beside a ramp, in the ramp's row
and with no wall between them, is drawn over the ramp's raised side.

Painter's order cannot half-hide things under a floor, so an object, or a wall
with covered cells on both sides, that has a drawn floor above its storey over
its cell is **not drawn**, `Always` or not. Outer walls have an uncovered side and stay.

Culling rects grow downward by the highest drawn level's height.

### 3.4 Collision

Each level is its own Box2D world (D4). Bodies, triggers and static colliders
live in the world of their level; when a `FloorAgentComponent` changes its
object's level, the next step rebuilds its bodies in the new level's world,
keeping their velocity. A ramp belongs to both levels, so while an agent
stands on one its rigidbody is simulated in both worlds: a **companion** body
in the other level's world starts each step where the body is, and after the
step each axis takes the motion of the one that moved less along the
velocity (a wall or body of either level stops it). It leaves the ramp on the
level of the end it walks off; its slice, and so its main world, is the level
its height is in. `physics.ray_cast`
takes a level; without one it casts in the level of its `ignore` object's body,
and only without that in every level (`spec/11_physics/DESIGN.md`, "Ray casting").

- Floor faces above level 0 collide like floors today, on their level.
- Wall strips (53 section 3.7) are on their level.
- **Ledge guards** (map field `"ledge_guards"`, default `true`): thin static
  edges on levels above 0 wherever a floor meets no floor, so nobody walks
  into the air.
- **Ramps:** strips along both sides on levels `L` and `L + 1`; both ends
  open; no ledge guard across the edge where the top end meets the floor of
  `L + 1`. For a body without a `FloorAgentComponent`, which cannot climb,
  each ramp cell is also a solid block on `L` and `L + 1` (a Box2D collision
  category that agents' bodies mask out). A floor on `L + 1` directly above a ramp cell is ignored with one
  warning.

### 3.5 Navigation

Nav cells are keyed `(cx, cy, level)`, one grid for all levels (a navigation
volume; see the last section for drops and flight). Level 0 is open within bounds as today;
higher levels are walkable only where a floor or ramp face is. A ramp cell
belongs to level `L`, is entered only through its ends (or from a parallel
ramp cell at the same run position), and its top end neighbours level
`L + 1`. No diagonal step starts or ends on a ramp. Blocked cells grow by the
agent radius, but never from uphill into a ramp: what lies there is the wall the
ramp climbs, and growing it would close every ramp.

`find_path(scene, start, end, allow_flight, start_level = 0, end_level = 0)`
keeps returning world points; `find_path_3d` returns `{x, y, level}`.
String pulling never skips a waypoint that changes level. Dynamic obstacles
and terrain components block or weight their own level. The nav overlay shows
the editor's active level. Sideview mode ignores levels.

### 3.6 Lights and other systems

**Storey.** A Point light or an eye belongs to the *storey* under it:
`storey_under()`, the highest floor, block top or ramp of its layer's maps at or
below its height at its floor point; a lamp hung over the ground belongs to
level 0. Only occluders standing on that level block it (`occluder_index`
keeps the level of every outline; an `OccluderComponent` has its object's
storey). So from a platform one sees and lights over the walls of the lower
level, and from the ground the platform blocks, its tops lit by the rule that
the inside of an occluder is. Chosen over testing every level above the
light as well: one row per light and eye then needs no heights, and a wall
that must stop someone on a platform is simply built one level taller, which
is also how it looks.

**Lit where it lies.** The lighting pass needs each pixel's place on the ground.
Raised floors, ramps, block tops and everything an object above the ground
draws write their height to the G-buffer's existing facing target
(`frame_builder::raise`, `kRaisedFlat`, code 32); no target was added. The pass
solves the ground point from screen position and height, under perspective and a
raised camera too. A light's distance to what lies lower than its floor grows by
the difference; what stands higher is lit as if level with it.

Directional lights, side views and vertical-plane scenes use level 0 as before.
The sight buffer uses the same ground point; vision maps and fog hold one value
per ground column.

`screen_to_world` and pointer events return points on the camera's level
plane. Picking follows the drawn faces and their order.

**Underground.** Levels below 0 can be painted and are drawn before level 0's
floors, which hide them; only a perspective side view whose eye is below the
ground sees them first. Objects with `z` below 0 sort with them when the map
has such faces. Navigation still covers levels 0 and up.

## 4. Editor

- **Level control** beside the direction control: `Level N`, `PgUp`/`PgDn`.
  The active level is the Scene view's "camera level": its grid lines up with
  world cells, lower levels are tinted, higher ones hidden (View menu, "Show
  Levels Above", drawn translucent).
- All tools paint on the active level. A wall stamp's rows go up from it, as
  in 53 section 4.
- The Tileset editor gains the **Level Visibility** dropdown.
- **Ramp** is a face choice beside Floor, Wall, Sides and Top (53 section
  4): a ramp rises the way the view looks (the **Rises toward** combo can fix a
  world side instead), and a new stroke on a ramp of the same tile turns it
  clockwise, one direction per stroke. The
  brush, rectangle and fill paint ramp cells on the active level, like
  floors. Planned: a **Rise** (levels) setting that splits one drag into a
  staircase over several levels.
- **Ramp arrows:** in a flat (2D) top Scene view every ramp shows a white
  arrow pointing uphill, so ramps and floors can be told apart. They are an
  editor overlay, never drawn in game.
- New objects, drags and drops take the active level's height as `z`; the
  Inspector edits the position's `z`. Objects on other levels are tinted or hidden
  like tiles and are not click-selectable.

## 5. Design decisions

- **D1. Levels inside one component,** not one object per level: one house is
  one object, and ramps need both levels. Separate maps still share level
  numbers.
- **D2. Ramp direction is the face kind,** so no per-cell data is added and
  cells stay plain tile ids. Rejected: a tileset property, which would need
  four copies of each ramp tile.
- **D3. Run length sets the slope,** with no per-tile heights.
- **D4. Elevation is logical, physics stays 2D,** one Box2D world per level
  (and per depth row of a vertical-plane scene, spec 55). Worlds keep levels
  apart with no limit on their number and no aliasing, and an object changes
  level by moving its bodies to another world. Rejected: a 3D physics
  engine; one filter bit per level (the first design), which limits levels
  to 64 and aliased depth rows 64 apart.
- **D5. Cull what is under a drawn floor** rather than restore a depth buffer
  (spec 28 removed it).
- **D6. A component moves objects between levels,** so plain objects and
  projectiles stay where authored.

## 6. Limitations

- A ramp of one cell per level seen from its high side has no screen height;
  use two or more cells per level.
- On levels above 0, the floor of the next row can clip pixels a sprite draws
  below its floor pivot.
- A lower-level object partly under an upper floor disappears whole.
- Heights in the G-buffer end at 448 units: what lies higher is lit as if there.
- Height-based shadows (spec 33) of something on a platform still fall on the
  ground of level 0.
- At most 32 levels, no basements (start the ground floor higher if needed,
  painting level 0 as the basement).

## 7. Integration boundaries

`src/scene` (tilemap, pose, camera, scene, new floor agent), `src/physics`,
`src/navigation`, `src/imgui` and `src/render` (ordering, G-buffer target,
lighting shaders of both backends), `src/net` (height replicated),
`src/scripting`, `src/editor`, `src/mcp`, `docs/`. No bison or wish change
expected.

## 8. Testing

- Component: levels, ramp exclusivity, run detection and height sampling.
- Agent: climbs a ramp both ways, level and filter change once, drops with no
  floor.
- Physics: bodies on different levels pass through each other; ledge and ramp
  side guards hold; the ramp's ends are open.
- Navigation: path up and down a ramp, no path without one, no side entry.
- Render: an `Always` tile and a stamp spanning an upper floor's level show
  whole from level 0.
- Render: level culling modes, row and level order, covered objects culled,
  lower levels shifted and tinted; a light does not leak between levels.
- Screenshots of a two-storey house with stairs, ortho and perspective, on
  both backends.

## Built ahead by 55

Signed levels exist ([../55_side_view/PLAN.md](../55_side_view/PLAN.md));
55's `"elevation"` and `"level_height"` became `z` and `"cell_size"` in 56.

## Ramps and level navigation, built ahead

Ramp faces (3.1), their drawing and order (3.3), the editor's Ramp face and
arrows (4) and navigation across levels (3.5) are implemented; see
[PLAN.md](PLAN.md) for what remains of each step. Navigation details as built:

- One `nav_grid` holds every level: `nav_cell_coord` gains `level`. Floors
  and ramps of a volume map open nav cells whose centre lies in the tile's
  cell; a ramp cell records its rise step and the height of its low edge.
- A step uphill off a ramp's top end climbs to the level above; a step
  downhill off a floor onto a lower ramp's top end descends. Ramp cells are
  entered and left only along the rise, or sideways to a cell of the same
  ramp at the same height. Straight-line checks (`segment_clear()`) treat
  ramp cells as blocked, and string pulling keeps every ramp waypoint.
- The grid is a **navigation volume** (`set_volume()`): it knows each
  level's floors (blocked or not) and the air between them. Rejected: a grid
  per floor linked at ramps, which drops and flight would have to link
  everywhere anyway. Static bodies, terrain zones,
  dynamic obstacles, blocking floor tiles and walls act on their own level.
- `allow_drops` (`find_path`, `find_path_3d`): a walker's orthogonal step off
  a floor into the air beside it falls to the first floor below, costing one
  per level; nothing climbs back without a ramp.
- `allow_flight` in a volume: 8-way moves on a level through open floors and
  air no obstacle covers, and level steps up into air or down out of it, so a
  flyer never passes through a floor; one level of air above the highest
  floor. Each level step costs the level's height in cells. Dynamic
  obstacles do not block air cells.
- `nav_manager::find_path_3d()` and the script `find_path`'s
  `start_level`/`end_level`, `allow_drops` and per-point `level` expose it;
  vertical-plane scenes ignore levels.

## Per-level physics and the floor agent, built ahead

Collision (3.4) and `FloorAgentComponent` (3.2) are implemented, with
`physics_manager` keeping one Box2D world per level, created on first use:

- A scene in the `Floor` physics plane (spec 55 2.2) simulates each
  level in its own world. A vertical-plane
  scene has a world per depth row, so rows never touch; a body a script
  moves to another row is rebuilt in that row's world.
- A volume map's floor faces collide by their tiles in their level's world,
  wall faces as strips in theirs; a ramp's side guards, and its cells as blocks
  that only bodies without a floor agent meet, are built in the worlds of its
  level and the one above. A map's own
  level (its snapped height, spec 56 3.4) offsets its tiles'.
- The floor agent runs after every step, rigidbody or not, over the scene's
  volume maps (a ramp beats a floor, a floor a drop). A level change sends
  `"level_changed"` (scripts: `on_level_changed(level)`); the next step
  rebuilds the object's rigidbody and triggers in the new level's world.
- An agent's rigidbody on a ramp has a companion body in the world of the
  ramp's other level (3.4), built from the same collider when it steps on
  and destroyed when it steps off; its contacts send collision events as the
  object's. Triggers stay in one world. Replicas and static bodies get none.
- Not built: ledge guards (an agent off a raised floor's edge drops to the
  floor below), replication checks, the camera as a child.
