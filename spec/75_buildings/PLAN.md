# 75_buildings -- implementation plan

Design: [DESIGN.md](DESIGN.md); "section N" below refers to it. Follow the
steps in order and keep the existing tests green after each. Update this plan
before diverging from it, and record each step's result as a **Status** line.
No bison or wish change is expected; if one turns out to be needed, propose it
first.

| Stage | Steps | Gives |
|---|---|---|
| A. Whole pixels | 1 | Sharp isometric scenes, for sprites too |
| B. Buildings | 2-6 | One picture or blocks, placed, ordered, solid |
| C. Every view | 7 | Turned buildings, art per direction, importer |
| D. Diamond ground | 8 | Roads and pavements drawn as diamonds |
| | 9 | Demo and documentation |
| E. Cleanup | 10 | Block stamps removed: buildings replace them |

Stages A and D do not depend on B and C.

## Step 1: whole pixels

**Goal:** a snapped camera puts art on whole pixels in every view (section 3.6).

**Deliverables:** `camera_component::snap_to_pixels()` and `snap_to_reference()`
with the view's heading, pitch and lift; `resolve_game_camera()` passing them;
scene field `"isometric_cell_width"`, read by `scene::cell_size()`; its entry in
the Inspector, which shows the resulting cell.

**Tests:**

- `src/scene/tests`: for all eight headings and random camera positions, the
  screen position of cell corners is whole; `Top` looking North gives the same
  numbers as before; odd viewport sizes; the reference size variant.
- `cell_size()` with the field off, on, and not a multiple of 4 (rounded, one
  warning).
- `src/imgui/tests`, both backends: a noise sprite with its pivot on a cell corner,
  isometric, camera at several places: every pixel equals the source.

**Status:** done. `CameraPixelSnap.*`, `SceneFields.IsometricCellWidth*`
(`src/scene/tests`) and `IsometricPixels.SpriteEqualsItsSource` pass; the last runs
the app on both backends (`tests/test_isometric_pixels.cpp`), because the pixels
depend on everything between scene file and window. Two changes: a width that is no
multiple of 4 is rounded without a warning, and the Inspector says in the field's
description what the cell becomes.

## Step 2: the building in assets

**Goal:** a tileset can hold buildings (sections 3.1, 7.1).

**Deliverables:** `tile_group_kind::Building` with its fields and
`grid.isometric_width` in `tileset_definition` (JSON, validation, baked version 4);
`"buildings"` in the tileset toolchain, with ids from name and variant number;
`members` in the atlas's set record and its version; the tileset listing of MCP.

**Tests** (`src/baked/tests`, `src/toolchains/tests`, `src/assets/tests`):

- Round trips; each refusal of section 7.1.
- No image, one image, variants, per-pitch images; a missing image warns.
- Adding, renaming and removing art keeps the ids.
- `members` for 1, 4 and 8 drawn directions, with and without `mirror`.

**Status:** done. Toolchain, asset and baked tests pass. The tileset listing shows
name, box and number of variants; the drawn directions come with step 6's MCP
tools, which need them.

## Step 3: the building on a map

**Goal:** buildings can be placed, found and removed (sections 3.2, 7.2).

**Deliverables:** the four faces in `tile_face`; `building_index`;
`place_building()` and the other methods of section 7.2; `bounds()` with the whole
extent.

Covered cells are not filtered in the readers of blocks, walls, ramps and floors:
placing empties the box, and what a raw write puts there later is the writer's
(DESIGN 3.2). `faces()` and `block_levels()` therefore stay as they are, and
`filled()` lists the building faces, which brings the chunks that hold only
buildings to everything that walks chunks: `layer::insert_object_cells()`,
`tilemap_level_collision_chunks()` and its revision, `physics_manager`,
`nav_manager`, `tilemap_ao_cache`, `scene_overlays` and MCP's map listing. Nobody
but `building_index` reads the ids of the four faces.

**Tests** (`src/scene/tests/test_building_index.cpp`, `test_tilemap_component.cpp`):

- Every facing covers the right cells, also across chunk edges and below level 0.
- Placing over blocks and walls removes them, over a building changes nothing.
- Overlaps from raw writes and from a grown `box`: who wins, one warning.
- Pages, clone, save and load, undo payloads, prefab and network round trips.
- A map without buildings never builds an index.

**Status:** done (`BuildingIndex.*`).

## Step 4: drawing blocks and order

