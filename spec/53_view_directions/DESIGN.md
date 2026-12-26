# 53_view_directions -- four view directions and wall faces

Status: planned. Implementation steps: [PLAN.md](PLAN.md).

Builds on [../49_fake_perspective/DESIGN.md](../49_fake_perspective/DESIGN.md)
(ground homography, `Flat`/`Upright`),
[../30_tilemaps/DESIGN.md](../30_tilemaps/DESIGN.md) and
[../45_animated_tilemap/DESIGN.md](../45_animated_tilemap/DESIGN.md)
(tilemaps, pages), [../27_sprite_sorting/DESIGN.md](../27_sprite_sorting/DESIGN.md)
(draw order). Stacked floors and ramps are
[../54_tilemap_levels/DESIGN.md](../54_tilemap_levels/DESIGN.md). Project-wide
decisions: [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

## 1. Purpose and scope

An `Upright` tile stands on the bottom edge of its cell (49 section 3.4), so a
wall running along x is seamless but a wall running along y is a row of
separate boxes. This project lets a tilemap hold walls along both grid axes,
and lets the scene be viewed (in the editor and in game) looking north, east,
south or west, so each axis of wall can be painted and seen face on.

In scope: the view direction, wall faces in `TilemapComponent` (stacked in
levels for tall walls), their drawing,
sorting, picking, collision, navigation, shadows and occlusion, editor tools,
converting existing maps.

Not in scope: arbitrary camera angles, a perspective Scene view (49 section 7),
two
different images on the two sides of a wall, wall autotiling, hiding walls
that cover the player.

## 2. Model

Directions are named by where the viewer looks. `North` is today's view
(screen up is world -y).

| View | Screen up is world | Screen right is world | Walls seen face on |
|---|---|---|---|
| `North` | -y | +x | X-aligned |
| `East` | +x | +y | Y-aligned |
| `South` | +y | -x | X-aligned |
| `West` | -x | -y | Y-aligned |

A **wall face** is one side of a grid block: a vertical rectangle standing on
one edge of a cell. North and south faces run along x (an **X wall**), east
and west faces along y (a **Y wall**). A wall face has zero thickness, one
tile and one side: it is seen only from outside its block.

| Surface | Face-on views (ortho) | Side views (ortho) | Side views (perspective) |
|---|---|---|---|
| Floor tile | visible, rotated with the view | visible, rotated | visible |
| Wall face turned to the viewer | visible, upright | edge on: not drawn | visible as a trapezoid |
| Wall face turned away | not drawn | not drawn | not drawn |

So a `North` view shows south faces and, with perspective, the west faces of
blocks right of the screen centre and the east faces of blocks left of it,
converging toward the vanishing point.

## 3. Key abstractions

### 3.1 `view_2d::heading`

`view_2d` gains `heading` (`view_heading`: `north`, `east`, `south`, `west`,
default `north`). It rotates the world about `camera` by quarter turns before
the projection of 49 section 2:

```
North: q = p
East:  q = camera + ( (p.y - camera.y), -(p.x - camera.x) )
South: q = camera - (p - camera)
West:  q = camera + (-(p.y - camera.y),  (p.x - camera.x) )
```

- `to_screen`/`to_clip` rotate then project; `to_world` inverts both.
- `depth()` and `scale_at()` are functions of the **view** row `q.y`.
- `to_screen_upright(base, point)` rotates `base` only. `point - base` is a
  view-space offset (screen right, height), never rotated: billboards keep
  facing the viewer.
- `visible_rect()` returns the world bounding box of the rotated view rect.
- `for_scale()` keeps `heading`; `fixed_to_camera()` resets it, so
  screen-space layers never rotate.
- `heading == north` is bit identical to today.

Every code path that today branches on `perspective != 0` must branch on
"not the identity projection" (`perspective != 0 || heading != north`).

Rotation happens in this one place. The renderer hands the lighting pass
lights, spot directions and occluder edges already rotated into view space,
so the lighting shader's world reconstruction (49 section 3.6) does not
change. Normals of `Flat` surfaces rotate with the view: the geometry
vertex's normal sign (45 section 3.3) gains an axis-swap bit, on both
backends. Billboard normals are already in view space.

### 3.2 Where the direction comes from

| View | Source |
|---|---|
| Game view, player | `CameraComponent` field `"view_direction"` (`North` default), Inspector category "Ground". Scripts set it to turn the camera. |
| Editor Scene view | `editor_manager::set_view_direction()`: transient, not undo tracked, like `show_grid`. |

A change of direction is instant; an animated turn is future work.

Everything that is not a wall face follows from 3.1: `Flat` sprites, floor
tiles, text and particles rotate with the ground; `Upright` ones keep facing
the viewer at their rotated position. `YSort` and `Axis` layers sort on the
view-space sort point. `Index` and `Depth` layers are unchanged. Audio panning
uses view-space x.

Gameplay stays in world space. Scripts get `genie.camera.direction`,
`genie.camera.view_to_world(dx, dy)` and `world_to_view(dx, dy)` to map input
("up" means away from the viewer) and to choose facing animations.

### 3.3 Planar and volume maps

`TilemapComponent` gains `"volume"` (`bool`, default `false`). (Removed by
spec/57_one_tilemap_model: what a map may hold follows from its grid.)

- **Planar** (`false`): exactly today's map. An `Upright` planar map is a set
  of billboards (props, trees) that face the viewer in every direction. In a
  turned view a stamp's pieces share the stamp's floor centre as billboard
  base, so a stacked stamp does not split. (spec/56_scene_grid section 3.5
  later moved upright tiles to `TileSpriteComponent`; a planar
  `TilemapComponent` is now always floor.)
- **Volume** (`true`): cells hold faces. A tile sprite is never a volume map.
  Only on an unrotated, positively scaled object; otherwise
  one warning and the map draws nothing. `"flip_x"`/`"flip_y"` are ignored
  with a warning.

Faces of cell `(x, y)`, which spans `[x, x+1] x [y, y+1]` in cell units:

| `tile_face` | Surface | Position |
|---|---|---|
| `floor` (`bottom`) | the block's bottom | the cell |
| `south` | X wall seen looking north | the cell's south edge, line `y + 1` |
| `north` | X wall seen looking south | the cell's north edge, line `y` |
| `west` | Y wall seen looking east | the cell's west edge, line `x` |
| `east` | Y wall seen looking west | the cell's east edge, line `x + 1` |

A face is addressed by `(x, y)`, level and face. The `top` of a block is not
stored: it is the `floor` of the level above, and methods that take a face
name accept `top` as that. Each block has its own side faces per **level**, so
a grid line has two slots, one per side; a wall seen from both sides paints
both. A level is one cell tall: a
wall face of level `L` spans heights `L` to `L + 1` cells. Tall walls are
stacks of faces, and a wall stamp is one: its bottom row is on the current
level, the next row on level `+1`, and so on. In this project floors and
characters are on level 0 only, so only level-0 faces collide, block
navigation and occlude; a column of stacked faces casts one shadow card of
their total height. Project 54 adds floors on upper levels and ramps.

A wall tile's stored value is the tile id. Earlier maps had one slot per line
segment with a mirror bit (`kTileMirrored`, bit 30) for walls painted from
behind; loading moves those faces to the block on the other side of the line
(`north` of `(x, y + 1)`, `east` of `(x - 1, y)`).

### 3.4 Storage

A volume map's chunk entry is `[cx, cy, face, level, 256 ids]` (floor faces
use level 0 until project 54). A planar entry stays `[cx, cy, 256 ids]`, so saved maps are
untouched. Pages (45) hold their own entries. Chunk indices and revisions are
keyed by `(cx, cy, face, level)`.

