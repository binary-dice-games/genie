# 75_buildings -- boxes of cells drawn with pre-rendered art

Status: implemented. Steps: [PLAN.md](PLAN.md).

Builds on [../71_block_shapes/DESIGN.md](../71_block_shapes/DESIGN.md) (shapes,
solid colors, draw order), [../61_isometric_view/DESIGN.md](../61_isometric_view/DESIGN.md)
(the 2:1 view), [../64_directional_sprites/DESIGN.md](../64_directional_sprites/DESIGN.md)
(direction sets), [../30_tilemaps/DESIGN.md](../30_tilemaps/DESIGN.md) and
[../57_one_tilemap_model/DESIGN.md](../57_one_tilemap_model/DESIGN.md) (tilesets,
faces), [../56_scene_grid/DESIGN.md](../56_scene_grid/DESIGN.md) (scene cell).

## 1. Purpose and scope

Isometric art is usually drawn whole: one picture of a house that stands on 2x2
cells. genie has no good place for it:

| Today | What goes wrong |
|---|---|
| Painted on walls | Slanted: the picture is already isometric. |
| A Card block | One cell wide, cut to the cell, gaps between cards. |
| A block stamp (removed by this project) | Cuts a render across three faces of a box; for one view direction, and nothing may leave the box. |
| A `SpriteComponent` | One object per building, sorted by one point: a barrel in front of a 3x2 factory's wall is drawn behind it. |

This project adds the **building**: a box of W x D x H cells placed on a tilemap
as one thing, drawn with one picture per view direction, or as shaded blocks
where there is no picture. It also makes isometric art land on whole pixels, and
adds ground tiles drawn as diamonds.

In scope: the building in tilesets, tilemaps, drawing, physics, navigation,
occlusion, editor, scripts and MCP; pixel snapping in turned views; diamond floor
art; a building output of the GLB importer.

Not in scope:

- Opening a building (hidden floors, interiors): one picture cannot be cut. Use
  walls and levels, or several buildings.
- Footprints that are not rectangles. Use several buildings, or `"solid"` (3.1).
- State or scripts per building. What needs its own script is an object.
- Hexagonal maps and ratios other than 2:1, as in 61.

Changes `src/baked` (tileset_definition, baked_atlas), `src/toolchains` (tileset,
texture_atlas), `src/scene` (tile_face, tilemap_*, block_shape, block_order,
camera_component, scene), `src/render/tile_quads`, `src/imgui`, `src/physics`,
`src/navigation`, `src/editor`, `src/mcp`, `tools/import`.

## 2. Design goals

1. **The box is the truth, the picture is only its look.** Order, collision,
   navigation, shadows and occlusion come from the box and never depend on a view
   or on art.
2. **Complete without art.** A box with no picture for a view is drawn as blocks,
   so a level can be laid out first and drawn later, without placing it again.
3. **Pixel-perfect in the isometric view.** At zoom 1 every opaque pixel nothing
   covers equals the source image, wherever the camera is.
4. **Cheap for the artist.** One image per building is enough for a game with one
   view. It is never sliced, stretched or bound to the box's outline.
5. **No new order of things.** Maps keep their chunks, pages, undo, saves and
   replication, and blocks their drawing and ordering code.

## 3. Key abstractions

### 3.1 The building, in the tileset

`tile_group_kind::Building`, beside `Terrain` and `Stamp`:

| Field | Meaning |
|---|---|
| `box` | `[W, D, H]` in cells, 1 to 32 each, for a building whose front faces south: W along x, D along y, H levels. |
| `variants` | One tile per look (a red and a blue house), with weights, as stamps have. |
| `color` | Of the blocks drawn where there is no picture; also the palette's. |
| `solid` | D strings of W characters, north row first: `#` stops bodies, `.` does not. Default all `#`. For the lowest level; higher ones are solid throughout. |
| `shadow` | `Picture` (default), `Box`, or `None` for art with its shadow painted in (4.7). |

Each variant's `tile_def` names its art: `image` for every view, and optionally
`image_top` and `image_side` in place of it in those pitches. All may be empty.

- The `occluder` tile property works as on any tile: `Full` blocks light along
  the footprint. `collision` is not read; `solid` decides.
