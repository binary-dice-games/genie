# 57_one_tilemap_model -- implementation plan

Implements [DESIGN.md](DESIGN.md), with both behaviour changes it proposes:
floors are ground on sorted layers (DESIGN 3.4), and flat orthogonal maps in
a `Vertical` scene collide by depth row (DESIGN 3.3, D5).

**Ordering.** Follow the steps in order. Each step keeps the native build
and the existing tests green (tests that set `"volume"` are updated in the
step that makes it meaningless). Rendering changes land on `sdl3_gpu` and
`sdl3_gl` through the shared renderer. Update this plan before diverging and
tag each step's result. Do not run the full ctest (GUI abort dialogs);
run the affected suites.

## Step 1: storage and face rules [done]

**Goal:** one storage model and the capability rules (DESIGN 3.1, 3.2).

**Deliverables:**
- `tilemap_component`: new entries are always `[cx, cy, face, level,
  ids]`; short entries still read as the level-0 floor. A per-page count of
  non-default chunks gives `has_structure()` (any page).
  `takes_structure(tileset)` replaces `volume()`: not a tile sprite, an
  orthogonal grid, and `divisions()` 1 or already holding structure.
- Writes of a non-default face that the rules reject throw. Reads of a face
  the map cannot hold return 0 instead of throwing.
- `divisions()` is 1 for a map with structure (one warning if
  `"cell_divisions"` asks for more). `mirror()` ignores the flip on a map
  with structure. Kept mirrored walls migrate on any map.
- Remove `volume()`, the `"volume"` field, `make_volume()` and its bison
  method. `storage_snapshot()`/`restore_storage()` lose `"volume"`.
  *(Done: they served only Make Volume's undo and were removed with it.
  A malformed entry is repaired to the short form.)*
- `sort_per_tile()` is a `TileSpriteComponent` field. A `TilemapComponent`
  always emits per-tile cells on sorted layers.

**Tests:** short entries read; new entries long; rules per grid and
divisions; reads of impossible faces give 0; a wall forces divisions 1; a
mirror is ignored with structure; snapshot round trip.

**Result:** `test_tilemap_component.cpp` (EntriesAreLong..., WallsRampsAndLevels...,
AWallMakesTheMapUseTheSceneCell...), `test_scene_grid.cpp`
(MapsWithWallsUseTheSceneCell). No snapshot test: the API is gone.

## Step 2: collision, navigation and occluders [done]

**Goal:** one path in every consumer (DESIGN 3.3).

**Deliverables:**
- `tilemap_collision`: walls, ramp guards, slice collision and slice
  occluders depend on the grid only. `tilemap_collision_chunks()` and
  `tilemap_collision_revision()` stay as the level-0 helpers (floors and
  level-0 walls) used by top-down occluders and tile sprites, with no flag.
- `physics_manager`: the floor plane uses the per-level path for every map;
  the vertical plane uses slice collision for every orthogonal map
  (isometric and hex keep world 0, one warning); `follow_floors()` reads
  maps with structure.
- `nav_manager`: the same split; `bake_levels()` and the vertical bake for
  every orthogonal map.
- `occluder_index`, `tilemap_occluder`: wall runs and slice occluders for
  any orthogonal map. `floor_agent_component` drops its flag check.

**Tests:** a flat orthogonal map gives the same floor-plane polygons and
one world; a flat map in a `Vertical` scene collides by depth row; an
isometric map in a `Vertical` scene keeps world 0; navigation of a flat map
unchanged; walls painted on a map with no flag collide.

**Result:** `PhysicsManagerTest.VerticalSceneCollidesAFlatMapByDepthRow`;
the existing physics, nav and occluder tests pass with their `"volume"`
lines removed (walls with no flag). The isometric-in-`Vertical` case is
not covered by a test (it logs once and keeps world 0).

## Step 3: drawing and order [done]

**Goal:** floors are ground on every layer (DESIGN 3.4).

**Deliverables:**
- `sort_order`: on `YSort`/`Axis` layers a `TilemapComponent`'s floor tiles
  draw before the other cells of their sort order, for every map; maps with
  structure keep 53's row order for walls and objects.
- `tilemap_draw`: `volume_drawable()` and wall emission apply to maps with
  structure; drawing bounds and near-row culling likewise.
- `genie_ui_renderer`: walls over a single-entry map, shadows of wall faces,
  the side-view face overlays and the tile tool follow `has_structure()` /
  `takes_structure()`.

**Tests:** on a `YSort` layer a character standing on a flat map's tile
draws after it; existing tilemap render and shadow tests green.

**Result:** `TilemapDraw.FloorsAreTheGroundUnderTheCharacter`; the per-tile
interleave and sort-offset tests now use a tile sprite with
`"sort_per_tile"`. Near-row culling (side view) applies to every map but a
tile sprite. imgui suite green.

## Step 4: editor, MCP and scripts [done]

**Goal:** no conversion step anywhere (DESIGN 3.5).

**Deliverables:** the Inspector's "Make Volume" button and its handler
removed; the tile palette shows faces when `takes_structure()` and writes no
flag; the "Volume Tilemap" template removed; MCP `paint_tiles` checks the
rules, with the new error text; descriptions updated.

**Tests:** the palette offers faces on a flat orthogonal map and not on a
hex map; painting a wall needs no conversion and undoes; MCP faces on a hex
map fail with `wrong_state`.

**Result:** the palette and MCP tests use a subdivided map (`"cell_divisions"`
2) for the rejected case, which needs no hex tileset fixture:
`TilePaletteWindowTest.AFlatOrthogonalMapOffersTheFacesUnlessSubdivided`,
`McpTest.PaintTilesRejectsWallsOnASubdividedMap`.

## Step 5: content, docs and specs [done]

**Deliverables:** demo scenes and prefabs resaved without `"volume"` or a
tilemap `"sort_per_tile"`, chunk entries long; `docs/tilemaps.md`; the
DESIGN files of 30, 45, 53 and 56 (section 11 item closed);
`spec/INDEX.md`.

**Tests:** the demo scene load tests and the tilemap demo screenshots on
`sdl3_gl`.

**Result:** 11 demo scenes resaved (3 lose `"volume"`, short entries made
long; every `"sort_per_tile"` left is on a tile sprite). `test_demo_lighting`
on `sdl3_gl`: the hex, wall-shadow and view-direction scenes pass; the
occlusion test fails before and after (it passes
`--render.occlusion_quality`, which the app does not have).
`test_demo_visibility` on `sdl3_gl` fails its explored-vs-visible brightness
check identically at the previous commit. `sdl3_gpu` has no Vulkan device in
this container.

## Completion criteria

- No `volume()` call or `"volume"` tilemap field outside the short-entry
  reader's comment.
- Flat orthogonal maps collide, navigate and occlude as before in the floor
  plane; their floors draw under objects on sorted layers.
- Walls can be painted on any orthogonal, whole-cell map without a
  conversion step.
