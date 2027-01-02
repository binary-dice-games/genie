# 71_block_shapes -- cells filled with shapes, tiles projected onto them

Generalizes the volume maps of `spec/53_view_directions/DESIGN.md`,
`spec/54_tilemap_levels/DESIGN.md` (ramps) and
`spec/57_one_tilemap_model/DESIGN.md`. The isometric view is
`spec/61_isometric_view/DESIGN.md`. Steps: `PLAN.md`. The numbers and pictures
here come from `prototypes/block_shapes.py`, not from the engine.

## 1. Purpose and scope

Today a cell of a tilemap is a cube seen through the tiles painted on its
faces, and a ramp is the only other form. This project lets a cell hold a
**block**: a shape from a palette (ramp, stairs, cylinder, cone, rounded corner,
...) with a solid color. The tiles painted on the cell's sides are projected
onto the shape, and the shape also gives the collision, shadow, light occlusion
and navigation geometry.

- **In scope:** the shape catalogue, its storage in the map, projection,
  drawing in every view (Top, Side, Isometric, the four headings, 3D), a Blocks
  and a Tiles mode in the editor, physics, navigation, scripts, MCP.
- **Out of scope:** importing meshes, free rotation, shapes larger than a cell
  (they are built from several cells), shapes on tile sprites and on maps with
  `cell_divisions` above 1.
- **Must hold:** an old map, and one that is only painted with tiles, looks,
  collides, costs and is painted exactly as today.

![Blocks in solid colors, isometric](images/colors_isometric.png)
![The same scene in the Top view with the 3D button on](images/colors_3d.png)

## 2. Is it viable in a 2D engine?

**Yes.** genie already draws cells as projected quads with perspective-correct
texture coordinates, orders them without a depth buffer and runs one 2D physics
world per level. A shape is a few more quads inside a box that is already
ordered. No 3D renderer, 3D physics, bison change or wish change is needed.

| Question | Answer | Evidence |
|---|---|---|
| Do tiles match in every view? | Yes. The uv belongs to the point of the surface, so each view shows the same texel there. | 404 faces that lie on a cell side: 0 differ from the cube's. No jump between faces that show one tile, and none where two tiles meet, except on thin and narrowing shapes (3.3). |
| Is painter's order still right between blocks? | Yes, exactly. Shapes stay in their cell's box, and boxes have an exact order. | 300 random scenes per view of 25 shapes, against a depth buffer: 0 of 3.71 M pixels wrong in Isometric, 0 of 4.70 M in Top. |
| Between objects and blocks? | Yes, unless the flat card of an object cuts into a block. | Cards clear of every block: 0 of 948 (Isometric) and 2 of 1001 (Top) visibly wrong. Cards that cut into one: 38 of 252 and 67 of 199. |
| Does it draw fast enough? | Yes. | A cube costs what it costs now (2-3 quads). Wedges 2-3, column 11, cylinder 15, stairs 12, dome 40. At the ~350 ns per quad measured in `spec/66_performance_and_cleanup_review/`, 500 visible blocks of 8 quads would take about 1.4 ms of CPU. Measured since, with shadows too: `spec/72_block_shapes_performance/REPORT.md`. Maps of hundreds of visible domes or cylinders are the costly case; cached block meshes (4.3) would lower it. |
| Physics? | Yes, per level. | A footprint is a circle or convex polygons of up to 8 points, which Box2D takes as they are. Height inside a level needs one new rule (6.1). |
| Lighting and shadows? | Yes, by extending what walls do. | No new G-buffer target and no larger vertex (5.1). Not measured in the engine yet. |

The order was tested without perspective and from one heading. The engine sorts
the 3D button's view and the other headings by the same rules, but step 3 of the
plan must repeat the test there and in the Side view.

What a 2D engine does not give, accepted as limits (section 9): two shapes
cannot pass through each other, a wide sprite in a tight corner can be clipped,
and curved surfaces are lit in facets.

