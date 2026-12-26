# 64_directional_sprites -- implementation plan

Design: [DESIGN.md](DESIGN.md). Follow the steps in order and record each
step's result.

## Step 1: direction sets baked into the atlas

**Goal:** every directional image knows its set from the baked file.

**Deliverables:** `src/baked/baked_atlas`: the set list and per-image
`direction_set`/`direction`, encode, decode, `kAtlasFormatVersion` 3, and the
linking function (name parsing, `same_box`, `same_collider`,
`same_occluder`). `texture_atlas_toolchain` calls
it, and the bake cache treats version 2 atlases as stale.
`src/assets/atlas_asset`: the fields on `atlas_image_entry`, and a function
returning the entry to show for a `turn` and mirroring.

**Tests:** linking: stills, frames, 4 and 8 directions, two-member and
incomplete sets rejected, unequal boxes and shapes. Encode/decode round trip. A version 2
atlas is rebaked. `test_atlas_asset`: all turns, mirrored.

## Step 2: sprites and animated sprites

**Goal:** turned views draw the matching image.

**Deliverables:** `"directional"` on `SpriteComponent`; selection in
`genie_ui_renderer` (image resolve, shadow cards, alpha-test picking);
`Flat`, screen-space and pieced meshes excluded.

**Tests:** mock renderer: UV per heading, isometric, two views in one frame,
opt-out, animation time unchanged by a turn.

## Step 3: unequal sizes and pivots

**Goal:** directions with different boxes draw, cull and pick correctly.

**Deliverables:** per-view size and pivot when `same_box` is false; union
culling bounds pushed by `sync_image_pivots()`.

**Tests:** quad rect and picking per heading; a wide side image is not culled
at the screen edge; `test_image_pivot_sync` unchanged for ordinary sprites.

## Step 4: tile sprite pages

**Goal:** `TileSpriteComponent` switches directional pages.

**Deliverables:** page table rebuilt on `revision()`; drawing, culling and
picking use the shown page; `"directional"` field.

**Tests:** page per heading, different layouts, authored clock.

## Step 5: gameplay follows the shown image

**Goal:** collision, occlusion and points match what the player sees.

**Deliverables:** a session gameplay direction from the game camera; one
helper giving the shown image and turning its shapes into the world, used by
`src/physics` (image colliders), `src/scene` (occluders, tile sprite
collision), `src/animation` (sprite points) and `src/net` (the host's
direction on clients); editor collider and occluder outlines per Scene view.

**Tests:** colliders, occluders and points per heading against the drawn
quad; mirrored and isometric; consistent art rebuilds nothing; a turn moves
navigation obstacles; editor view headings leave the simulation alone; client
prediction uses the host's direction.

## Step 6: verification and docs

**Goal:** confirm the result on real output and document it.

**Deliverables:** screenshots in four headings on both backends; the 10,000
sprite measurement; `docs/perspective.md` (naming rule, opt-out);
spec 53 section 6 limitation updated; `spec/INDEX.md` status.

**Tests:** screenshot test as in `tests/test_demo_lighting.cpp`.

## Completion Criteria

- A sprite, an animated sprite and a tile sprite with four directions show
  front, side, back and side across the four views, in top and isometric
  pitches.
- North views render and behave as before.
- Collision, occlusion and sprite points match the drawn image in the game
  camera's direction.
- No string work is added to the draw path, and the measured turned-view
  frame time is within noise of the north view.