- **A variant's id is the hash of the building's name and the variant's number**,
  not of an image as for other tiles: adding or renaming art must not orphan the
  buildings already placed.

Two fields of the tileset's `"grid"` and one of the scene give the scale:

| Field | Meaning |
|---|---|
| tileset `grid.tile_size` | Pixels per cell of top and side art, as today. |
| tileset `grid.isometric_width` | Pixel width of one cell's diamond in isometric art (128 for 128x64). 0: the tileset has none. |
| scene `"isometric_cell_width"` | 3.6. |

### 3.2 The building, on a map

Four faces `building_south`, `building_west`, `building_north`, `building_east`
(`tile_face` 10 to 13), named by the side the **front** looks to, in the existing
chunk entries `[cx, cy, face, level, ids]`. The id is the variant's tile.

- It is stored once, at its **anchor**: the north-west cell of the cells it
  covers, on its lowest level, whichever way it is turned. Turned east or west it
  covers D x W cells.
- Needs a map that `takes_structure()` (57 section 3.2).
- **What a building covers it owns.** Placing one removes the blocks, walls, ramps
  and floors inside its box, except the floor under it and the floor on top of it.
  The editor and MCP do not paint blocks or walls into one. Whatever a raw write
  (`set_tiles()`, a `box` that grew) puts there stays: it is drawn and solid, and
  nothing is promised about its order against the building.
- Two buildings never overlap. Placing refuses it. If raw writes or a changed
  `box` make two overlap, the first by level, row and column counts, and the other
  is neither drawn nor solid, with one warning.

`building_index` (derived, per page, kept by chunk revision) lists the valid
buildings and answers `at(cell, level)`. Everything asks it; nobody else reads the
four faces.

### 3.3 The box as a shape

`building_shape(w, d, h)` returns a `block_shape` whose cell coordinates run to W,
D and H instead of 1: a footprint, `bottom` 0, `top` H, five faces. It is interned
and has no id, so it is not in the catalogue and no block can name it.

The code of 71 takes any shape's footprint and height, so these work on a building
as on a cube: `block_quads()` (the blocks fallback), the relation of an object to
a solid in `block_draw_order()`, `contains()`, `height_at()`, shadow casters and
guide lines. Its faces have no slot; they show the group's color with form shading
(71 section 5.2) in every mode, also in the game.

### 3.4 Which picture a view shows

The building's front is a facing in the sense of 64 (south 0, east 4, north 8,
west 12), and the slot follows from it and the view as for a sprite (64 section
2.3). A set of eight therefore splits by pitch:

| Pitch | Slots | Front to the south, view North |
|---|---|---|
| `Top` | `down`, `right`, `up`, `left` | `down` |
| `Isometric` | `down-left`, `down-right`, `up-right`, `up-left` | `down-left`: the front on the left |
| `Side` | as `Top` | `down` |

So files are `house-down-left_color.png`, or whatever the atlas's name pattern
says. Four isometric images serve both four camera directions and four ways of
turning the building in one view.

- **A slot nobody drew shows blocks**, not the nearest image as for sprites: that
  image has the outline of another box. `"mirror": true` in the atlas's
  `"directions"` still counts as drawn; it is off by default because it flips
  signs and light.
- **An image without a direction** is the one for a front to the south in the
  North view: `down-left` if the tileset has an `isometric_width`, else `down`.
  One-view games need no suffix.
- `Side` shows `image_side`; without it the part of the `Top` image between the
  ground and H levels, its front, since a top view draws a box W wide and D + H
  high with the front below.
- An image that is not loaded yet draws nothing. An image that does not exist
  draws blocks.

`baked_atlas`'s set record gains `members`, the slots that were drawn or mirrored,
because the filled table cannot tell them from borrowed ones. `building_image()`
(`src/scene/shown_image`) is the only code that applies this section.

### 3.5 Where the picture stands

One upright card, never foreshortened, as 61 draws sprites.

- **Scale** is uniform. Isometric: a cell's diamond (`cell * sqrt 2`) over
  `isometric_width` world units per pixel. Otherwise `cell / tile_size`.