**Goal:** buildings without art are drawn in the right place and order
(sections 3.3, 4).

**Deliverables:** `building_shape()`; entries, culling and bounds in
`tilemap_draw`; the chains of section 4, item 3 in `block_order`; casters and
lighting as blocks.

**Tests:**

- `test_block_draw.cpp`: faces, colors and hidden sides of a box.
- Draw order, as `IsometricDrawOrder.*` and the block tests do: random boxes of up
  to 4x4x4 among blocks, walls, floors over and under them, and objects, painted in
  the computed order and compared pixel by pixel with the nearest surface, in the
  isometric, top and perspective views. Objects that cut into a box are left out.
- A 1x6 and a 6x1 box with objects along every side.
- A cycle still draws each item once.
- Cull volumes and slices take a building whole; a building whose anchor chunk is
  off screen is drawn.

**Performance:** the stress scenes of 72 without buildings: no change. 2000
buildings of 2x2 on one map: record order and emission time here.

**Status:** done (`src/scene/tests/test_building_draw.cpp`). The order differs from
the first design: pairs separated by an axis instead of entries in the chain
(DESIGN section 4, item 3). The order test compares lines of sight through 150
random scenes in ten views instead of painted pixels, as
`WhatIsDrawnLastIsWhatIsNearest` does for blocks. All on screen at once, Release,
this container:

| Items | Expand | Order |
|---|---|---|
| 2000 buildings of 2x2x2 | 0.2 ms | 4.0 ms |
| the same area in cubes (16000), no building | 4.3 ms | 6.4 ms |
| 200 buildings among 14400 cubes | 3.6 ms | 21 ms |

Without buildings the code path is the former one. Mixing costs about three times
as much per item, because pairs replace the chain.

## Step 5: one picture

**Goal:** a building shows its art on whole pixels (sections 3.4, 3.5).

**Deliverables:** `building_image()` for images without a direction; the card in
`tile_quads` with scale, pivot and default pivot; animation on the map's clock;
picking by alpha.

**Tests:**

- `building_image()`: loaded, loading, missing, wrong pitch.
- Scale and pivots for square and long boxes, cut and overhanging art.
- Both backends: a noise picture of 2x2 and 3x2 cells equals its source with the
  camera at several places; a building in front covers it correctly.
- The case that started this project: props in front of both near walls of a 3x2
  building are in front, those behind it are hidden.

**Status:** done (`BuildingPicture.*`, `IsometricPixels.Buildings*`,
`IsometricPixels.Props*`, the last two on both backends). Found on the way: the
screenshot's outermost pixels are the window's border and are not compared; a level
is no whole number of pixels high, so a card on an upper level is rounded to one.

## Step 6: solid and editable

**Goal:** buildings take part in the game and can be painted (sections 5, 6, 7.3).

**Deliverables:** footprints in the collision, slice and occluder functions, and
through them physics, navigation and light; the building brush, ghost, turning,
erase, pick, replacing blocks, *New building*, guides and their export; the MCP
tools.

Turning a building works from here on; its other views show blocks until step 7.

**Tests:**

- `test_tilemap_collision.cpp`, `test_tilemap_occluder.cpp`: every facing, `solid`
  with holes, levels, vertical rows, a footprint across chunks; moving the last
  building away clears its shapes.
- Physics and navigation: a body stops at the wall, walks onto a `.` cell, and a
  path goes round.
- `test_tile_tool.cpp`: place, drag without overlap, refuse, turn, erase from any
  cell, pick, snap to a block-out in both orientations, one undo step each.
- *New building* writes the source and keeps what was there.
- MCP: placement with refused entries, listings.

**Status:** done (`TilemapCollision.*Building*`, `PhysicsManagerTest.ABuilding*`,
`NavManagerTest.PathGoesRoundABuilding`, `TileToolTest.*Building*`,
`BuildingToolsTest.*`, `TilePaletteWindowTest.*Building*`,
`McpTest.BuildingsArePlacedListedAndRemoved`). *New building* proposes the size of
the block-out the pointer was last over. The MCP paint tools leave out cells inside
buildings and count them as `inside_buildings`.

## Step 7: every view

**Goal:** art per direction, in all pitches (sections 3.4, 7.4).

**Deliverables:** sets, mirroring and `image_top`/`image_side` in
`building_image()`; the front part of a top image for `Side`; drawn directions in
palette and guides; `--output building` in the importer.

**Tests:**

- The table of section 3.4: every facing, direction and pitch; each missing slot
  shows blocks; mirrored art keeps its pivot.
