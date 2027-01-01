# 55_side_view -- side view as a second view of the 3D grid

Status: implemented (remaining limits per step in [PLAN.md](PLAN.md)). Only
the elevation field, level height and signed levels of
[../54_tilemap_levels](../54_tilemap_levels/DESIGN.md) are taken; the rest of
54 is not built.

Positions, cells and slices were later unified by
[../56_scene_grid/DESIGN.md](../56_scene_grid/DESIGN.md): `z` is in world
units (no `"elevation"`), the cell is the scene's `"cell_size"` (no
`"level_height"`), and there is no `"space"`: every scene is the 3D grid
(56 section 3.6), which this document now describes.
[../61_isometric_view/DESIGN.md](../61_isometric_view/DESIGN.md) adds the third
pitch, `Isometric`.

Builds on [../53_view_directions/DESIGN.md](../53_view_directions/DESIGN.md)
(blocks and faces, headings), 54 (levels, ramps, heights),
[../49_fake_perspective/DESIGN.md](../49_fake_perspective/DESIGN.md),
[../11_physics/DESIGN.md](../11_physics/DESIGN.md) and
[../17_navigation/DESIGN.md](../17_navigation/DESIGN.md). Project-wide
decisions: [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

## 1. Purpose and scope

Projects 49, 53 and 54 built a 3D grid seen from above. This project makes a
side view (platformers such as Mario) a second view of the **same** grid.
Switching between the two views changes no data.

In scope: a view pitch (`Top`/`Side`) for the camera and the editor; drawing
and painting tilemaps in side view, with and without perspective; physics,
collision and navigation in the vertical plane, with gravity and jumping along
z; culling the faces a view cannot show, in both pitches; converting planar
side-scrolling scenes.

Not in scope: free camera angles or an animated turn
between views, a 3D physics engine, moving in depth (y) in side-scrolling
games, directional character art.

## 2. One space

| Axis | Meaning | Top view, looking north | Side view, looking north |
|---|---|---|---|
| x | sideways | screen right | screen right |
| y | depth on the floor (south is +y) | screen down | into the screen (-y is farther) |
| z | height, in world units | screen up (oblique, 53 3.5) | screen up |

`(x, y, z)` is an object's pose position (56 section 3.2). A grid cell is a
cube of the scene's `"cell_size"`: cell width, cell depth and level height
are equal.

A **view** is a heading (53: `North`, `East`, `South`, `West`) and a **pitch**
(`Top`, `Side`). With `q` the turned floor position, both orthographic views
are one formula, `screen = (q.x, k * q.y - z)`: `k = 1` for `Top` (today's
oblique view) and `k = 0` for `Side`.

| Block face | Side view, ortho | Side view, perspective |
|---|---|---|
| Facing the viewer (`south` looking north) | visible | visible |
| `floor`, `top` | edge on: not drawn | visible above and below the horizon |
| Sides (`east`, `west`) | edge on: not drawn | visible off the screen centre |
| Facing away | not drawn | not drawn |

In side view a `floor` face is seen from either side under perspective: from
above below the horizon (the top of the block under it) and from below above it.

### 2.1 Every scene is the grid

This project first added an opt-in scene field `"space"` (`Planar`
default, `Volume`); spec 56 removed it. Every scene uses this document: z
is height and either pitch may look at it. Planar scenes were converted
once by 56 (its section 6) and older files are no longer read.

### 2.2 The physics plane

Scene field `"physics_plane"` (`key`) says which plane of the
grid the game is played in. It is independent of the view's pitch.

| Value | Simulated | Fixed | Gravity | Games |
|---|---|---|---|---|
| `Floor` (default) | x, y | level (54) | none; ramps and drops as 54 | top-down |
| `Vertical` | x, z | depth row `y` | -z, the scene's `"gravity"` | side-scrolling |

In a `Vertical` scene nothing moves in or out along y. Perspective shows the
other depth rows, but they are scenery.

## 3. Key abstractions

### 3.1 `view_2d::pitch`

`view_2d` gains `pitch` and the camera's height `camera_z`. Every projection
takes a ground point and a height (`to_screen_upright()` already does);
callers pass `z` instead of subtracting it from y. `depth()` and the sort key
come from `q.y` in both pitches.

**Perspective in side view** is a pinhole camera looking horizontally. For a
point `d = camera.y - q.y` behind the camera's focus plane:

```
w      = 1 + s * d / h
screen = ((q.x - camera.x), -(z - camera_z)) * zoom / w + centre
```

`s` is the camera's `"perspective"`, `h` half the view height (49 section 2).
It is an exact projection, so every vertex carries `w` and textures do not
bend. The focus plane is drawn at 1:1, as the orthographic view. Camera field
`"horizon"` (levels, default 2) raises the eye above the camera's focus so
floors are seen; `"perspective_lean"` applies to `Top` only.

The camera gains `"view_pitch"` (`Top` default), beside `"view_direction"`.
Scripts get `genie.camera.pitch`; `view_to_world()` keeps mapping screen
directions to floor directions. Which input jumps and which moves in depth is
the game's choice.

### 3.2 Which faces are drawn

A view draws only the face planes it can show. The others are dropped before
any tile is visited, by skipping their chunk keys (53 section 3.4), in both
pitches. Looking north:

| View | Orthographic | Perspective |
|---|---|---|
| `Top` | `floor`, `south` | `floor`, `south`, `east`, `west` |
| `Side` | `south` | `floor`, `south`, `east`, `west` |

Other headings turn the face names with the view. Under perspective a chunk
wholly left or right of the eye also skips the side faces that point away
there, and within a chunk the eye splits, each side face is judged before it
is built. The level-0 floor (`visible_tiles()`) follows the same set: from the
side without perspective a map's floor is edge on and none of its chunks is
read; a tile sprite's upright tiles still draw. A chunk wholly in front of
`near_row` is skipped before its cells. Picking and ordering use the same
set.
Editor overlays that mark hidden faces (53 "Side Walls") ask for them
explicitly.

In an orthographic view, slices also overlap with no sense of depth: in `Side`,
objects and faces of different depth rows cover one another in draw order.
That is accepted; a game that wants visible depth turns perspective on.

### 3.3 Slices and draw order

A **slice** is one layer of blocks across the view axis: a level in `Top`, a
depth row in `Side`. The camera's slice is that of its focus.

- **Culling** generalises 54 `"level_cull"`: `Below` hides what lies between
  the viewer and the camera's slice (storeys above in `Top`, rows in front in
  `Side`). `Auto` in `Side` is `Below`. `"level_visibility": Always` (54)
  keeps a tile drawn, for foreground scenery.