**Rejected approaches.** *A depth buffer and real meshes:* sprites are blended
cards sorted with their layer, and `spec/28_unified_deferred_rendering/DESIGN.md`
removed the depth buffer for that; the order is exact without it. *Baking each
shape into sprites:* tile x shape x heading x pitch images, and none fit the 3D
view. *Per-pixel masks over cube faces:* cannot show a surface that leaves the
cube's side.

## 3. Model

### 3.1 The block of a cell

A cell on a level has a block: **shape, turn** (four quarter turns), **flip**
(upside down, for ceilings in side views), **color** and **collision mode**.

It has five **slots** for tiles: top, south, east, north, west. They are the
faces the map already stores. The top is the `floor` of the level above, as
today (57 section 3.1), so terrain autotiling works on it unchanged. There is no
bottom slot, because every view looks from above or level.

- **A painted slot shows its tile; an unpainted one shows the block's color.**
  With no color (0) an unpainted slot is not drawn.
- **A cell where only tiles were painted holds Thin walls**, the basic shape
  (3.2): a panel 1/16 of a cell thick on each side that has a tile. It is what
  the map already means, so it needs nothing stored and no conversion.

### 3.2 Shapes

A shape is data, built in code, with a stable id that maps store:

- **parts**: convex pieces, each a list of quads (a triangle doubles a corner).
  Each **face names the cell side whose tile it shows** (`side`, or none for a
  face that only shows the color), and has a uv at each corner. This one
  property drives drawing, painting (a click on the
  face paints that slot) and the tile's collision;
- **footprint**: a circle or convex polygons, for physics, light occlusion and
  navigation; **silhouette**: the same seen from the south and from the east,
  for vertical-plane scenes;
- **height** and `height_at(x, y)` for what stands on it, and **walkable** (not a Dome:
  its low edge would let anyone climb it);
- **covers**: the cell sides it fills completely. Two blocks that cover their
  shared side do not draw it, and ambient occlusion treats it as a wall.

| Group | Shapes |
|---|---|
| Basic | Thin wall: a panel 1/16 thick on any set of the four sides |
| Full | Cube; Slab 1/4, 1/2, 3/4 |
| Slopes | Ramp; Wedge; Low wedge (0 to 1/2); High wedge (1/2 to 1); Outer corner; Inner corner; Stairs; Gable; Pyramid |
| Cut | Diagonal (triangular prism); Half (vertical); Panel (1/4 thick) |
| Round, upright | Cylinder (radius 1/2); Column (1/4); Pole (1/8); Rounded corner (1/2); Quarter round (radius 1: four make a cylinder two cells wide); Cone; Dome |
| Round, lying | Barrel (half cylinder); Rounded edge |
| Flat | Card; Sheet |

**Flat shapes** have no thickness, for upright pictures: barrels, fountains, fences.
Both stand in the middle of the cell, and what is transparent in the tile is
see-through, for shadows too.

- The **Card** turns to the viewer (`shape_seen()`), for a sprite-like object one
  cell wide. It stays inside the cell's box in every view, so the order holds. Bodies
  meet a circle of radius 3/8, and it does not block light, as a sprite does not.
- The **Sheet** is fixed and has a front and a back, so neighbours join into one wide
  picture. Cards cannot: seen from the side they would stand one behind another. Bodies
  and light meet a strip 1/16 thick.
- One painted side is enough. A Card without a tile on the side facing the viewer
  shows the first one painted; a Sheet shows the other side's, mirrored, so a picture
  over several cells stays in one piece from behind.

**Thin wall** is what painting a wall tile on an empty cell makes, and what every
wall of an old scene is. It has a panel on each side that has a tile or that the
block's id names, so one cell can hold any combination, and panels meet in
mitred corners.

- The outer face lies on the cell's side and shows that side's tile. The back,
  the rim and the ends have no slot (`side` is none): they only show the color.
- Painted walls have no color, so only their outer face is drawn: today's
  picture, still seen only from outside. Giving them a color draws the thickness.