- **Pivot.** The image's pivot pixel lies on the box's near corner (isometric: the
  south corner of the diamond, in any direction) or on the middle of its near edge
  (`Top`, `Side`), at the height of its lowest level.
- **Default pivot**, for an image without an entry in the atlas's `"pivots"` (or
  with the unset value, its middle): its bottom edge, with the image centred on the
  box's width. So a picture cut to its
  box needs no pivot, and one with a painted shadow or a wide roof needs one.
- A level is no whole number of pixels high, so where whole pixels are asked for
  (3.6) a card on an upper level is moved to the nearest one.
- The picture may leave the box on any side: antennas, awnings, chimneys. Chunk
  bounds grow by box and picture, as they do by `overhang()`. What leaves the box
  is ordered with the box, so a far overhang can cover a neighbour wrongly.

### 3.6 Whole pixels

Measured with real 2:1 art on sprites, zoom 1, a cell of 100 / `sqrt 2` units and
100x50 diamonds: pixels of an uncovered building equal to the source were 100% with
the camera at (0, 0), 42 to 49% at (13, 50), and 100% again at (12.728, 49.497), the
nearest point whose screen position is whole. Two things are missing:

1. `camera_component::snap_to_pixels()` rounds the camera's world x and y, which
   are not the screen's axes when the view is turned or foreshortened. It takes
   the view's heading, pitch and lift, and rounds the camera's **screen** position
   instead. In a `Top` view looking North nothing changes.
2. A diamond is `cell * sqrt 2` wide, never whole for a round cell. The scene gets
   `"isometric_cell_width"` (int32, 0 = off, a multiple of 4): then `cell_size()`
   is that width over `sqrt 2`, and `"cell_size"` is not read. 128 gives a cell of
   90.51 units and diamonds of exactly 128x64 pixels.

One world unit then stays one pixel at zoom 1 for everything: buildings, ground,
characters, text. With `"pixel_snap"` the zoom is a whole number, as today.

### 3.7 Diamond ground

The atlas's `.meta` names the images that are 2:1 pictures of a flat cell:
`"diamonds": ["road", "grass*"]`, where a final `*` stands for any ending. Any tile
can use one. On a floor or a block's top it is fitted to the cell with other texture
coordinates: the cell's corners take the middles of the image's edges.

| Cell corner | On the image |
|---|---|
| north-west | middle of the top edge |
| north-east | middle of the right edge |
| south-east | middle of the bottom edge |
| south-west | middle of the left edge |

- On screen the cell is exactly that diamond, so each pixel shows its own texel
  (3.6). In turned and top views the art turns with the ground like any floor.
- Terrains, transitions, collision, animation and upper floors work unchanged.
  On a wall such an image is a picture like any other.
- The toolchain makes the pixels within two of the diamond's edge opaque, filling
  the transparent ones from their neighbours: artists' stepped edges differ by a
  pixel from what the GPU covers, which would leave holes between tiles. All other
  alpha is kept.
- Its normal map is authored on the screen, so its directions are turned back an
  eighth at bake.
- Ground with thickness (a raised kerb, a cliff) is a building of 1 x 1 cells.

## 4. Drawing

1. `expand_tilemap_cells()` emits one entry per visible building, named by its
   anchor and face. The quad tree finds it by its whole extent.
2. Cull volumes and slices (67) test it once, at the cell in the middle of its
   footprint and on its lowest level, like a wall: shown, faded or hidden whole.
3. **Order.** `volume_item` carries the building's shape. Blocks have a total order
   because cells are equal boxes; boxes of several cells do not. Two boxes that do
   not intersect always have an axis that separates them (x, y or height), and
   which of them the viewer meets first follows from it. So as soon as one box of
   several cells is drawn, `volume_draw_order()` gives up the chain of cells and
   ties every two items whose screen rectangles overlap in a strip; the
   topological sort that objects already use makes one order of the ties. (Making
   a building one entry in the chain, the first idea, fails where two cells that
   the chain puts on either side of it are themselves not comparable.)

   Without buildings the total order stays, at its present cost. Axis-aligned boxes
   can form a cycle only if at least three overlap each other on screen at different
   heights; then the farthest goes first, as for cards today.