- **Order** in `Side`: depth rows far to near. Within a row, floor faces from
  the farthest level from the eye inward, side faces from the outermost column
  inward with the row's ramps and objects between them (53 section 3.6), then
  the facing faces.
- Objects, particles and texts stand at `(x, z)` with depth `y`; in
  perspective they scale by `1 / w`. `Upright` ones (the sprite default) are
  aligned with z and show in both pitches; `Flat` ones lie on the floor, so
  like floor faces they show in `Side` only under perspective.
- Picking follows the drawn faces and order. Pointer and `screen_to_world`
  points lie on the camera's slice: its depth row in `Side`.
- A layer flagged `"backdrop"` (parallax backgrounds, spec 25) keeps planar
  coordinates, screen right and up, in either pitch.

### 3.4 Vertical-plane physics

A `Vertical` scene runs Box2D in (x, z), the same simulation a planar
side-scroller has today: body coordinates are `(x, -z)` in world units, gravity
points down them, and rotation is about the depth axis. Tumbling, joints and
`"gravity_scale"` work unchanged. A body's `y` picks its depth row; it is not
simulated, and bodies and tiles of different rows do not touch: each row is
its own Box2D world (54 D4). Nothing moves a body between rows yet, but a
script may set its `y`, and the next step rebuilds it in that row's world. Levels become signed (-256..255), since a tall
platformer map exceeds 54's 32.

**Tile collision follows one rule in both planes.** A face lying along the
physics plane fills its cell; a face across it is a thin edge.

| Face | `Floor` plane (53, 54) | `Vertical` plane |
|---|---|---|
| `floor` | cell collision | platform whose top is the line `z`, `"wall_thickness"` thick; tile property `"one_way"` lets bodies jump up through |
| `north`, `south` | thin strip | cell collision in (x, z): `Full`, ramps, `Sprite`; with `"one_way"`, a platform along the cell's top (`Full`) or the tile's own shape (`Sprite`) |
| `east`, `west` | thin strip | thin wall along the column line |

So a platformer's painted front face is solid ground with no extra setting, and
its `RampLeft`/`RampRight` tiles keep their slopes. A block is solid if either
of its `north` or `south` faces collides.

A one-way front face needs no second, invisible floor tile: a drawn plank is one
tile. Neighbouring ones merge into one shape, so that bodies do not catch on seams;
contacts with the seams of the other solid shapes are dropped (spec/11_physics/DESIGN.md).
Only a plank's top touches bodies: its ends are thin and in the way of nobody, whether a body jumps past
them or walks on from a block whose top is in line. In the other direction a plank covers the side of the
block it leads to, like a solid neighbour.
Ramps ignore `"one_way"`: a body inside one could not tell falling from climbing.

### 3.5 Navigation

Navigation follows the physics plane, not the view (`"nav_mode"` was
removed by 56). `Floor` is 54 section 3.5. `Vertical` is today's `Sideview`
graph (17: walk, fall, jump) built from the collision of 3.4, one grid per
depth row, with jumps rising along z. Paths do not change rows.

### 3.6 Lights, audio and the rest

- In a `Vertical` scene lights are computed in (x, z) of their depth row, with
  that row's collision faces as occluders and shadow casters, as a planar
  side-scroller looks today.
- Audio panning uses screen x. In a `Vertical` scene sources and the
  listener are heard at `(x, -height)`; their depth `y` is ignored
  (spec/56_scene_grid 3.7 asks for full `(x, y, z)`; see its section 11).
- Particle gravity, wind and attractors act in the physics plane
  (spec/73_particle_shapes/DESIGN.md section 4).

## 4. Editor