- It collides as walls do now: a `"wall_thickness"` strip centred on the grid
  line. Its defaults (4 units, cells of 32) reach exactly 1/16 of a cell into the
  cell, which is the panel's inner surface. In vertical-plane scenes a south or
  north panel fills its cell, as now, so painted side-scroller terrain is solid
  cells.
- A floor tile makes no wall. It is a flat floor, or the top of the block below.

![Thin walls as painted today, with a color, and in colors only](images/thin_walls.png)

A **Ramp** is today's ramp: neighbours in line form a run that rises one level
(54 D3). A **Wedge** always rises a level in its own cell. Ids from 256 are kept
for shapes that projects define later.

![The catalogue, one test tile on every side](images/catalogue_isometric.png)
![The same tiles in 3D](images/catalogue_3d.png)

### 3.3 Projection of the tiles

A uv is fixed to the surface point in cell space, never to the screen. That is
the whole answer to matching 3D and Isometric: turning, tilting or changing the
view moves the corners, and the texture follows.

1. **Planar** (default): the side's tile goes straight in along its axis. With
   x east, y south, z up in 0..1: top `(x, y)`, south `(x, 1-z)`, north
   `(1-x, 1-z)`, west `(y, 1-z)`, east `(1-y, 1-z)`. A face on the cell's own
   side equals the cube's, so shapes continue cubes without a seam, and a wedge
   shows a triangle cut from the brick tile, not a squeezed one.
2. **Wrap** for upright curves: a quarter turn shows one whole tile and the
   height is v. The four tiles meet as around a cube.
3. **Crop** for thin ones (Column, Pole): each quarter shows only the middle of
   its tile, so bricks keep about their size instead of being squeezed. The
   price is a jump of half a tile or more between quarters; a tile whose middle
   repeats hides it.
4. **Taper** for shapes that narrow upward (Cone, Dome): the width of the tile
   shown follows the radius, so each quarter of a cone is one triangle of its
   tile, as a side of a pyramid is. Art keeps its size instead of being pinched
   at the tip. The tiles meet exactly at the base and less so toward the tip.
   The Dome's flatter cap (from 60 degrees up) shows the top tile from straight
   above instead: four sides reaching its middle squeezed theirs into a star.
5. **Slopes** take the top tile, its top edge uphill, spread over the slope as
   ramps do now. It turns with the shape. Level tops stay aligned with the map,
   so terrain continues over them.
6. Turning a block moves the shape, not the paint: the south slot still shows on
   whatever faces south. The shape's data maps `side` through the turn.

No pixel of a tile shows in two places of a shape, so what is painted for one face
never appears on another. That also makes reference tiles possible (7.1).

A shape with no `top` face (Pyramid, Cone) leaves the floor above it as a flat
floor; for the others the top slot is that floor, drawn on the shape.

![Brick and roof tiles projected onto shapes](images/scene_isometric.png)
![The same in 3D](images/scene_3d.png)

### 3.4 Solid colors

Each block has a color from the map's **block palette** (63 entries, a default
set of 16), so a scene can be blocked out and read before any tile exists.

- Colors show in the game too, wherever a slot has no tile: a prototype is
  playable, and a flat-colored game needs no tileset.
- The faces are always shaded (5.2). A flat color without shading would show
  only an outline.
- An index rather than an RGB value, because it fits beside the shape in one
  tile id, and because editing an entry recolors every block that uses it.

### 3.5 Storage

One more chunk kind, `tile_face::block` (value 9), in the existing entry
`[cx, cy, face, level, 256 ids]`. The id packs:

| Bits | Field |
|---|---|
| 0-9 | shape id; 0-15 are Thin walls, the bits naming their sides |
| 10-11 | quarter turns |
| 12 | flip |
| 13-14 | collision: 0 default, 1 solid, 2 from tiles, 3 none |
| 15-20 | color, 0 for none |