4. An object is compared with the box's depth range on the object's own screen
   column (71 section 4.2). That is exact for any W x D, where no single sort point
   is. An object inside the footprint (on a `.` cell) is drawn in front.
5. `tile_quads` draws the card or the blocks. Both join the map's batches.
6. **Light.** The card is lit as an upright sprite standing on its pivot: one
   ground position for the whole picture. It receives no shadows. The blocks are
   lit as blocks.
7. **Shadows**, with the map's `"cast_shadows"`. `"Picture"` projects the picture
   the view shows, as a sprite's card is (33 section 3.2): a box is a poor outline
   for a well or a fir. The card stands across the middle of the footprint, so a
   pixel's height is how far above that line it is drawn; what is below it is the
   front of the base and casts nothing. A sprite's card always faces the viewer and
   its shadow fades when the light shines along it. A building has a known
   footprint, so its card runs across all of it as the light sees it, halfway between
   the near and the far edge (`shadow::footprint_line`), and no light shines along it. Every light sees the same
   picture; its left and right swap when the light crosses the view's horizontal. A
   flat roof casts up to half the footprint's drawn depth too far.
   `"Box"`, a view without a picture and the Blocks mode cast the box's faces as a
   block's. `"None"` casts nothing.
8. The Blocks mode of the editor draws every building as blocks.

## 5. Physics, navigation, occlusion

All take footprints through the functions that already serve blocks
(`tilemap_chunk_block_collision()`, `tilemap_slice_collision()`,
`tilemap_chunk_occluders()`), emitted by the chunk of the anchor; a footprint may
reach past that chunk.

- Floor plane: one polygon set per level it covers. The lowest level follows
  `solid`, merged into rectangles.
- Vertical plane: each depth row it covers fills W x H (or D x H) cells, skipping
  rows and columns that `solid` leaves open on the lowest level.
- Navigation rasterizes the same polygons. The box's top is not a floor; paint one
  on the level above to walk there.
- `solid` turns with the building.

## 6. Editor

- **Palette.** Buildings are listed after stamps with their picture, or their box
  in color, and their size. A building is a brush: `tile_brush::kind_t::building`
  with `turns`.
- **Placing.** The ghost shows picture and footprint under the pointer, red where
  another building is in the way. One click places one, a drag places more without
  overlap. `[` and `]` turn it, as they turn blocks; variants are in the panel's
  combo. Rectangle fills an area with whole ones. The surface choice is ignored.
- **From blocks.** Over blocks that fill exactly a box of the brush's size, in
  either orientation, the ghost takes their place and turn, so a click replaces
  that part of a block-out.