- **View control:** a view mode menu (Top, Side, Isometric) between the 2D/3D
  button and the direction menu. Transient, per Scene view,
  on every scene. The palette offers the faces for a flat orthogonal map
  too; picking one makes it a volume map. (Before 56 a flat scene first
  asked whether it was a side-scroller or top-down and converted it.)
- **Slice controls:** the grid gizmo (21 section 4.2) selects one index per
  grid axis: level for `Top` and `Isometric`, row for `Side` looking N/S, column
  for `Side` looking E/W. `slice_axis()` maps a view to its axis; they are
  separate so several Scene windows (21 section 4.1) keep their own planes.
  `PgUp`/`PgDn` move the hovered view's. View > "Hide Nearer Slices" hides the
  rows in front.
- **Slicing** (the gizmo's toggles, `H`) fades or hides what lies outside a
  range around the selected index (21 section 4.2).
- **2D / 3D:** transient, per Scene view. 3D applies ground perspective (the
  scene camera's strength, else 0.35) in either pitch. The grid lies on the
  edited plane (level or depth row), and a cursor marks the cell and point the
  pointer meets on it, with a drop line to the floor and its coordinates.
  `view_2d::point_on_floor()` and `point_on_row()` are the inverse projections
  that painting, the marker and the gizmos share. A side view draws the grid
  and marker in 2D as well. The grid obeys the same toggles as the flat 2D
  view (`show_grid()`, or `show_tile_grid()` while a tile tool paints); the
  marker is always shown under the pointer. From above, both lie on the ground
  at the gizmo's floor (the ground while a tile tool paints a map without
  levels).
- **Face buttons** (53 section 4) keep their meaning. `Wall` paints the facing
  face, the main platformer tile: brush, rectangle, fill and stamps work in
  the (x, z) plane, stamp rows going down the screen as drawn. `Floor` and
  `Top` faces are edge on: the ghost is a line, and they are easier to check
  in 3D.
- **Terrain autotiling** applies to facing faces in `Side` view (neighbours in
  x and z), and to floors in `Top` as today.
- Gizmos in `Side` move x (y looking east or west) and height (z) within the
  active slice, drawn in those axes' colors (spec/09_editor, "Transform
  gizmo"); depth is
  edited in the Inspector or with the slice keys.
- **Side-scroller conversion** (this project's Make Volume Scene command,
  removed by 56): object
  `(x, y, z)` becomes `(x, 0, z - y)`; tile `(cx, cy)` becomes the facing
  face of block `(cx, 0, -cy - 1)`; `"physics_plane"` becomes `Vertical`.
  Physics behaves as before.

## 5. Design decisions

- **D1. One grid; a view only projects.** Rejected: a side view with its own
  axes, which would need two map formats.
- **D2. A scene simulates one plane.** Side-scrollers need the vertical plane,
  which Box2D handles as it does today. Rejected: moving in depth while
  jumping, which needs height integrated outside Box2D or a 3D engine, and no
  targeted game needs it.
- **D3. Opt-in `"space"`** rather than reinterpreting existing scenes.
  Superseded by 56 D6: one space, with the demo scenes converted once.
- **D4. Collision is decided by face direction against the physics plane,** so
  house walls stay thin and platformer blocks are solid with one rule.
- **D5. Side perspective is a true pinhole,** unlike the top view's ground
  homography, which keeps its own formula and lean.
- **D6. Hidden face planes are culled by chunk key,** not per quad.

## 6. Limitations

- Orthographic views show no depth between slices.
- Side-scrollers cannot move in depth.
- Upright art is the same from every view.
- Light occluders in `Side` are gathered only while the view looks `North`
  (`genie_ui_renderer`'s lighting setup); in the other directions side-view
  lights are not blocked. Not yet fixed.
- The **view's** depth rows are counted along the turned view axis
  (`view_2d::turn()`: world `y` looking north or south, world `x` looking
  east or west), so the focused row, culling and side-view shadows of a
  turned view use world `x` columns. The **physics** depth rows of a
  `Vertical` scene are always world `y` (spec/56_scene_grid 3.3), so looking
  east or west at a side-scroller shows rows that are not its physics slices.

## 7. Integration boundaries

`src/math/view_2d`, `src/scene` (scene, camera, pose, rigidbody, tilemap),
`src/physics`, `src/navigation`, `src/imgui` and `src/render` (ordering,
lighting of both backends), `src/editor`, `src/net`, `src/scripting`,
`src/mcp`, `src/audio`, `docs/`. No bison or wish change expected.

## 8. Testing

- `view_2d`: round trip in every heading and pitch, with and without
  perspective; `Top` unchanged.
- The same scene simulated under both pitches gives identical positions.
- `Vertical` physics: fall and land on a facing face, ramps, one-way floor,
  side-face wall; rows do not collide.
- Navigation: walk, fall and jump links per row; no jump through a block.
- Render: the face sets of 3.2 (hidden planes are not visited), slice order
  and culling.
- Editor: painting and autotiling in `Side`, undo; Make Volume Scene and undo.
- Planar scenes: existing tests unchanged; `Top` images unchanged by face
  culling.