The value 0, which is what every cell of an old map reads as, is therefore a Thin
wall on the painted sides, with no color and tile collision.

An id stays below 2^23, the limit for ids that pass through a float. Pages, undo,
prefabs, saves, revisions and replication work on chunks and need no change.
`faces()` does not list the block kind, and `is_ramp()` needs an upper bound.

**A Ramp's slope stays a `ramp_*` tile.** Runs, side guards, floor agents,
navigation and ambient occlusion all read it, so it remains the one record of
where a ramp is; an old map is not converted. A Ramp placed in Blocks mode is that
tile plus a block that holds its color. With no tile chosen the ramp tile is
`kSolidRampTile`, an id no tileset has, which counts as a ramp and has no image.
`set_blocks()` keeps the two in step: placing a Ramp writes both, any other block
removes both, and so does a floor or another ramp painted there. A block that
says Ramp where there is no ramp tile is ignored. *Rejected:* converting ramps to
blocks on load, which rewrites every reader of ramps for no visible gain.

## 4. Drawing

### 4.1 Blocks

`tile_quads` emits a block's faces after the view turns them. **Faces are culled by
the cell's six sides before they are built**: a shape's face stores which sides of
the cell it leans toward (`block_face::toward`), a view shows one to three of them
(`cell_sides_seen()`: from the side only the front one, under perspective also the
one toward the eye), and a face that leans toward none is skipped with one mask
test. The mask comes from the normal, not from the slot: a slope wears the top's
tile but leans toward a side too, and is seen from there. The few faces that remain
and are still turned away (curves, slopes) are dropped by their winding on the
screen, and parts of a concave shape (Stairs, Inner corner) go far to near, in an
order stored per heading (`block_shape::parts_order()`). A block is
**one item** in `volume_draw_order()` and `lattice_draw_order()`, in the place of
its cell's faces. This is sound because a side and the top of a cell are
already neighbours in a column's chain, and exact because nothing leaves its box.
The exception is the Thin wall: an object can stand between two panels of one
cell, so each panel is an item, as each wall face is today. Ends between panels
in line are not drawn.
Solid faces use a white texel, so they join the same texture runs.

### 4.2 Objects next to blocks

Shapes leave room inside a cell, so an object can share one with a column. For
an object and a block on the same screen columns:

1. If they do not overlap on screen (one is higher but behind, or lower but in
   front): no relation. Without this rule the prototype made false cycles in
   up to a fifth of the cases.
2. Feet at or above the block's top: after it. Head below its bottom: before.
3. Standing on it: after it, unless it rises toward the viewer faster than the
   line of sight, so that the crest hides the feet. Then before.
4. Otherwise compare the card's depth with the middle of the footprint's depth
   range on the card's screen column.

A card that cuts into a block has no right order; collision normally keeps
bodies out.

Several maps of a layer, such as a lift or a bridge beside the level, are ordered
together on the grid of one of them, the first with blocks: `tilemap_places` gives
the items of the others the cells and levels they have there. All maps share the
scene grid, so this is a whole number of cells.

Buildings (`spec/75_buildings/DESIGN.md` section 4) are boxes of several cells
and use the same rules; between them the order of cells is replaced by sorting.

### 4.3 Cost

Emission is as today for cubes. Round shapes have a fixed number of segments.
Two savings are left out until a game needs them
(`spec/72_block_shapes_performance/REPORT.md` GEO-6 and GEO-7): a cache per chunk
of its blocks' corners and uvs by revision, and a coarser version of round shapes
when a cell is small on the screen.

The mask test of 4.1 keeps the cost of a face the view cannot show to a lookup.

## 5. Light

### 5.1 Lights

Walls already carry a facing direction for the light test. Blocks extend it from
four directions to any: the vertex's free "upright" kind 5 plus its offset bits
hold a 6-bit azimuth and a steepness, and the G-buffer's facing channel uses its
free codes 64-191. A triangle takes light but no shadows. A steep face is weighted fully, a slope by half, a top not at
all. At the four axes the result equals a cube wall's, so a rounded corner joins
a wall without a step in brightness. Rejected: true 3D normals, which would light
blocks differently from the painted walls beside them.

