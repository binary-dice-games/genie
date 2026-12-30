# 71_block_shapes -- implementation plan

Architecture and reasons: `DESIGN.md`. Each step leaves the engine working, and
maps painted only with tiles unchanged. Sizes are relative (S, M, L). Steps 1-5 are the
useful first release: shapes in solid colors and tiles, in every view.

## Step 1 -- Shape library (M) -- done

**Goal:** the catalogue as data, with no engine behavior.

**Deliverables:** `src/scene/block_shape.{hpp,cpp}`: `block_shape`, its faces
with `side` and uv, turn and flip, footprint, silhouette, `height_at()`,
`covers`, `pack_block()` / `unpack_block()`, names and ids. Port of the
prototype's shapes, Thin wall with its 16 side sets, and Ramp;
`block_guide_lines()`.

**Tests:** the shape and packing tests of DESIGN section 12, over every shape,
turn and flip.

**Result:** done, in `src/scene/tests/test_block_shape.cpp`. Every shape also has
a bottom, for a view from below and as the top of a flipped shape. `tile_face`
moved to `src/scene/tile_face.hpp`.

**Added on request:** the flat shapes, Card and Sheet (DESIGN 3.2), for upright objects.

## Step 2 -- Storage (M) -- done

**Goal:** maps hold blocks.

**Changed from the first plan:** ramps are not converted on load. A Ramp's slope
stays the `ramp_*` tile it is today, and a Ramp that is colored has a block beside
it (DESIGN 3.5). Runs, guards, floor agents, navigation and ambient occlusion of
ramps keep working unchanged, and an old map is not rewritten by opening it.

**Deliverables:** `tile_face::block`, bounded `is_ramp()` and face masks,
`block_at()`, `set_blocks()`, `block_height_at()`, `block_levels()`, the palette
field, Ramp blocks kept in step with their ramp tile.

**Tests:** round trip, undo, pages of blocks; the value 0 reads as a Thin wall on
the painted sides; placing a Ramp makes a ramp and placing another block or a
floor removes it; every existing ramp test passes unchanged.

## Step 3 -- Drawing and order (L) -- done

**Goal:** blocks with tiles or solid colors in all views, form shaded.

**Deliverables:** block emission in `tile_quads`, hidden sides by `covers`, one
item per block (per panel of a Thin wall) in both orders, the object rules of DESIGN 4.2, form shading,
picking of a block's face, cull volumes and slices.

**Tests:** the prototype's random order scenes in C++, 0 wrong pixels between
blocks, in Side and 3D and all four headings too; objects on, beside and behind each kind of shape; screenshots of a
catalogue scene in four views on both backends; a benchmark of 500 blocks
against the same map of cubes.

**Risk:** the lattice order now ties whole blocks. If a case breaks, order the
parts of that block as separate items.

**Result:** done, in `src/scene/tests/test_block_draw.cpp`: the order is checked against ray
marching of random scenes. Faces are culled by the cell sides they lean toward
(DESIGN 4.1), tested for every shape, turn and view against the drawn winding.
`genie_bench_blocks` times a view of 500 painted blocks in Isometric over the mock
renderer (one run, 4 shared cores): cubes 2.8 ms, as the same tiles without blocks; other
flat-sided shapes 1.7-3.9 ms; stairs and ramps 7.6 ms; round shapes 4.5-8.4 ms; domes
18.7 ms (35 quads each). Without shadow lights; those, and what was made faster
since, are in `spec/72_block_shapes_performance/REPORT.md`.

## Step 4 -- Editor: Blocks and Tiles modes (L) -- done

**Goal:** block out a scene in solid colors, then paint it.

**Deliverables:** the mode switch, shape palette with thumbnails, swatches,
solid-color view, turn, flip, Height, On surface, Recolor, pick, erase, preview,
slot highlight and painting by face in Tiles mode; undo as one entry per stroke;
Show guides and Export reference tiles (DESIGN 7.1).

**Tests:** each tool through the editor's tool functions; painting in Tiles mode
without shapes gives the same map as before; screenshots of both modes;
reshaping keeps tiles and repainting keeps shapes; the Thin wall brush
adds sides; exported reference tiles match the prototype's.

**Result:** done, in `src/editor/block_tools`, `src/imgui/block_tool.cpp` and the
Tiles panel. *Changed:* the Ramp button stays in Tiles mode (DESIGN 7).

*Added later:* painting the shape a cell holds turns it a quarter clockwise
(DESIGN 7), asked for after the step was done.

## Step 5 -- Collision, floor agent, navigation (L) -- done

**Goal:** blocks are solid as they look.

**Deliverables:** collision modes, footprints and silhouettes in
`tilemap_collision`, merging of full cubes, the height check in pre-solve, step
up of 1/4 level, Stairs and Wedges between levels, rasterized footprints.

**Tests:** a body slides around a column and along a diagonal; a platformer body
climbs a Wedge and is stopped by a flipped one; an agent climbs stairs, stands on
a slab and is not blocked by it, while a body beside it is; paths go around
columns and up stairs; painting a tile on a solid block keeps it solid; thin
walls and decorative walls of old maps are unchanged.

**Result:** done. *Changed:* only ramps have side guards; for the other shapes the
pre-solve height check is enough (DESIGN 6.1).

## Step 6 -- Lights, shadows, occlusion (M) -- done

**Goal:** lights treat a shape as what it is.

**Deliverables:** the facing codes of DESIGN 5.1 in both backends' shaders,
caster quads per face, receivers for flat and curved sides, footprint occluders,
ambient occlusion by `covers`.

**Tests:** pixel tests: a rounded corner matches the walls it joins, a column is
lit on the light's side, a cone's shadow narrows, light passes beside a column;
existing lighting, shadow and occlusion images do not change.

**Risk:** the vertex and G-buffer codes are free on paper only. Check them first.

**Result:** done. The vertex and G-buffer codes were free. *Changed:* triangles receive no
shadows, and block faces have a caster limit of their own (DESIGN 5.3).

## Step 7 -- Scripts, MCP, documentation, demo (M) -- done

**Goal:** blocks are usable and explained everywhere.

**Deliverables:** script methods and stubs, `paint_blocks` and
`list_block_shapes`, `export_block_guides`, `docs/tilemaps.md` (with the reference
tiles, for artists), `docs/mcp.md`, `docs/scripting.md`, a
README line, a demo scene like the pictures of DESIGN section 1 with a playable
character.

**Tests:** script and MCP tests; the demo scene in the screenshot suite.

**Result:** done. The demo is `scenes/tilemap_blocks.scene`.

## Completion Criteria

- Every catalogue shape can be placed, turned, colored, painted, walked around,
  and lit in Top, Side, Isometric and 3D on both backends.
- A scene can be built and played with solid colors only, without a tileset.
- Maps painted only with tiles, old walls and ramps included, give the same pixels, collision
  and frame cost as before.
- All tests pass; DESIGN, the index and the docs describe what was built.
