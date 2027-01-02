# 62_glb_import -- implementation plan

Implements [DESIGN.md](DESIGN.md). Section numbers below refer to it.

**Ordering.** Follow the steps in order; each keeps the build and the existing
tests green. Update this plan before diverging from it and tag each step's
result when done.

## Step 1: sliced animations [DONE]

**Goal:** every piece of a sliced animation has all its frames (section 6).

**Deliverables:** union of opaque pieces in `texture_atlas_toolchain` and
`tileset_toolchain`; `output_version()` of both raised.

**Tests:** an animation whose pieces are empty in some frames, in
`test_texture_atlas_toolchain.cpp` and `test_tileset_toolchain.cpp`.

## Step 2: block stamps, data and placement [DONE, REMOVED BY SPEC 75]

**Goal:** a block stamp can be baked, loaded and placed by code (section 5).

**Deliverables:** `tile_group::block_depth` with parsing, serialization,
validation and baked format 3; the `"block_depth"` key of a stamp in a tileset
`.meta`; `block_placement()`, `find_block()` and blocks in
`place_wall_stamp()`; the `TileGroup` record's field; the `place_stamp` method
and MCP `paint_tiles`.

**Tests:** definition round trip and validation errors; toolchain `.meta`;
placement of every face, region, level and anchor; whole-block lookup; script
method; MCP painting with undo.

## Step 3: painting blocks in the editor [DONE, REMOVED BY SPEC 75]

**Goal:** a block is chosen, previewed, painted and erased like any stamp.

**Deliverables:** the tile tool in `Top`, `Isometric` and `Side` views: ghost,
brush, rectangle, whole-block eraser and picker.

**Tests:** `test_tile_tool.cpp`: click to paint, undo, erase whole and one
piece with Shift, pick.

## Step 4: importer [DONE]

**Goal:** `glb_import.py` writes sprites and tilesets (sections 2 to 4 and 7).

**Deliverables:** the script and its command line.

**Tests:** `tools/import/test_glb_import.py`, registered with ctest: planning,
reduction, face projection and output on synthetic arrays without `bpy`;
with `bpy` a small cube GLB written by the test, checked pixel by pixel; both
baked by `genie_asset_processor` when available.

## Step 5: verification and documentation [DONE]

**Goal:** a real animated model is painted from the tileset and drawn right.

**Deliverables:** `docs/importing.md`, `docs/tilemaps.md`, `docs/mcp.md`,
`README.md`; `spec/30_tilemaps/DESIGN.md` for the new group field.

**Tests:** the engine run on an imported model, sprite and tiles side by side.

**Result:** a lantern (32 and 64 pixel tiles) and a walking fox, painted
as isometric blocks with `place_stamp`, fall exactly where the sprites do on
both renderers and differ only along edges; a `top` lantern stands as a wall.
The full ctest run passes.

## Completion Criteria

- One command turns a GLB into a prefab and a tileset that bake without edits.
- A painted isometric block draws the same picture as the sprite.
- All tests pass, and importers skip cleanly without their Python packages.