### 5.2 Form shading of solid colors

Solid faces, and only those, are multiplied by a fixed shade when no scene light
shades them: in the editor's Blocks mode, and in a scene without lights. It is a
Lambert term with a light over the viewer's left shoulder (view space, so every
heading reads equally well), from the true normal of the face, written to the
vertex color. The top is lightest, the left side medium and the right side dark.
Under scene lights 5.1 applies instead, so nothing is shaded twice. Tiles keep
the shading their artist drew.

### 5.3 Shadows, light occlusion, ambient occlusion

- **Shadows (33):** each face of a block that casts is stamped as a caster
  quad. Together they are the exact shadow of the shape. Flat faces receive as
  walls do; a curved side receives facet by facet. A top at
  height 0 is the ground and receives as the floor does; blocks below the ground
  cast nothing on it. Faces have their own caster limit, 16 times `max_casters`,
  so a map of blocks does not use up that of the sprites.
- **Light occlusion (50):** the footprint's outline replaces the cell's square;
  shared sides of neighbouring full blocks merge, as now.
- **Ambient occlusion (60):** the grid rule asks `covers`; other shapes darken
  the ground along their footprint's outline, less where they are low, and the
  foot of their own upright sides (section 3.4 there).
- **Cull volumes and slices (67):** as one cell; a cut never splits a shape.

## 6. Physics and navigation

Blocks are **solid** by default, so a color-only level is playable at once and
painting tiles on it later does not change where bodies can go. The exception is
walls made by painting tiles (shape id 0): there the tile's `collision` property
decides, as in 57, or decorative walls of old scenes would start to block.
Each block can override it: **Solid**, **None** for decoration, or **From
tiles**: solid, in the geometry of the shape, if any painted slot's tile collides. Ramps
keep the guards and levels they have.

### 6.1 Height inside a level

Floor-plane scenes simulate one world per level, so a body on a half slab and a
body beside it share a world. The solver's pre-solve hook, already used for
one-way platforms, drops a contact between a body and a block when the body's
feet are at or above the block's top there. `FloorAgentComponent` steps onto tops
at most 1/4 of a level higher (so Slab 1/4 and Stairs are walkable), and takes
its height from `height_at()`. A body without an agent treats every block as
solid, as with ramps.

Ramps keep side guards and the simulation in both levels (54); other blocks need
no guards, since the pre-solve check stops a body beside them. In
vertical-plane scenes the silhouette is the shape, so a Wedge is a slope and a
flipped one a sloped ceiling.

### 6.2 Navigation

Footprints are rasterized into the level's grid like any polygon. Ramps, Wedges
and Stairs connect levels through `set_ramp`. Blocks that rise a part of a level
(Low and High wedge) do so only in a row that leads from the floor to the next
level in steps of at most 1/4 level (`reaches_next_level()`); otherwise they
block, since a body could not get up there. Walkable tops at part of a level's
height come later (section 9).

## 7. Editor

The Tile Palette and the Scene toolbar get a **Blocks / Tiles** switch. Tiles is
the default, and in it everything works as today. Brush, rectangle, fill, erase,
pick, levels, slices, undo and their keys are shared.

**Blocks mode** edits form and color.

- The palette shows the shapes, drawn by the engine in the current color, and
  the color swatches; a swatch is edited in place.
- The map is drawn in solid colors with form shading, no lights and no tiles, as
  in the pictures of section 1. Walls without a color show in clay, with
  their thickness. **Show
  tiles** turns the tiles back on.
- The brush places shape + turn + color, and leaves tiles already painted there.
  `[` and `]` turn the block; a Flip button turns it upside down. Until turned by
  hand, a slope rises the way the view looks, as ramps do now.