`get_tile`, `set_tiles`, `erase`, `fill` and `bounds` take trailing optional
`face` (key, default `floor`) and `level` (default 0) after `page`. `world_to_edge(x, y) ->
[cx, cy, face]` returns the containing cell and its nearest side. Planar maps
reject a face other than the default.

### 3.5 Drawing a wall face

A face whose screen quad is wound backwards is turned away and is neither
drawn nor picked. The image is anchored as an orthogonal tile (30 section
6.5): its left end at the edge's end that is screen left seen from outside the
block (`tile_face_segment()`), `cell width`
wide per tile width, its height the wall's height (a 32 x 64 image on 32
cells is a two-cell wall).

Every vertex, of walls and floors alike, is a ground point `g` and a height
`z`, projected with `to_screen_upright(g, {g.x, g.y - z})` and carrying
`depth(view_y(g))` as clip `w`. A corner shared by an X wall, a Y wall and a
floor tile therefore projects to one point: no cracks.

- Face on, this is today's billboard on the cell's bottom edge.
- Side on, `g` varies along depth, giving a trapezoid. With `"perspective"`
  0 it has no width and is skipped.
- With `"perspective_lean"` above 0 the mapping is not exactly projective, so
  texture interpolation on side walls is slightly approximate. Tiles are
  small; no subdivision.

