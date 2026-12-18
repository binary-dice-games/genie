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
isometric and hex wall faces (their edges are not screen aligned), two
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

A **wall face** is a vertical rectangle standing on one grid line segment. An
**X wall** runs along x, a **Y wall** along y. A wall face has zero thickness
and one tile, seen from both sides.

| Surface | Face-on views (ortho) | Side views (ortho) | Side views (perspective) |
|---|---|---|---|
| Floor tile | visible, rotated with the view | visible, rotated | visible |
| Wall face | visible, upright | edge on: not drawn | visible as a trapezoid |

So in a `North` view with perspective, Y walls appear, converging toward the
vanishing point, and X walls look as they do today.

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

`TilemapComponent` gains `"volume"` (`bool`, default `false`).

- **Planar** (`false`): exactly today's map. An `Upright` planar map is a set
  of billboards (props, trees) that face the viewer in every direction. In a
  turned view a stamp's pieces share the stamp's floor centre as billboard
  base, so a stacked stamp does not split.
- **Volume** (`true`): cells hold faces; `"ground_orientation"` is ignored.
  Orthogonal grids only, on an unrotated, positively scaled object; otherwise
  one warning and the map draws nothing. `"flip_x"`/`"flip_y"` are ignored
  with a warning.

Faces of cell `(x, y)`, which spans `[x, x+1] x [y, y+1]` in cell units:

| `tile_face` | Surface | Canonical position |
|---|---|---|
| `floor` | the cell | the cell |
| `wall_x` | X wall | the cell's south edge, line `y + 1` |
| `wall_y` | Y wall | the cell's west edge, line `x` |

Each grid line segment has one slot per **level**. A level is one cell tall: a
wall face of level `L` spans heights `L` to `L + 1` cells. Tall walls are
stacks of faces, and a wall stamp is one: its bottom row is on the current
level, the next row on level `+1`, and so on. In this project floors and
characters are on level 0 only, so only level-0 faces collide, block
navigation and occlude; a column of stacked faces casts one shadow card of
their total height. Project 54 adds floors on upper levels and ramps.

A wall tile's stored value is the tile id, with bit 30 (`kTileMirrored`) set
when the image must be mirrored along its edge in the canonical orientation
(X wall seen from the north view, Y wall seen from the east view). Tile ids
stay below 2^23 (30 section 5.6). Painting sets the bit so the wall looks as
painted from the painting side; from the other side it is mirrored, like a
real plane, which keeps a multi-tile facade continuous.

### 3.4 Storage

A volume map's chunk entry is `[cx, cy, face, level, 256 ids]` (floor faces
use level 0 until project 54). A planar entry stays `[cx, cy, 256 ids]`, so saved maps are
untouched. Pages (45) hold their own entries. Chunk indices and revisions are
keyed by `(cx, cy, face, level)`.

`get_tile`, `set_tiles`, `erase`, `fill` and `bounds` take trailing optional
`face` (key, default `floor`) and `level` (default 0) after `page`. `world_to_edge(x, y) ->
[cx, cy, face]` returns the nearest grid line segment. Planar maps reject a
face other than the default.

### 3.5 Drawing a wall face

The face's image is anchored as an orthogonal tile (30 section 6.5): its left
end at the edge's end that is screen left when seen face on, `cell width`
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

1. All floor faces (the ground).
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
  strip on its edge, `"wall_thickness"` wide (map field, default 4 world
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
- **Tiles panel:** for a volume map a face selector **Floor / Wall** (`T`
  toggles). The wall axis follows the view: there is no second choice to make.
- **Painting on a wall** targets the near (screen bottom) edge of the hovered
  cell, so the preview stands where the tile will:

  | View | Writes |
  |---|---|
  | `North` | `wall_x` of `(x, y)` |
  | `East` | `wall_y` of `(x, y)` |
  | `South` | `wall_x` of `(x, y - 1)`, mirrored |
  | `West` | `wall_y` of `(x + 1, y)`, mirrored |

  Brush and rectangle draw runs of wall along the screen's horizontal axis;
  stamps lay their columns along the run and their rows upward: the bottom
  row on the current level (0 until 54), each row above on the next level, as
  one undo step. Eraser and picker act on the selected face kind. Terrain autotiling
  applies to floor faces only.
- **Side walls** are edge on in the Scene view, so an overlay marks them as
  thin lines (View menu, "Side Walls", default on).
- **Make Volume** (Inspector button, confirmed, undoable): `Flat` maps become
  floor faces; `Upright` maps become `wall_x` faces, with the stacked pieces of
  a stamp (49 section 3.4) on successive levels of one line. The dialog states that
  wall collision changes from whole cells to thin strips. Create > 2D > Tilemap
  keeps creating planar maps; a second entry creates a volume map.

## 5. Design decisions

- **D1. Faces on grid lines, not a per-tile axis flag on cells.** A flag
  allows only one wall per cell, so a room corner could not be built, and the
  wall's position would change with the view.
- **D2. One image per wall, mirrored behind.** The views that show an axis
  show the same walls, as requested. Separate inside and outside images would
  double the slots; it can be added later as two more faces.
- **D3. Rotation inside `view_2d`.** One projection, so picking, gizmos,
  overlays and culling follow without their own cases. Rejected: rotating
  scene objects, which would disturb physics and saved data.
- **D4. `"volume"` opt-in rather than reinterpreting `Upright` maps.** Upright
  maps are also used for props, whose billboards and cell collision must not
  change.
- **D5. A view direction is a camera setting,** so a game can turn the camera
  and reveal the other faces.

## 6. Limitations

- Upright sprites show the same image from every direction; directional art is
  the game's job.
- Asymmetric footprints (colliders, occluders) of billboards turn with the
  world while the image does not.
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
- Component: face storage round trip, planar saves unchanged, mirrored bit,
  pages, Make Volume and undo.
- Render (mock renderer): face-on walls share the floor tile's line; a corner
  of two walls shares vertices; side walls absent in ortho and present with
  perspective; order of an object on both sides of a side wall.
- Physics and navigation: thin wall blocks, doorway passes, no diagonal cut
  past a wall end.
- Screenshots of one room in the four directions on `sdl3_gpu` and `sdl3_gl`.