- **Erase, pick** act on the whole building from any of its cells or visible
  pixels (the picture's alpha, then the box).
- **Without art.** *New building* in the panel takes a name, a size and a color
  and writes the entry to the tileset's source, as the tileset editor does (51).
  It proposes the size of the block-out the pointer was last over.
- **Guide.** *Show guides* draws the box over the building. *Export guide* writes
  the box's outline as a PNG at art scale with its pivot, per direction, for a
  layer in the paint program (71 section 7.1).
- Undo, pages and levels as for tiles. One placement is one step, with what it
  removed.

## 7. Public API contract

### 7.1 Sources

```json
"grid": {"tile_size": [64, 64], "isometric_width": 128},
"buildings": [
  {"name": "house", "box": [2, 2, 1]},
  {"name": "factory", "box": [3, 2, 2], "shadow": "None", "solid": ["###", "##."],
   "images": ["factory", {"isometric": "factory-b", "top": "factory-b-top"}]}
]
```

`"images"` has one entry per variant, default the building's name. An image that
does not exist is a warning, not an error (goal 2). A box out of range, a `solid`
that does not match the box, an `isometric_width` that is no multiple of 4 and, in
the atlas, a diamond that is not twice as wide as high fail the bake.

Baked: the tileset's format version goes to 4, the atlas's goes up by one.

### 7.2 `TilemapComponent` methods

`page` is the last argument of each and defaults to the active page; `facing` is
`South`, `East`, `North` or `West`; `x`, `y`, `level` name any covered cell except
when placing, where they are the anchor.

| Method | Returns |
|---|---|
| `place_building(x, y, name, facing, level, variant)` | Whether it was placed. False, changing nothing, if another building is in the way. Variant -1 picks by weight from the map's seed. |
| `can_place_building(x, y, name, facing, level)` | What `place_building()` would return. |
| `remove_building(x, y, level)` | Whether there was one. |
| `get_building(x, y, level)` | `name`, `facing`, `variant`, `x`, `y`, `level` and `size` (as it stands), or null. |
| `building_cells()` | Every anchor as `[x, y, level, ...]`. |

An unknown name or facing, or a map that takes no structure, raises
`std::runtime_error`, as `set_tiles()` does. The tile methods do not accept the
four faces.

### 7.3 MCP

`place_buildings` (several at once, with the refused ones in the answer) and
`remove_buildings`; `get_tilemap` and `get_tilemap_cells` list buildings; the paint
tools skip cells inside one and count them as `inside_buildings`; the tileset
listing shows name, box and, under `pictures`, the drawn directions of each view. Artists' agents get
`export_building_guides`.

### 7.4 GLB importer

`--output building` writes, for each `--view`, the directions asked for as one set,
and a `"buildings"` entry whose box is the model's bounds in cells. Importing again
keeps what was added to the entry and to the tileset.

## 8. Design decisions

- **D1. A box with pictures, not pictures with a footprint.** The box works before
  and without art, and in every view. Rejected: two diagonal planes per cell (a
  square picture is stretched by 1.41, the plane vanishes after a quarter turn, and
  a 2x2 building is not at one depth).
- **D2. On the tilemap, not an object.** Hundreds of buildings cost chunk entries
  and get painting, pages, undo and saves. Rejected: a `BuildingComponent`; what
  needs a script is rare and can be one object beside its building.
- **D3. Stored at the anchor only.** Rejected: marking every covered cell, which
  repeats one fact W x D x H times and must be repaired after any partial write.
- **D4. Four faces instead of packed turns.** Tile ids use all 23 bits that pass
  through a float unharmed (71 section 3.5), so an id has no room for a turn. Ramps
  set the precedent.
- **D5. Blocks for a missing view.** Rejected: the nearest image (64), which shows
  a box of other proportions.
- **D6. The cell follows the diamond.** Rejected: a zoom of `sqrt 2` with a round
  cell, which breaks "one unit is one pixel" for all sprites and text, so that only
  buildings would be sharp. The price is a cell size that is not round, in scenes
  that ask for it; scripts convert with `world_to_cell()` and `cell_to_world()`.
- **D7. Diamond art is a texture mapping, not a grid.** 61 removed isometric grids
  because every feature needed a second implementation. This adds none.
- **D8. One card, one light position.** Splitting the picture over the box's faces
  would light each side, but resamples the picture and loses
  what leaves the box. It can be added later for the part inside the box.

## 9. Constraints and invariants

- No result of physics, navigation or a script method depends on a view, on art or
  on whether an image is loaded.
- A building is drawn, hidden, picked and erased whole.
- Removing all buildings from a map leaves drawing, order and cost as before this
  project.
- Both renderers show the same picture (01, "One render path").
- Toolchains write binary only.
- `"isometric_cell_width"` of 0 leaves every existing scene untouched.

## 10. Limits

- Under ground perspective the picture is scaled at its pivot like any billboard;
  its painted base does not converge with the ground.
- Painted shadows leave the footprint and fall on neighbours drawn before. Use
  `"shadow": "Picture"` or separate shadow images on a floor.
- A character under a canopy is drawn in front of all of it. Make the canopy a
  building of its own on the level above.
- Art that does not fill its box, or exceeds it, stands beside its lot: the guide
  (6) shows it.
- Whole pixels are promised for the isometric view only. Top and side views of a
  scene with an `"isometric_cell_width"` are not on whole pixels.

## 11. Integration boundaries

- No wish or bison change is expected.
- Depends on 71 for shapes and order, 64 for slots, 57 for faces. A change to
  `block_draw_order()` must keep buildings in its tests.
- Replaces 62 section 5 (block stamps), which are removed: nothing used them, their
  art is hard to draw by hand, and a building does the same job with one picture.
- 72's measurements of the draw order are the baseline for section 4, item 3.