### 3.6 Draw order

Faces cannot be sorted by one y value: a Y wall spans a whole row. On a
`YSort` or `Axis` layer a volume map is ordered with the layer's objects as
follows (view space; "row" is one cell of view depth):

1. All floor faces (the ground; higher floors and ramps join the rows, see
   [54](../54_tilemap_levels/DESIGN.md) section 3.3).
2. Then, row by row from far to near:
   1. Side walls of the row split it into column intervals. Draw the
      intervals from the screen's outer edges toward the camera column: the
      interval's objects (by sort point), then the side wall bounding it on
      the camera side.
   2. Then the face-on walls on the row's near line, lowest level first.

On `Index`/`Depth` layers the map is one entry and draws its faces in the same
order. Characters that must pass behind walls belong on the walls' `YSort`
layer. `sort_cells()` implements this and picking uses the same order.

### 3.7 Collision, navigation, shadows, light

- **Physics.** A wall face whose tile's `collision` is not `None` is a solid
  strip on its edge (one strip per line segment, whichever side is painted), `"wall_thickness"` wide (map field, default 4 world
  units, centred on the line). `Sprite` and ramp values count as `Full` on
  walls. Collinear runs merge into one shape. Floor faces collide as cells,
  as today. A doorway is an empty edge or a `None` tile.
- **Navigation.** The nav grid gains blocked **edges**: a neighbour step whose
  centre to centre segment crosses a wall strip grown by `agent_radius` is
  refused, a diagonal needs all four surrounding steps free, and
  `segment_clear()` and string pulling honour the same edges.
- **Occlusion** (50): each occluding wall face adds one open segment edge.
- **Shadows** (33): a casting wall face is a card on its own segment, so the
  shadow pass takes any ground segment as a card base instead of an
  x-aligned one.
- **Picking** tests the drawn quad and returns the map, cell and face.

## 4. Editor

- **Scene toolbar:** a `N E S W` direction control; `,` and `.` turn left and
  right. A compass in the view corner shows the direction of a turned view.
- **Tiles panel:** for a volume map a face selector **Floor / Wall / Sides
  / Top** (`T` cycles). Sides writes all four side faces of each block of a
  square brush or rectangle, so thick walls need no view changes; a stamp
  gives each face the column that falls on it along that face's run. Top paints the floor of the level above the active one (the
  blocks' upper face), hovered where it is drawn. The wall axis follows the view: there is no second choice to make.
- **Painting on a wall** targets the near (screen bottom) edge of the hovered
  cell, the face of that block turned to the viewer:

  | View | Writes |
  |---|---|
  | `North` | `south` of `(x, y)` |
  | `East` | `west` of `(x, y)` |
  | `South` | `north` of `(x, y)` |
  | `West` | `east` of `(x, y)` |

  Brush and rectangle draw runs of wall along the screen's horizontal axis;
  stamps lay their columns along the run and their rows upward: the bottom
  row on the current level (0 until 54), each row above on the next level, as
  one undo step. Eraser and picker act on the selected face kind. Terrain autotiling
  applies to floor faces only.