- Screenshot of one building with eight images, all its turns in `Top` and
  `Isometric`.
- Importer: an L-shaped model gives a set and a box that agree in every direction;
  importing again changes nothing.

**Status:** done (`BuildingPicture.*`, `IsometricPixels.EveryTurnShowsItsOwnPicture`
on both backends, `test_glb_import.py` with Blender 5.3). The importer stretches
heights to the grid (`--match-grid`) for buildings, or the box of the isometric and
the top view would differ; four directions are the default, and only one
animation can be imported.

## Step 8: diamond ground

**Goal:** flat cells drawn as diamonds (section 3.7).

**Deliverables:** `"diamonds"` in the atlas's `.meta` and a flag per baked image,
with the filled edge and turned normals; texture coordinates in `tile_quads` and
the ghosts. (Changed from `"art": "Diamond"` per tile: the edge and the normals are
the image's, so the atlas has to know anyway, and then nothing else does.)

Begin with the pixel test below on hand-made tiles: if the GPU's edges and the
filled image do not meet without holes, change the design before the rest.

**Tests:**

- Both backends: a field of two alternating noise tiles equals the sources apart
  from the filled edge, with no uncovered pixel, at several camera places.
- A road turns with the view; transitions put each corner where section 3.7 says;
  upper floors and animated tiles.
- Toolchain: filled pixels, kept alpha, wrong image size.

**Status:** done (`IsometricPixels.Diamond*` on both backends,
`TextureAtlasToolchainTest.*Diamonds*`). The pixel test passed at once: between
whole corners no pixel centre ever lies on the edge of a 2:1 diamond, so two tiles
neither share nor miss one.

## Step 9: demo and documentation

**Goal:** the feature can be learned.

**Deliverables:** a demo scene `tilemap_buildings`: a small town with diamond
roads, buildings of several sizes with and without art, a character among them, T
turning the view; its art made for the project; `docs/tilemaps.md` (buildings,
diamond ground), `docs/perspective.md` (isometric art, whole pixels; the paragraph
saying that diamonds do not fit a tilemap), `docs/importing.md`,
`docs/scripting.md`, `docs/mcp.md`; the README's feature list; `spec/61`, `62` and
`71` where this project changes what they say; `spec/INDEX.md`.

**Tests:** the scene in `tests/test_demo_lighting.cpp` on both backends: the
character in front of and behind a building, blocks where there is no art.

**Status:** done (`DemoScreenshotTest.BuildingsHide*` on both backends,
`demo_scene_tilemap_buildings`). The art is rendered from small models by
`tools/demo_content/sprites/town.py`; the town was laid out through the MCP tools.

## Step 10: no block stamps

**Goal:** one way to put pre-rendered isometric art on a map. Block stamps (62
section 5: a stamp with `block_depth`, its art cut over three faces of a box) were
never used in a project, are hard to draw by hand, and buildings do the same job
with one uncut picture per view.

**Deliverables:** `block_depth` and the unfolded box gone from the tileset
definition (a source that still has it fails its bake, naming buildings), the
toolchain, asset, autotile, scripts, editor and MCP; the importer's stamps for the
flat views only, `--output building` for the isometric one; docs and spec 62.
Flat stamps stay.

**Tests:** the block stamp tests go; a source with `block_depth` fails with its
message; flat stamps paint as before.

**Status:** done. Done before step 9, so that the documentation describes buildings
only. The importer refuses `--output tileset` for the isometric view and writes
only the sprite for the default output.

## Step 11: shadows from the picture

**Goal:** a building's shadow looks like the building. Added after the demo: the
box's shadow (step 4) is a poor outline for a well or a pointed roof.

**Deliverables:** `"shadow": "Picture"`, the default; `shadow_caster::picture` and
`shadow::footprint_line`; `"Box"` stays as a choice and where a view has no picture.

**Tests:** the line for every direction of the light, without jumps; the shadow's
place for a light along and across the view; a sprite beside a building.

**Status:** done.

## Completion criteria

- Buildings placed in the editor, by script and by MCP look and collide the same.
- The pixel tests of steps 1, 5 and 8 pass on both backends.
- A scene laid out without art keeps every placement when art is added.
- Maps without buildings draw the same pictures at the same cost as before.
- Linux, wasm and MSVC builds pass; documentation is in step. (Linux: done. The wasm
  and MSVC builds have not been run on this project's changes yet.)