- Painting the shape a cell already holds turns it a quarter clockwise, as with
  ramps, and the rest of the stroke takes that turn. It acts on the block under
  the pointer, before **On surface**: a slope is aligned far more often than
  stacked. Shift places instead. Shapes a quarter turn does not change
  (`shape_turns()`) and thin walls, which add sides, are placed as always.
- The **Thin wall** brush acts on one side of the cell, the one the Wall surface
  would paint, and adds it to the panels already there. Any other shape replaces
  the cell's block.
- **Height** paints several levels at once, for towers and columns. **On
  surface** (default on) places a block against the face under the pointer, so
  clicking a block's top stacks another; off, it paints the active level.
- **Recolor** changes only the color. Pick takes shape, turn and color. Erase
  removes the block and the tiles of its slots.
- A preview of the block follows the pointer, and creases are outlined with the
  tile edges overlay.

**Tiles mode** paints slots. Hovering a visible part of a shape highlights every
face with the same `side`, and painting sets that slot. The Floor / Wall / Sides
/ Top choice stays, and is what an empty cell uses: painting a wall there makes a
Thin wall. Stamps and rectangles always use it, as they cover areas. The Ramp
button stays: it paints a ramp with its tile or stamp in one step, which Blocks mode,
having no tiles, cannot. Both make the same ramp.

### 7.1 Reference tiles

For every shape there is a **reference tile** per slot that shows, so an artist
knows where each pixel lands: a transparent tile with only the edges of the
shape's faces drawn on it. A slot that the shape never shows has none. Anything
outside the outline is not seen.

![Every shape's reference tiles](reference_tiles/overview.png)

- They are **drawn from the shape's faces and their uvs**, the same data that is
  rendered, so they cannot disagree with the shape. Nobody paints them by hand.
  Quads of one flat surface have no line between them.
- They are named by the shape's sides before it is turned. A Ramp uses the
  Wedge's.
- **Show guides** in Tiles mode lays them over the blocks in the scene and over the
  tile in hand (of the side under the pointer), for the block's turn and flip, so the
  lines on the tile can be compared with the lines on the shape.
- **Export reference tiles** in the shape palette writes them as PNGs at the
  tileset's tile size (or 2, 4 or 8 times it, for painting in high resolution; 32
  pixels without a tileset) into the project's `reference_tiles/`, to use as a layer in
  a paint program. MCP has the same as `export_block_guides`.

`reference_tiles/` holds a set at 256 pixels, `<shape>/<side>.png`, and a sheet
per shape that shows its tiles beside the shape wearing them, e.g.:

![Reference tiles of the stairs](reference_tiles/stairs.png)

The prototype writes them at any size:
`python3 prototypes/block_shapes.py guides OUT_DIR 32`.

## 8. API contract

```cpp
struct block_ref {               // src/scene/block_shape.hpp
  uint16_t shape = 0;            // 0: thin walls on the painted sides; 1..15: also on these sides
  uint8_t turns = 0;             // 0..3 quarter turns to the right, seen from above
  bool flipped = false;
  block_collision collision = block_collision::standard; // solid; from tiles for shape 0
  uint8_t color = 0;             // 1..63, 0 for none
};
int32_t pack_block(const block_ref& block);
block_ref unpack_block(int32_t id);

/// Null for an unknown id: such a block draws and collides as a cube, and is
/// kept on save, so a map from a newer version is not damaged.
const block_shape* find_block_shape(uint16_t id);

// tilemap_component
block_ref block_at(tile_coord cell, int32_t level) const;
void set_blocks(const std::vector<tile_coord>& cells, int32_t level, const block_ref& block);
float block_height_at(vec2 world, int32_t level) const;   // height of the surface, world units
std::vector<color3> block_colors() const;

/// The edges of the faces that show slot `side`, in tile space (0..1), without the
/// lines inside a flat surface. Empty if the shape never shows it.
std::vector<std::array<vec2, 2>> block_guide_lines(const block_ref& block, tile_face side);
```