- **Faces have no thickness:** walls seen edge on are not visible in the Scene
  view. An overlay can mark them (View menu, "Side Walls", default off).
  An isometric view has none.
- **Thickness is built by hand** (section 4.1): a block at least one cell
  thick, its sides wall faces and its top a floor face one level up.
- **Make Volume** (Inspector button, confirmed, undoable): a flat map's
  tiles become floor faces. (Upright maps became `south` faces, with the
  stacked pieces of a stamp on successive levels, until spec/56_scene_grid
  made them tile sprites, which have no volume form.) The dialog states that
  wall collision changes from whole cells to thin strips. Create > 2D > Tilemap
  keeps creating planar maps; a second entry creates a volume map.
  *Superseded by spec/57_one_tilemap_model:* `"volume"`, Make Volume and the
  Volume Tilemap entry are gone; any orthogonal map on the scene cell takes
  faces when they are painted.

### 4.1 Top faces

The grid is a stack of blocks and every tile is one face of a block. A
**Floor (Z)** slider in the Tiles panel (`PgUp`/`PgDn`, -32..32) sets the level
all tools paint on, floors and walls. The grid and the hovered cell are shown on
that level's plane, one cell up the screen per level.

A floor face above level 0 is drawn at height `level` cells, in the row order
of 3.6 after the walls below it and before the walls standing on its level. It
hides floor shadows but receives none, is lit as ground at its screen position,
and does not collide, block navigation or occlude light: storeys that can be
walked on, ramps and per-level lighting remain project 54.

## 5. Design decisions

- **D1. Faces on grid lines, not a per-tile axis flag on cells.** A flag
  allows only one wall per cell, so a room corner could not be built, and the
  wall's position would change with the view.
- **D2. One-sided faces per block.** A block has its own north, east, south
  and west faces, so the two sides of a wall can differ and a thick wall is a
  block with a top. Rejected: one two-sided slot per line segment, which showed
  a wall from views that should not see it.
- **D3. Rotation inside `view_2d`.** One projection, so picking, gizmos,
  overlays and culling follow without their own cases. Rejected: rotating
  scene objects, which would disturb physics and saved data.
- **D4. `"volume"` opt-in rather than reinterpreting `Upright` maps.** Upright
  maps are also used for props, whose billboards and cell collision must not
  change.
- **D5. A view direction is a camera setting,** so a game can turn the camera
  and reveal the other faces.

## 6. Limitations

- An upright sprite shows the same image from every direction, unless its art
  has several: then the engine picks the side
  ([../64_directional_sprites/DESIGN.md](../64_directional_sprites/DESIGN.md)).
- Asymmetric footprints (colliders, occluders) of billboards with one image
  turn with the world while the image does not.
- A face-on wall in front of a character covers it.

## 7. Integration boundaries

`src/math/view_2d`, `src/scene` (camera, tilemap component/draw/collision/
occluder, sort_order, layer), `src/imgui` (renderer, shadow and occlusion
passes), geometry shaders of both backends, `src/physics`, `src/navigation`,
`src/audio`, `src/game_ui` (`genie.camera`), `src/editor`, `src/mcp`
(`paint_tiles` takes `face`), `docs/perspective.md`, `docs/tilemaps.md`. No
bison or wish change expected.

## 8. Testing

- `view_2d`: round trip in all four headings with and without perspective;
  `north` bit identical; billboard offsets not rotated; `visible_rect`.
- Component: face storage round trip, planar saves unchanged, conversion of
  mirrored faces,
  pages, Make Volume and undo.
- Render (mock renderer): face-on walls share the floor tile's line; a corner
  of two walls shares vertices; side walls absent in ortho and present with
  perspective; faces turned away not drawn; order of an object on both sides of a side wall.
- Physics and navigation: thin wall blocks, doorway passes, no diagonal cut
  past a wall end.
- Screenshots of one room in the four directions on `sdl3_gpu` and `sdl3_gl`.

## Side pitch

The same views with a horizontal camera, and the culling of hidden face planes,
are [../55_side_view/DESIGN.md](../55_side_view/DESIGN.md).
