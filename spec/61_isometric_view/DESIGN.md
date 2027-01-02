# 61_isometric_view -- an isometric look as a view, not a grid

Builds on [../53_view_directions/DESIGN.md](../53_view_directions/DESIGN.md)
(turned views, faces of blocks, draw order),
[../54_tilemap_levels/DESIGN.md](../54_tilemap_levels/DESIGN.md) (levels,
ramps), [../55_side_view/DESIGN.md](../55_side_view/DESIGN.md) (view pitches)
and [../49_fake_perspective/DESIGN.md](../49_fake_perspective/DESIGN.md).
Project-wide decisions:
[../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

## 1. Purpose and scope

Tilesets had an `orientation`: orthogonal, isometric or hexagonal. Only
orthogonal maps got the later features (walls, ramps, levels, the scene grid,
the side view, wall shadows), because each of them needed another
implementation per orientation. Isometric maps were drawn from diamond-shaped
art, on a lattice of their own.

An isometric game does not need another grid. It needs to *look* at the square
grid along its diagonal, as the perspective and the side view are ways of
looking at it. This project

- removes isometric and hexagonal grids from tilesets, tilemaps, collision,
  occluders, navigation, physics, vision, the editor, tools and the demo;
- adds a third **view pitch**, `Isometric`, next to `Top` and `Side`, that
  shows any scene with every feature it has.

Not in scope: hexagonal maps in any form (a view cannot make them), other
angles or ratios than 45 degrees and 2:1, animated turns between views. Tiles
drawn as diamonds and pre-rendered buildings came with `spec/75_buildings/`.

## 2. Model

The view of 53 turns the ground by quarter turns. An isometric view turns it an
eighth more, to the left, and draws ground depth at half its size:

| View Direction | Heading | World +x on screen | World +y on screen | Walls shown (left, right) |
|---|---|---|---|---|
| `North` | `north_west` | down-right | down-left | south, east |
| `East` | `north_east` | up-right | down-right | west, south |
| `South` | `south_east` | up-left | up-right | north, west |
| `West` | `south_west` | down-left | up-left | east, north |

- A square cell is a diamond twice as wide as high (`kIsometricSquash`, 1/2).
- **Heights are not foreshortened**, as in the top view (53): one world unit up
  is `zoom` pixels. Upright cards keep their full size and shape.
- The view direction, zoom, layer parallax and perspective compose with it.

## 3. Architecture

### 3.1 Projection (`view_2d`)

`view_2d` stays the only world <-> screen projection. `view_heading` gains four
diagonals, `view_pitch` gains `isometric`; `heading_for(direction, pitch)` makes
the heading of a view from the two authored fields.

**View space stays metric**: `turn()` is a true rotation, and the
foreshortening is applied only between view space and the screen
(`ground_squash()`). Lights, shadows, occlusion and sight work in world or view
space, so they need no change; what reads positions back from pixels does
(3.3).

Where code needs one of the four authored directions (an array of four, the
walls' axes), it uses `quarter_heading()` and `quarter_turn()`. A screen offset
becomes a ground offset with `ground_vector()`. World rectangles are turned by
their four corners, not two (`turn_rect()`, culling, clip boxes).

### 3.2 Faces

`face_view_of()` shows the two near sides of every block, floors and ramps. With
perspective any side can turn to the viewer near the screen's edges, so all
faces are visited and the drawn quad's winding decides.

Walls are drawn as quads through the same path as the side walls of 53. A face
normal turned by an eighth is not axis aligned, so the geometry pass gets a turn
code per vertex (quarter swap, eighth turn) and turns normal-map texels with
it. The G-buffer's facing byte marks the two sides (252 and 253 of 255), so
lighting knows the wall's real normal for its light-behind test.

### 3.3 Lighting, shadows, sight

- The lighting pass rebuilds a pixel's ground point from the screen; a `ground`
  uniform gives it the foreshortening.
- Ground shadows are projected in view space and drawn through the view, so
  they foreshorten with the ground.
- A shadow falling on a wall was a one-dimensional problem along the screen's x
  axis. For an angled wall, light and caster are first rotated into the wall's
  plane (`shadow_receiver::axis`) and the same code runs there.

### 3.4 Draw order

The order of 53 goes row by row, and rows do not exist here: a wall runs across
many depths, so no single depth value per item sorts a character next to it.
`volume_rows::lattice` selects another algorithm (`lattice_draw_order()` in
`src/scene/tilemap_draw.cpp`):

1. The screen is divided into **columns** half a diamond wide. A cell's floor
   covers two of them, each near side one. Within a column the faces have one
   correct order: from the far cell to the near one, bottom up. Each column
   gives a chain "drawn before".
2. Each **object** is tied into the chains of the columns its card covers:
   after the last face it stands in front of or on, before the first face after
   that which stands in front of it. The test uses the face's own side (past
   its line in u or v; standing at or above its floor), never its depth. A
   ramp is a floor whose high edge also hides the lower objects behind it.
3. A **topological sort** (Kahn) with a depth-ordered queue emits everything;
   items with no tie between them go far to near, faces before objects, so the
   floor in front of an object does not cut its feet.
4. A card much wider than a cell in the corner of two walls can be in front of
   one and behind the other, a cycle. Then the farthest waiting item is drawn:
   every item is always drawn exactly once.

The cost is O(n log n) in visible faces plus the columns an object covers.
Ground floors are drawn first, as in the other views; ramps, on level 0 too,
are faces of their cells.

*Alternatives.* Sorting by `x + y` (the usual isometric order) is wrong as soon
as walls are longer than a cell, levels exist, or an object stands beside a
wall. A depth buffer would solve faces, but sprites are blended cards sorted
with the rest of the layer, and the other views do not use one.

### 3.5 Editor and scripts

- The Scene view's view mode menu picks `Top`, `Side` or `Isometric`. Overlays,
  gizmos, picking and tile tools go through `view_2d`, so they work unchanged;
  the wall brush picks the side by the half of the cell the pointer is over,
  because two sides show.
- `genie.camera.pitch` is `"Isometric"`; `view_to_world()` keeps lengths on the
  ground (a stick moves a character at one ground speed in every direction).

## 4. Removing isometric and hexagonal grids

`tile_grid` keeps a cell size and nothing else. A tileset's `"grid"` is its
`"tile_size"`. `"orientation": "Orthogonal"` is still accepted in sources, as
older ones have it; any other value fails the bake with a message that names the
View Pitch. The baked `.tileset` version is 2. There is no converter: isometric
and hexagonal art is drawn as diamonds and hexagons. (Diamond art can since be
mapped onto square cells: `spec/75_buildings/DESIGN.md` section 3.7.)

## 5. Limits

- Post effects that rebuild world positions from the screen (the shader prelude
  of [../34_post_processing](../29_post_processing/)) do not know the turned or
  foreshortened ground, as in the other turned views.
- MCP reads the Scene view's direction but cannot set its pitch.
- 3.4, step 4: very wide cards in corners.

## 6. Tests

- `src/math/tests/test_view_2d.cpp`: diamonds, heights, the four directions,
  inverse projections with and without perspective, visible and turned bounds.
- `src/scene/tests/test_tilemap_draw.cpp`, `IsometricDrawOrder.*`: random blocks
  of up to three levels, with ramps between them and objects on them, painted in the computed order and
  compared pixel by pixel with the nearest surface on the line of sight; long
  walls, parapets, ramps, cycles.
- `src/imgui/tests`: walls, picking, the wall brush and shadows on angled walls.
- `tests/test_demo_lighting.cpp`: the `tilemap_isometric` scene on both
  backends.
- `src/assets/tests/test_tileset_asset.cpp`: other orientations are refused.
- `src/imgui/tests/test_tilemap_render.cpp`: ambient occlusion (spec 60) needs no
  code of its own here.