- `set_blocks()` on a map that cannot take structure (57) warns and does nothing.
- A shape id is never reused or given another form.
- Scripts: `tilemap.get_block()`, `set_blocks()`, `block_height()`, with shape
  names (`"wedge"`; `"thin_wall"` takes its `sides`, a string such as `"south west"`,
  as methods have no lists of strings). MCP: `paint_blocks`,
  `list_block_shapes` and `export_block_guides`.
- **MCP, detailing a block-out:** the user lays out blocks and an agent paints them.
  `get_tilemap` (overview) and `get_tilemap_cells` (blocks with the tile of each slot)
  read a map; `paint_block_faces` paints slots of existing blocks picked by area,
  level, shape and color, since the color is how a user marks what a block is meant to
  be. Equal cells are returned as rectangles: a level has thousands, and the answer
  can be passed back as a `rect`. A slot nobody can see (`block_slots()`, the rule
  drawing uses) is reported as `covered` and not painted. A separate tool from
  `paint_tiles`, which paints cells whether or not they hold a block and so makes
  thin walls.

## 9. Limits

- Cards that cut into a block, such as a wide sprite in a tight corner, can be
  clipped (4.2).
- Shapes stay in their cell. An arch, a large dome or a tree is several cells.
- Raised tops do not receive shadows, as raised floors do not today; nor do
  triangular faces.
- A block with neither color nor tiles is not drawn and casts no shadow, but is solid.
- In the Top view, a Wedge seen from its high side hides its slope, as in 54.
- Physics is per level: a body does not pass under a flipped slab in its own
  level, and navigation ignores partial tops.

Later, each its own change: shapes defined by a project, autotiled shapes (roof
corners chosen by neighbours), shape stamps and copy/paste.

## 10. Design decisions

- **D1. The face carries the side it shows.** Rejected: choosing the tile from
  the normal at draw time, which flickers between sides on curves and gives the
  artist no control.
- **D2. Blocks and tiles are separate layers of one map.** Reshaping keeps the
  paint and repainting keeps the shape. Rejected: a shape property in the
  tileset, which needs a copy of each tile per shape (54 D2).
- **D3. Painting tiles makes Thin walls, not a Cube.** Every cell then has a
  shape and there is no "no block" case, while old scenes keep their thin walls,
  look and collision. Rejected: a Cube, which would make each painted wall solid
  through its cell and close the doorways and rooms of current maps.
- **D4. Color where there is no tile,** instead of borrowing a neighbour slot's
  tile: it is predictable, shows what is still unpainted, and is the
  block-out feature itself.
- **D5. The top slot is the floor above.** Two stores for one surface would need
  a priority rule and a second terrain pass.
- **D6. Everything inside the cell box.** It is what makes the order exact.

## 11. Integration boundaries

`src/scene` (component, draw, order, collision, occluders, ambient occlusion,
cull volumes, floor agent), `src/render` (quads, vertex kinds), `src/imgui`
(shaders of both backends, shadow pass, picking, overlays, tile tools),
`src/editor` (palette, tools), `src/physics`, `src/navigation`,
`src/scripting`, `src/mcp`, `docs/tilemaps.md`. No bison or wish change.

## 12. Testing

- Shapes: every face has a valid side and outward normal and stays in the cell;
  faces on a cell side have the cube's uv; `covers`, footprint and `height_at()`
  agree with the faces; no tile pixel is used twice.
- Reference tiles: their lines are the outlines of the rendered faces, for every
  shape, turn and flip; an exported tile has the asked size.
- Order: the prototype's random scenes against a depth buffer become a unit test.
- Storage: pack and unpack, undo, pages, save and load; an old map with ramps
  keeps its chunks and draws the same pixels.
- Render: screenshots of a catalogue scene in Top, Side, Isometric and 3D on both
  backends, in colors and in tiles; a map painted only with tiles is pixel-identical.
- Physics, navigation, scripts, MCP and editor tools: per step of `PLAN.md`.
