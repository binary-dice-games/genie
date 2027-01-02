# Tilemaps

genie paints 2D levels from a **tileset** (`.tileset`, an asset built on a
texture atlas, generated at build time) onto **tilemaps** (a `TilemapComponent` on an object), in
the spirit of [Tiled](https://www.mapeditor.org/). Cells are square or
rectangular; for an isometric game, look at the same map with an
[isometric camera](perspective.md#isometric-view). Design: [spec/30_tilemaps/DESIGN.md](../spec/30_tilemaps/DESIGN.md).

The demo project has several tilemap scenes (hub entry "Tilemaps", Tab cycles
them): `tilemap` (terrain painting and a village of house stamps),
`tilemap_platformer` (ramps), `tilemap_volume` and `tilemap_volume_perspective`
(the same level [from the side](#side-view-platformers)), `tilemap_isometric`
(an ordinary map with walls and two levels in an isometric view),
`tilemap_shadows` (stone-wall tiles casting shadows, see [Shadows](#shadows)),
`tilemap_ambient_occlusion` (see [Ambient occlusion](#ambient-occlusion)) and
`tilemap_blocks` (an island built from [colored shapes](#blocks), no tileset)
and `tilemap_buildings` (an isometric town of [buildings](#buildings) on diamond roads).

Maps made in Tiled itself can be [imported](importing.md).

## Concepts

| Term | Meaning |
|---|---|
| **Tile** | One atlas image with an id, an optional group, its four corner groups and properties. |
| **Terrain group** | Grass, sand, water...: painting a terrain picks one of its full tiles at random (by `weight`) and the transition tiles around it. |
| **Transition tile** | A tile whose corners belong to two groups (grass in the top-left corner, water elsewhere). Painting chooses it automatically. |
| **Stamp group** | A multi-tile object placed whole: a house sliced into 4 x 4 pieces, or a single-tile prop (rock, well). Variants are alternative layouts of the same size. |
| **Property** | A typed value per tile, inherited from its group, then the tileset default. Built in: `collision`, `ramp_heights`, `nav_cost`, `occluder`, `one_way`, `ambient_occluder`. |

## The scene grid

Every scene has one cubic grid, the scene's **Cell Size** (default 32): a
level is one cell tall, and physics and navigation keep one slice per level
(or per depth row in a side-scroller). A map's cells lie on that
grid, so maps of a scene always agree on levels and rows. Design:
[spec/56_scene_grid/DESIGN.md](../spec/56_scene_grid/DESIGN.md).

- A map's position stays as authored, but its tiles snap to the nearest grid
  point: drag a map and its tiles jump cell by cell. Rotation and scale of a
  map's object are ignored (with a warning).
- Smaller detail tiles subdivide the scene cell: **Cell Divisions** (1..8)
  says how many map cells span one scene cell; 0 picks it from the map's
  **Cell Size** or the tileset's tile size (16 px tiles on a 32 px grid use
  2). A map with walls, ramps or upper levels always uses the scene cell.

**Snap to Grid** (toolbar, or View > Snap to Grid) makes the Move tool put the
object's **Floor Pivot** (its position when it has none) on this grid: at the
nearest cell centre or corner on the floor, and at the nearest half cell when
dragged along one axis, height included. A tilemap snaps to corners. Holding
Ctrl while dragging does the same without the button. Assets dropped into a
view land the same way.

## Making a tileset

A tileset is a baked asset, like an atlas: the `tileset` toolchain generates
the `.tileset` from a `.meta` and the file names of an atlas's source images.
Tile properties can be painted in the Inspector ([Editing a
tileset](#editing-a-tileset)); everything else comes from the `.meta` and the
images, so edit those and rebuild (Assets panel rebuild, or any build).

1. **Art.** Put the images in an atlas source directory as usual
   ([demo_content.md](demo_content.md)). To use a large drawing as a stamp,
   slice it in the atlas `.meta`; each piece becomes an image named
   `<image>@<col>,<row>` (fully transparent pieces are dropped):

   ```json
   {"toolchain": "texture_atlas", "sources": [{"role": "images", "path": "tiles"}],
    "output_name": "tiles", "filter": "nearest", "padding": 2,
    "slices": [{"image": "house", "tile_size": [32, 32]}]}
   ```

   `"offset": [x, y]` skips a margin and `"spacing": [x, y]` the gaps between pieces. For
   pictures of other sizes on the same sheet, see [game_ui.md](game_ui.md#pictures-from-one-sheet).

2. **Declare the tileset** in, say, `assets/tilesets/terrain.meta`:

   ```json
   {
     "toolchain": "tileset",
     "sources": [{"role": "images", "path": "../textures/terrain"},
                 {"role": "atlas", "path": "../textures/terrain.meta"}],
     "atlas": "textures/terrain.atlas",
     "grid": {"tile_size": [32, 32]},
     "properties": [{"name": "footstep", "type": "string", "default": "grass"}],
     "terrains": [{"name": "grass"},
                  {"name": "water", "properties": {"collision": "Full"}}],
     "transitions": ["edge-{a}-{b}-{bits:02}"],
     "stamps": [{"name": "house", "anchor": [1, 3],
                 "row_properties": {"3": {"collision": "Full"}}}],
     "tiles": {"tile-grass-1": {"weight": 0.6}}
   }
   ```

| `.meta` key | Tiles it generates (names without the `_color` channel suffix) |
|---|---|
| `terrains` | Full tiles of the terrain: each name in `images` (default `tile-<name>`) and its numbered variants `<image>-<n>`. |
| `transitions` | For each pair of terrains `{a}`, `{b}`: every image matching the pattern. Bit *i* of `{bits}` (`{bits:02}` zero-padded) marks corner *i* as `{b}` (top-left 1, top-right 2, bottom-right 4, bottom-left 8). All zeros / all ones are full tiles of `{a}` / `{b}`. |
| `stamps` | One variant per image in `images` (default the stamp's name) and its numbered variants; a sliced image gives one tile per opaque piece. Also `anchor` (default bottom-left), `row_properties`, `variant_weights`. |
| `buildings` | Boxes of cells with a picture per view ([buildings](#buildings)). |
| `loose` | Images placed only by exact painting (ramps). |
| `tiles` | Overrides by image name: `weight`, `properties`, `frame_rate`. |

Terrains and stamps take `name`, `color` and `properties`. Their group ids
(used by scripts) are their 1-based positions, terrains first, so append new
ones at the end of their list (a new terrain shifts the stamp ids). An
animated image (`tile-water_color_flow_01`, ...) becomes one animated tile at
`frame_rate`. Tile ids are hashes of the group and image names, so adding or
removing images keeps painted maps intact; renaming an image or group does
not. A name that matches no image fails the bake.

Terrains with no transitions between them are joined through an intermediate
terrain when one exists (sand to water through grass); otherwise the cell is
reported unresolved.

### Collision

| `collision` | Solid part of the cell |
|---|---|
| `None` | Nothing (default). |
| `Full` | The whole cell. |
| `RampRight` | Below a slope rising to the right. |
| `RampLeft` | Below a slope rising to the left. |
| `Sprite` | The collider drawn on the tile's image in its atlas ([sprite properties](animation.md#sprite-pivots-and-colliders)); the whole cell when the image has none. |

`ramp_heights` `[low, high]` (fractions of the cell height, default
`[0, 1]`) makes gentle slopes over several tiles: `[0, 0.5]` then
`[0.5, 1]`. Neighbouring solid cells and continuing
ramps merge into one shape, so bodies roll along without catching on tile
seams. In a side view a body also slides past the seams of shapes that stay
apart, such as a wall on a floor face. Set collision on a group (water) or on single tiles (a house's
walls but not its roof). The navigation bake treats solid tiles as walls
and multiplies costs by `nav_cost`.

## Editing a tileset

Select a `.tileset` in the Assets panel: the Inspector shows its **Tiles**
section, which lists the terrains, the transition tiles, the loose tiles and
the stamps (each variant laid out as it is placed) as thumbnails.

The tool buttons at the top choose the property to paint, each drawn like what
it paints: collision (red square), ramp heights (orange slope), light occluder
(yellow outline), nav cost, [ambient occluder](#ambient-occlusion), tile weight, then any custom property, and an
eraser. Only the chosen tool's overlay is drawn on the tiles, so a click shows
at once: collision as a red solid, orange ramp or green sprite-shape cell,
the occluder as a yellow cell, nav cost as a tinted cell with `x2.5`, weights
as `w 0.3`, other values as text. A white dot marks a value the tile sets
itself rather than inherits.

| Control | Effect |
|---|---|
| **Value** | What the tool paints (a combo for `collision`, `occluder` and `ambient_occluder`). |
| **Tiles / Whole groups** | Paint single tiles, or the group the clicked tile (or group header) belongs to. |
| **Group**, **Tile size** | Show one group, the transitions or the loose tiles only; resize the thumbnails. |

Click or drag to paint (a stroke is one undo step); right click, or the
eraser, clears the value so the tile inherits its group's again. Hover a tile
for its resolved properties and where each comes from (tile, group or
default); click it to list them below with a **clear** button on its own
values.

Where the edit goes depends on the tileset's source:

- **Generated** (a `"tileset"` `.meta`): the same keys you would write by
  hand, `"tiles"` overrides by image name and `"properties"` on the
  `"terrains"`/`"stamps"` entry. The generator stays the source, the edit
  shows at once and reaches the game at the next rebuild.
- **Definition source or none** (a `tileset_definition` `.meta`, or only a
  baked `.tileset`): the definition is written to `<name>.tileset.json`, with
  a `.meta` created if needed, and rebaked immediately. The first edit of a
  baked-only tileset turns it into a hand-edited definition (see
  [Tileset definition](#tileset-definition)).

## Painting a map

Create > 2D > Tilemap makes an object with a `TilemapComponent`; drop a
`.tileset` from Assets on its `tileset` slot in the Inspector. One
tilemap holds one tile per cell, so put ground on one tilemap and stamps
with transparent edges (houses, trees) on a second one above it. A
tilemap's floors are the ground on every layer: on a `YSort` or `Axis`
layer they are drawn under everything of their sort order. For upright art
characters walk in front of and behind (a house front, a tree), use a
[tile sprite](#tile-sprites) with **Sort Per Tile** on, or walls.

With the tilemap selected, the Tiles panel (Window > Tiles, or the "tiles"
toolbar toggle) shows its terrains, stamps and tiles. Click a terrain or
tile, or pick a stamp from the **Stamps** list, to choose the brush. With a
stamp chosen, the panel shows it laid out below: drag over it to paint only
that part (drag over all of it for the whole stamp again). The **Tile size**
slider sets the size of the previews (64 px by default).

| Tool | Key | Effect |
|---|---|---|
| Brush | B | Paint while dragging, N x N cells (brush size 1-9). Stamps: one per click, or each time the drag clears the last one. |
| Rectangle | R | Drag a rectangle, paint on release. |
| Fill | G | Fill the connected region of the same terrain or tile. |
| Eraser | E | Clear cells; an intact stamp is erased whole (Shift: one piece). |
| Picker | I, or Alt-click | Take the terrain, stamp or tile under the cursor as the brush. |

Shift while painting a terrain places its full tiles without transitions.
`[` and `]` cycle a stamp's variant (default random). View > Tile Grid
toggles the tile tools' guides. Each stroke is one undo step.

**Show tile edges** in the Tiles panel outlines every tile of the selected map
that faces the view, floors, walls and ramps alike. The lines are part of the
scene: tiles and objects in front hide them, so they read as the map's mesh.

## Walls, ramps and levels

A tilemap on the scene cell (Cell Divisions 1) has, besides the
floor tiles of its cells, the four side faces of the block on each cell,
`north`, `east`, `south` and `west`, stacked in levels one cell tall, plus
ramps and floors on upper levels: just paint them. Subdivided maps and
tile sprites hold floors of level 0 only (the Tiles
panel hides the face buttons, and painting a face is refused). A map with
walls ignores `flip_x`/`flip_y`. Design:
[spec/57_one_tilemap_model/DESIGN.md](../spec/57_one_tilemap_model/DESIGN.md).

**Faces.** A face is addressed by cell `(x, y)`, level and face name, and is
seen only from outside its block: `south` looking north, `north` looking
south, `west` looking east, `east` looking west. A wall seen from both sides
needs both faces (`south` of one cell and `north` of the next share the line).
The bottom of a block is its `floor`; its `top` is the floor one level up.

**Painting.** In the Tiles panel choose **Floor**, **Wall**, **Sides** or
**Top** (`T` cycles): the dashed cube buttons, with the painted faces
filled. A wall goes
on the near (screen bottom) edge of the hovered cell, the face of that block
turned to you, so turn the view (`,` `.`) to paint the other faces. Brush and rectangle draw runs of wall; a
stamp's rows go up one level each; one stroke is one undo step. Faces have no
thickness, so walls seen edge on do not show in the Scene view (View > Side
Walls marks them if you want).

**Thick walls and top faces.** Think of the grid as blocks, each tile one face
of a block. A wall with thickness is at least one cell: choose **Sides** to
paint all four side faces of the blocks under the brush or rectangle (a
stamp gives each face one of its columns), then **Top** to paint over them. Top paints the upper face of the blocks
on the active **floor** (the grid gizmo below, `PgUp`/`PgDn`), which is the floor of
the level above; hover where the top face is drawn, one cell up the screen.
For a wall two levels tall, set the floor to 1. Raised floors do not collide;
navigation walks on them (below).

**Floors and slices.** The grid gizmo in the bottom-left corner of each Scene
view holds one selected index per grid axis, and every Scene window paints on
the one its view cuts:

| Knob | Painted from |
|---|---|
| **Z** (floor, blue) | `Top` and `Isometric` views |
| **Y** (depth row, green) | `Side` views looking north or south |
| **X** (column, red) | `Side` views looking east or west |

The gizmo shows while the toolbar's grid is on, a tile tool is selected or the
scene is sliced, whether or not you are editing tiles. Its arms point the way
each axis runs in that view, toward larger numbers, so they turn with the view
direction, isometric and 3D. Drag a knob along its arm
(or scroll over it) to select the floor, row or column; `PgUp`/`PgDn` move the
one of the view under the mouse.

**Slicing.** Click the lettered box at the end of an arm (`H` for the axis of
the view under the mouse) to slice the scene there: only the selected floor,
row or column stays solid. Drag the two bars beside the knob to show more
before and after it, for example two floors below the selected one. The button
in the gizmo's corner chooses what happens to the rest: **Fade** draws it
faintly, **Hide** leaves it out, and it can then not be clicked either, so you
can look into a building by hiding its upper floors. Several axes can be sliced
at once. Slicing applies to tiles and objects in the Scene views, never to the
Game view.

Floors below 0 are underground: the ground is drawn over them, so slice the Z
axis to see them. Navigation does not walk on underground floors.

**Several views.** **Window > Scene 2**, **Scene 3** and **Scene 4** open more
views of the same scene. They are ordinary windows that dock anywhere (by
default in a grid with the first), and each has its own 2D/3D, Top/Side/Isometric,
direction, render mode and camera, so you can paint the floor in one and the
walls in another. Every tool works in all of them; menus and shortcuts act
on the view you clicked last.

While a tile tool is active, every view shows the ghost of what a click would
paint, outlined in the views the pointer is not over, where a face may be edge
on. Each view also shows what the others do: the block
under the mouse as a yellow box, and the slices the other open views paint on as
strips (floor blue, front slice green, side slice red). Turning off the tile grid
(View menu) hides them.

**Ramps.** A ramp is a third kind of face beside floors and walls: a floor
that rises from its level to the next. Choose **Ramp** in the Tiles panel and
paint on the active floor like a floor tile. The ramp rises the way the view
looks; click it again with the same tile to turn it clockwise, a quarter turn
per click. **Rises toward** fixes a world side for new ramps instead (North,
East, South, West). Contiguous
ramp cells of one direction and level form a run that rises exactly one level
over its length, so longer runs are gentler; the tile image's top points
uphill. A cell holds one floor or one ramp per level: painting one replaces
the other (one undo step). The Scene view draws an arrow pointing uphill on
every ramp, since in a flat top view a ramp otherwise looks like a floor.
Faces are named `ramp_north`, `ramp_east`, `ramp_south` and `ramp_west` by the
side they rise toward.

**Walking between levels.** Navigation bakes one grid holding every level, a
navigation volume: level 0 is open within the bounds as before, other levels
only where a floor or ramp is. A ramp is entered and left only along its
slope, from its low end on its own level or from the level above at its top
end, so its sides are closed and no path cuts across it. The scene's **Nav Agent
Radius** narrows a ramp beside walls, but the wall it leads onto does not close it. `find_path` takes
`start_level` and `end_level` and returns each point's `level`; the nav
overlay shows the active Level, with a tick on ramp cells. A floor directly
above a ramp is ignored. Static bodies, terrain zones,
dynamic obstacles, blocking floor tiles and walls act on their own level (an
object's level is the scene cell holding its height, `position.z`). Two options widen a path:
`allow_drops=True` lets a walker step off a floor's edge and fall to the
floor below (as a FloorAgentComponent does), and `allow_flight=True` flies
through the air between levels: up and down where no floor is in the way, at
most one level above the highest floor.

**Levels in physics.** In the `Floor` physics plane each level is its own
physics world: bodies, triggers, floors and walls of different levels never touch.
A ramp belongs to both levels it joins: thin guards line its sides in both,
and its ends stay open. Add a **FloorAgentComponent** to a character to walk
it up and down ramps: after every physics step it sets the object's
height (`position.z`) to the ramp's height under it, or its level's floor. Off
a ledge it falls to the highest floor below over the following frames,
accelerating by the scene's **Gravity** (`"gravity"`, world units per second
squared, default 980; 0 drops it at once); it can still move sideways while
falling and lands on whatever floor or ramp it is over. Scripts get
`on_falling()` when it leaves the edge and `on_landed(height)` with the
distance fallen in world units, e.g. for fall damage. While it stands on a ramp its rigidbody is
simulated in the worlds of both levels the ramp joins, so walls and bodies of
either stop it. It leaves the ramp on the level of the end it walks off: at
the top its level changes, its rigidbody moves to the upper level's world,
and scripts get `on_level_changed(level)`. A character needs the component
to climb ramps; for a body without it a ramp is a solid block on both
levels it joins. It works for bodies moved by velocity and objects
moved by script alike. `genie.physics.ray_cast(..., level=1)` casts in one
level. A side-scroller (`Vertical` physics plane) has a world per depth row;
nothing moves bodies between rows yet.

**In the game.** Walls are drawn standing when turned to the viewer; under
[ground perspective](perspective.md) also those seen from the side. A wall tile whose
`collision` is not `None` is a thin solid strip `"wall_thickness"` world units
wide (default 4) that physics and navigation respect, so a doorway is just an
empty edge. Walls cast shadows, and those with an `occluder` block light. They
collide, block paths and [block light and sight](occlusion.md#levels) on their own level.
Side walls do not receive shadows.

Scripts and MCP paint walls with the `face` (`floor`/`bottom`, `top`, `north`,
`south`, `east`, `west`, `ramp_north`, `ramp_east`, `ramp_south`, `ramp_west`) and `level` arguments of the tile methods and
`paint_tiles`; `world_to_edge(x, y)` returns the cell and its nearest side.

### Blocks

Every cell of a level can also hold a **block**: a shape from a palette in a solid,
shaded color. Block out and play a scene with colors alone, without a tileset,
then paint its tiles. Design:
[spec/71_block_shapes](../spec/71_block_shapes/DESIGN.md).

| Group | Shapes (`name` in scripts and MCP) |
|---|---|
| Full | Thin wall (`thin_wall`), Cube (`cube`), slabs (`slab_low`, `slab`, `slab_high`: 1/4, 1/2, 3/4) |
| Slopes | Ramp (`ramp`), Wedge and its low and high halves (`wedge`, `wedge_low`, `wedge_high`), roof corners (`outer_corner`, `inner_corner`), `stairs`, `gable`, `pyramid` |
| Walls | `diagonal`, `half`, `panel` |
| Round | `cylinder`, `column`, `pole`, `rounded`, `quarter`, `cone`, `dome`, `barrel`, `rounded_edge` |
| Flat | `card`, `sheet`: upright pictures without thickness |

**Building.** In the Tiles panel, or with the cube button of the Scene toolbar,
switch to **Blocks**. The map then shows in solid colors without lights (**Show
tiles** brings them back). Pick a shape and a color and paint with the usual tools:

- `[` and `]` turn the shape, **Flip** turns it upside down. Until you turn it, a
  slope rises the way the view looks.
- Click a block with its own shape again to turn it clockwise, a quarter turn per
  click, as with ramps; drag on to lay a line facing the same way. Shift-click
  places against it instead, to stack or extend shapes that turn. Shapes that look
  the same turned, such as cubes and cylinders, stack with a plain click.
- **On surface** places against the face under the pointer: click a block's top to
  stack, its side to extend. Off, it paints the active level. **Height** places
  several levels at once.
- **Thin wall** adds the side of the cell the view faces, 1/16 of a cell thick.
- **Recolor only**, Pick (Alt-click), Fill and Rectangle work on blocks. Erase takes
  the block and its tiles.
- Right-click a color to edit it: every block that uses it changes. A map has up to
  63 (`block_colors`).

**Painting.** A block shows the tiles of its cell's faces: the north, south, east and
west walls of its level, and its top, the floor one level up. Each face of a
shape is given one of them, the same in every view: the slope of a wedge takes
the top's tile, a cylinder's round side the four walls', and a dome's cap the top's. In **Tiles** mode the
faces that share the tile under the pointer light up, and painting sets it.
Reshaping a block keeps its tiles, and painting keeps its shape. A wall painted
where there is no block is a thin wall, as in maps made before blocks.
Unpainted faces show the color; with color 0 they are not drawn.

**Upright objects.** Barrels, trees, fountains and signs are pictures, not solids: use the
flat shapes, whose tile's transparent parts are see-through, in the shadow too.
A **Card** stands in the middle of its cell and always turns to the viewer, as an
upright sprite does; for objects one cell wide, stacked for tall ones. A **Sheet**
keeps its direction, so sheets side by side join into one wide picture (a fountain, a
fence, a banner) that turns with the scene. Paint one side and it shows from all: a Card
the same picture from every view, a Sheet its mirror image on the back. Paint the
others too, with `paint_tiles` and its `face`, for art per direction. Set color 0, or paint
them, to hide the colored rectangle.

**Reference tiles.** To draw art for a shape, start from its reference tiles: the
outlines of the shape's faces as they land on the tile, one image per side. Pixels
outside the outline are never seen. **Export reference tiles** in Blocks mode
writes them as PNGs, at the tileset's tile size or a multiple of it, into the
project's `reference_tiles/<shape>/<side>.png`; use one as a layer in the paint
program. **Show guides** in Tiles mode outlines the blocks in the scene and shows
the reference tile of the side under the pointer over the tile in hand. All of
them: [overview](../spec/71_block_shapes/reference_tiles/overview.png).

**In the game.** Blocks are solid in their own shape, painted or not. The
**Collision** setting changes that: *From its tiles* (solid if one of its tiles
is), *None* for decoration. A [floor agent](#walls-ramps-and-levels) steps on tops up
to 1/4 of a level above it, so it climbs stairs and low slabs, and walks ramps and
wedges between levels; navigation does the same. A ramp may also be a row of blocks,
such as a Low wedge and then a High wedge. It must reach the next level, or paths
treat it as a wall. A cone's or a column's shadow,
its [blocked light](#blocking-light) and its lit side follow its form. Blocks cast
shadows only if the map's `cast_shadows` is on.

Limits: raised tops do not receive shadows, and a sprite wider than the room left
beside a shape can be cut by it. Subdivided maps and tile sprites take no blocks.

### Buildings

A **building** is a box of cells (say 3 x 2 cells and 2 levels) placed as one
thing and drawn with **one picture per view**, pixel for pixel: pre-rendered
isometric art, or a house for a top-down game. Where there is no picture it shows
as shaded blocks in its color, so a town can be laid out first and drawn later.
See `scenes/tilemap_buildings.scene` (T turns the view).

**Without art.** In the Tiles panel, **New building** takes a name, a size and a
color and adds it to the tileset's `.meta`; build the assets to use it. It proposes
the size of the blocks the pointer was last over.

**Placing.** Choose it from the Buildings list. The ghost turns red where another
building is in the way. A click places one, a drag several, the rectangle tool fills
an area; `[` and `]` (or **Turn left/right**) turn it. It replaces the blocks and
walls in its box and keeps the ground. Over blocks of its size it takes
their place, so a block-out is replaced click by click. The eraser and the picker
take whole buildings, from any visible pixel.

**Drawing one.** **Export guides** writes the box's outline at the art's scale, one
PNG per side, into `reference_tiles/buildings`: draw over it on another layer. A
picture of the guide's size needs no pivot; any other names the pixel that stands on
the near corner of the box (isometric) or the middle of its near edge (top, side) in
its atlas's [`"pivots"`](animation.md#sprite-pivots-and-colliders). It may leave the box: antennas, awnings, trees.

```json
"grid": {"tile_size": [64, 64], "isometric_width": 128},
"buildings": [
  {"name": "house", "box": [2, 2, 1]},
  {"name": "factory", "box": [3, 2, 2], "shadow": "None", "solid": ["###", "##."],
   "images": ["factory", {"isometric": "factory-b", "top": "factory-b-top"}]}
]
```

| Key | Meaning |
|---|---|
| grid `isometric_width` | Width in pixels of one cell's diamond in the isometric art, a multiple of 4. Top and side art uses `tile_size`. |
| `box` | Cells along x and y, and levels, with the front facing south; 1 to 32 each. |
| `images` | One entry per variant (default one, the building's name): an image, or one per view (`isometric`, `top`, `side`). |
| `solid` | One text per row of cells, north first: `#` stops bodies, `.` lets them into the lowest level. Default all solid. |
| `shadow` | `Picture` (default): the shadow has the outline of the picture, or of the box where a view has none. `Box`: always the box. `None`, for art with its own shadow. Shadows need the map's `cast_shadows`. |
| `color`, `variant_weights` | Of the blocks; how often each variant is picked. |

**Directions.** A game with one view needs one picture, `house_color.png`: the
building with its front to the south (in the isometric view, at the lower left). To
turn buildings or the view, add pictures of the other sides, named by where the front
looks on the screen and listed in the atlas's `"directions"`
([directional sprites](perspective.md#directional-sprites)):

| View | Pictures |
|---|---|
| `Isometric` | `house-down-left`, `house-down-right`, `house-up-right`, `house-up-left` |
| `Top`, `Side` | `house-down`, `house-right`, `house-up`, `house-left` |

A side without a picture shows blocks. Without side art the `Side` view shows the
front part of the top picture. Animated images play like any tile.

**In the game** a building is its box: characters pass behind and in front of it
rightly, bodies and paths go round it, and it can [block light](#blocking-light).
Its roof is no floor; paint one on the level above to walk there. A picture is
lit as one upright sprite and receives no shadows. Buildings never overlap, and need
a map with Cell Divisions 1.

### Ground drawn as diamonds

Roads and grass drawn as 2:1 diamonds can be painted as floors. List their images in
the atlas's `.meta`, where a final `*` stands for any ending:

```json
"diamonds": ["road-*", "tile-grass"]
```

Use them in terrains, stamps and loose tiles like square images, in the same tileset
if you like. In the isometric view each pixel shows as drawn; in other views they turn
with the ground. Draw them `isometric_width` wide and half as high. The bake makes the
diamond's edge opaque, so no gaps show between tiles; keep transparent parts
further inside. For ground with thickness use a building of one cell.

Both are sharpest with the scene's **Isometric Cell Width** and the camera's **Pixel
Snap**: [isometric art on whole pixels](perspective.md#isometric-art-on-whole-pixels).

## Pages: animated characters and objects

A tilemap holds **pages**, each its own set of tiles; only the active page
is drawn, collided, casting shadows and baked into navigation. Animated
tiles keep animating, so one page per animation makes a character: import
its sheet ([importing.md](importing.md)), paint each animation on its own
page, and switch pages to change what it does.

The page bar at the top of the Tiles panel chooses, adds (**New**),
duplicates (**Copy**) and deletes pages; **Page name** renames one (press
Enter). Every tile tool paints on the shown page, and each change is
undoable. The Inspector's **Page** dropdown chooses the page too.

```python
body = obj.tilemap                 # a TileSpriteComponent
body.play('walk_left')             # from its first frame
body.flip_x = True                 # face the other way
body.pause()                       # freeze...
body.resume()                      # ...and go on
body.stop()                        # back to the first frame, not playing
body.play('attack', loop=False)    # once, then hold the last frame
def on_animation_end(self, animation):  # the page name
    self.object.tilemap.play('idle', loop=True)
```

`play()` without a page replays the current one, `loop` stays as it was when
left out. `speed` multiplies the tiles' frame rates, and `iterations` is how
many times a page plays before it ends with `loop` off. `is_playing()` is false while paused, stopped or finished.
These methods, `speed` and `iterations` are for [tile sprites](#tile-sprites).

**Which clock.** Each tile sprite animates from the moment its page started, so
characters that began to walk at different times are out of step. Tilemaps are
background: every looping map follows one shared clock, so water or torches
split over several maps stay together. Give maps a different **Time Offset**
(`time_offset`, in seconds) for variety, for example one map per group of
trees in a forest; the tiles of one map always animate together. A map that
was paused, played with `loop` off or `restart()`ed leaves the shared clock.

| Field | Effect |
|---|---|
| `page` | The shown page (`""`: the default one). Replicated and animatable. |
| `loop` | False plays each tile animation once and holds its last frame; `on_animation_end` and the `animation_end` event fire when the longest one ends. A tile sprite also sends `on_animation_start` / `animation_start` when an animated page starts. |
| `playing` | False pauses. |
| `time_offset` | Seconds the looping animations run ahead of their clock. Ignored with `loop` off. |
| `speed` | Tile sprites only: multiplies the frame rate of every tile (default 1; 0 holds the frame). |
| `iterations` | Tile sprites only: play-throughs before the page ends with `loop` off (default 1). |
| `flip_x`, `flip_y` | Mirror the map (positions, images, normal maps, collision) around `flip_pivot`. |
| `flip_pivot` | The mirrored-around point in cells. The Inspector's **Center Flip Pivot** (`center_flip_pivot()`) sets it to the middle of the painted tiles of all pages. |

A character usually also has **Collision** off (give its object a rigid
body instead). Page methods: `add_page`, `duplicate_page`, `rename_page`,
`remove_page`, `page_names`; `get_tile`, `set_tiles` and the painting
methods take an optional `page`. Design:
[spec/45_animated_tilemap/DESIGN.md](../spec/45_animated_tilemap/DESIGN.md).

## Shadows

A tilemap is floor: shadows lie on it, and only its walls, blocks and buildings
cast any. Upright tile art
(walls, props, characters) is a **TileSpriteComponent**; turn on its **Cast
Shadows** to make every tile throw shadows; see
[shadows.md](shadows.md#tilemaps). Keep floor and walls on separate objects.
The `tilemap_shadows` demo scene is a walled courtyard built this way.

## Tile sprites

A **TileSpriteComponent** (Inspector > Add Component > Tile Sprite Component) is tile art
that stands upright and moves with its object like a sprite: it has every
TilemapComponent field and is painted with the same tools, but it is never
snapped to the scene grid (its cell is the tileset's tile size, and it
follows its pose's position, rotation and scale smoothly) and holds no
walls, ramps or upper levels. Its slice comes from its object's depth coordinate, like any
object.

- **Sort Per Tile** off (the default): the whole sprite is one card standing
  on the bottom edge of its tiles, sorted and turned as one object about the
  middle of that edge. Use it for a character or a prop.
- **Sort Per Tile** on: each tile stands on its own row's bottom edge and
  sorts on its own, for a long wall a character walks in front of and behind.

Pages named `car-down`, `car-right` and so on are the directions of `car`: with
that name as its page, the tile sprite shows the page of the side each view
sees ([directional sprites](perspective.md#directional-sprites)). Each page may
have its own layout, all run on one clock, and collision uses the page of the
object's facing. To paint one, choose it by its own name; while the set is
chosen, the tools paint on the page of the object's facing.

It animates on its own clock and has `play()`, `pause()`, `resume()` and
`stop()`: see [pages](#pages-animated-characters-and-objects).

Collision tiles join the object's rigid body when it has one, so they move
with it; otherwise they form a static body at the pose. Only a static tile
sprite blocks navigation. Design:
[spec/56_scene_grid/DESIGN.md](../spec/56_scene_grid/DESIGN.md) section 3.5.

## Blocking light

Give a tile the property `occluder` (`Full`: the whole cell, `Collision`: its
collision shapes) and lights with **Occlusion** on stop at the map; adjacent
cells merge into one outline. See [occlusion.md](occlusion.md). The
`occlusion` demo scene is the walled courtyard with a circling torch.

## Ambient occlusion

Turn on **Ambient Occlusion** on a Tilemap Component and its floors and walls
darken where they meet: at the foot of a wall, in the corner of a room, around
a pillar, beside a ramp. genie reads those edges from the grid, so it needs no
depth buffer and does no work for a map that has it off. The
`tilemap_ambient_occlusion` demo scene toggles it with T.

| Field | Meaning |
|---|---|
| Ambient Occlusion | Default off. |
| Strength | 0-1: how much of its colour a surface loses at the edge (default 0.5). Inner corners lose more. |
| Radius | Width of the darkening in cells, 0.05-0.5 (default 0.35). |

- **Keep the floor and its walls in one map**, painted from one tileset: maps
  do not darken each other. The demo's `dungeon.tileset` has both kinds of
  tiles.
- Paint every side of a block that can be seen. A wall painted on one side only
  darkens what is in front of that side.
- A floor tile that shows a whole block (top-down art) counts as
  one when its `occluder` is `Full`. The tile property `ambient_occluder`
  overrides this: `Full` makes any floor tile a block, `None` makes a tile
  darken nothing (a fence, a banner).
- Blocks darken along their shape: a round shadow around a column, a fainter one
  around a low slab, none at the low end of a wedge. Upright sides darken at
  their foot.
- Ramps are darkened along their sides, and darken nothing.
- Not drawn: on tile sprites, on tiles whose image is smaller
  than the cell, and on emissive maps (in proportion to Emissive). Sprites and
  other objects neither darken nor are darkened.

`render.ambient_occlusion` (default `true`) in `genie.json` turns it off
everywhere, for a low quality setting. The performance window counts the
**Tile occlusion bands** drawn. Design:
[spec/60_tilemap_ambient_occlusion/DESIGN.md](../spec/60_tilemap_ambient_occlusion/DESIGN.md).

## Seeing and remembering

With a **Vision Map** on the map object, `tile_property(x, y, name)` also
answers `visible`, `explored` and `illuminated` for any cell. See
[visibility.md](visibility.md). To open a building the player walks into, see
[cull_volumes.md](cull_volumes.md).

## Scripts and MCP

A script reaches the component as `obj.tilemap`; cells are flat lists
`[x0, y0, x1, y1, ...]`:

```python
tiles = genie.scene.find('Ground Tiles').tilemap
cell = tiles.world_to_cell(p.x, p.y)                     # [x, y]
step = tiles.tile_property(cell[0], cell[1], 'footstep')
tiles.paint_group([cell[0] + 1, cell[1]], WATER)          # auto transitions
tiles.place_stamp(4, 7, HOUSE, -1)                        # -1: random variant
tiles.place_building(4, 7, 'house', facing='West')        # false where another is in the way
tiles.set_blocks([3, 2, 4, 2], shape='stairs', color=9, turns=1)   # rising east
top = tiles.block_height(p.x, p.y, 0)                     # of the block or ramp there
```

Other methods: `get_tile`, `set_tiles`, `erase`, `fill`, `stamp_at`,
`cell_to_world`, `bounds`. Painting at run time changes collision on the
next physics step; navigation needs a re-bake. `get_block(x, y, level)` returns a
block's shape, color, turns and collision. Over MCP, `paint_tiles` and
`paint_blocks` paint a rectangle or cell list in one undoable step, `get_tilemap` and
`get_tilemap_cells` read a map, and `paint_block_faces` paints the sides of existing
blocks by color, shape or area, so an agent can add the detail to a level built from
plain blocks ([mcp.md](mcp.md)).

## Tileset definition

The baked `.tileset` is binary. Its definition, as JSON (what the
generator produces and what a hand-edited `<name>.tileset.json` holds):

```json
{
  "format": 1,
  "atlas": "textures/terrain.atlas",
  "grid": {"tile_size": [32, 32]},
  "properties": [{"name": "footstep", "type": "string", "default": "grass"}],
  "groups": [
    {"id": 1, "name": "grass", "kind": "Terrain"},
    {"id": 2, "name": "water", "kind": "Terrain", "properties": {"collision": "Full"}},
    {"id": 3, "name": "house", "kind": "Stamp", "size": [2, 2], "anchor": [0, 1],
     "variants": [[5, 6, 7, 8]]}
  ],
  "tiles": [
    {"id": 1, "image": "tile-grass", "group": 1, "weight": 1.0},
    {"id": 2, "image": "tile-water_flow_01", "group": 2, "animation": "tile-water_flow", "frame_rate": 6},
    {"id": 3, "image": "edge-grass-water-01", "corners": [2, 1, 1, 1]},
    {"id": 5, "image": "house@0,0", "group": 3, "stamp_cell": [0, 0]}
  ],
  "next_tile_id": 9, "next_group_id": 4
}
```

Every grid is orthogonal: an `"orientation"` other than `"Orthogonal"` (the
isometric and hexagonal grids of older versions) fails the bake with a message.

Saving edits made in the tile palette or with `save(path)` writes this JSON
to `assets/<dir>/<name>.tileset.json` and switches the `.meta` to
`{"toolchain": "tileset_definition", "sources": [{"role": "definition",
"path": "<name>.tileset.json"}]}`, keeping the generator settings under
`"generated_from"`. From then on the JSON is the tileset's source; to go
back to generation, restore `"generated_from"` as the `.meta` and delete the
JSON. A large image (a 32 x 64 tree) is drawn
anchored at the bottom of its cell and overlaps the cells above.

## Side view (platformers)

A tilemap can be looked at from the side: `z` is height and `y` is depth,
the same blocks the top view shows. In a `Vertical` scene each depth row of
a map collides in its own physics world; a map of floors only
is the ground of its rows. Design:
[spec/55_side_view/DESIGN.md](../spec/55_side_view/DESIGN.md).

**Set-up.** Every scene is the 3D grid. On the scene set **Physics Plane**
to `Vertical` and **Cell Size** to the cell height; on the camera set **View
Pitch** to `Side`. Scenes saved before the scene grid (with `"space"`,
`"nav_mode"`, `"elevation"` or `"depth"`) are not read.

**Painting.** Pick **Side** in the Scene view's view mode menu (labelled **Top** at
first). The tools paint
columns and heights of one depth row, or of one column when looking east or
west (the grid gizmo's **Y** and **X** knobs, `PgUp`/`PgDn`); `Wall` paints the face turned to you, with terrain transitions between
neighbours (hold Shift for full tiles). The grid and a cursor marker lie on
that row, and the Move gizmo changes x (red; y, green, looking east or west)
and height (z, blue). Top and Isometric views have the blue height arm too.
**View > Hide Nearer Slices**
hides the rows in front of it.

**3D editing.** The **2D/3D** button (or **View > 3D View**) shows the Scene
view in perspective, in either pitch, using the scene camera's **Perspective**
when it has one. In 2D and 3D alike the grid is the scene's cell grid, drawn on
the plane being edited (the gizmo's floor in `Top`, its depth row or column in
`Side`) when the toolbar's grid button is on, or while
a tile tool paints the selected map with **View > Show Tile Grid**; the cursor marks the cell and point under
the mouse, with a line down to the floor and its coordinates. Painting,
selection and gizmos work as in 2D.

**Playing.** Physics and navigation run in (x, height), one depth row at a
time: rows never touch, and nothing moves in depth. Facing faces fill their
cell (ramps included), `floor` faces are platforms, their top on the face, and
`east`/`west` faces thin walls. The tile property `one_way` lets bodies jump up
through a `floor` face, or through a front face, which is then a platform along the
top of its cell (with the collision `Sprite`, the tile's own shape). It holds bodies
from above only, never from the side; paths
still treat them as solid. Both are as thick as the map's *Wall Thickness*. The scene's *Gravity* pulls bodies down. Lights and shadows stay within a depth row. Script velocities and `find_path` points are `(x, -height)`;
`find_path` takes the row's world y as `depth`.

**Perspective.** A camera with **Perspective** above 0 also shows block tops,
bottoms and sides; **Horizon** sets the eye height in levels.

**Depth and backgrounds.** A side camera hides the depth rows in front of its
own (**Level Cull** `All` draws them). A layer with **Backdrop** on keeps
planar coordinates (x right, -y up) in either pitch, for parallax skies. Scenery
with a **Camera Distance** of its own looks far away with the layer's **Haze**: give
it the color of the sky, and its opacity says how much the layer fades into it. It
stays solid, unlike with a see-through *Color*.

**Over MCP.** `paint_tiles` with `depth` takes `[column, level]` cells on that
row's `south` faces (or the given `face`).

Demo: `tilemap_volume` and `tilemap_volume_perspective`.

Not yet: side shadows cast by tiles (only sprites cast), shadows and
occlusion across depth rows, and one-way platforms in path finding.
