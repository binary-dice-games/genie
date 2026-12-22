# 30_tilemaps — implementation plan

Implements [DESIGN.md](DESIGN.md): the `tile_grid` geometry, atlas
slicing, `tileset_asset`, `tilemap_component`, terrain/stamp painting,
rendering and sorting, physics (full and ramp collisions), navigation,
the editor tools and panels, scripts/MCP, and demo content. Section
references ("DESIGN 4.3") point into that document. Follow the steps in
order. Update this plan before diverging from it, and tag each step with
its result when done (`[done]`, `[done, deviated: ...]`).

The isometric and hexagonal grids these steps built were removed later
([../61_isometric_view/DESIGN.md](../61_isometric_view/DESIGN.md)); the steps
are kept as they were done.

Every step keeps the native build, the `wasm` preset and all existing tests
green. Until step 9, nothing draws tiles, and no existing scene, atlas or
test changes behavior: a `.meta` without `"slices"` bakes a byte-identical
manifest, and a layer without tilemaps sorts, draws and picks exactly as
before.

## Step 1: `tile_grid` geometry [done, deviated: the cell type is `tile_coord` (`cell` is too generic in `bdg::genie`); added `touching()`, `distance()`, `contains()`, `chunk_of()` and tests `OrthogonalCellBounds`, `IsometricOriginIsTopVertexOfCellZero`, `HexPolygonMatchesCellSize`, `SharedVertexIdsHaveSamePosition`, `NeighboursShareAnEdge`, `ChunkOfHandlesNegativeCells`]

**Goal:** one header computes cell, vertex and world geometry for
orthogonal, isometric and hexagonal grids (DESIGN 3.1).

**Deliverables:**
- `src/math/tile_grid.hpp` (header-only, `genie_math`): `enum class
  tile_orientation { Orthogonal, Isometric, Hexagonal }`, `enum class
  stagger_axis { X, Y }`, `struct cell { int32_t x, y; }`, `class
  tile_grid` built from orientation, `cell_size`, `hex_side` and stagger
  axis, with `cell_bounds()`, `cell_polygon()`, `cell_centre()`,
  `local_to_cell()`, `vertex_count()`, `vertex_ids()`, `neighbours()`,
  `render_order(cell range)`, `brush(centre, n)`, `line(a, b)`,
  `chunk_bounds(cx, cy)` (16 × 16 chunks). Doxygen on every public member.
- `src/math/tests/CMakeLists.txt`: add `test_tile_grid.cpp`.

**Tests (`test_tile_grid.cpp`), each orientation (hex: both stagger
axes):** `TileGrid.CellRoundTrips` (`local_to_cell(cell_centre(c)) == c`
over a 40 × 40 range including negatives); `TileGrid.PointsInsidePolygonMapToCell`;
`TileGrid.VertexIdsAreShared` (4 cells per vertex on orthogonal/iso, 3 on
hex; `vertex_count()` 4/4/6); `TileGrid.NeighboursAreSymmetric`;
`TileGrid.RenderOrderIsBackToFront` (each cell's bounding box bottom never
above an earlier overlapping one); `TileGrid.BrushSizes` (n × n on
orthogonal/iso, hex radius counts 1, 7, 19); `TileGrid.LineHasNoGaps`
(consecutive cells are neighbours); `TileGrid.ChunkBoundsContainTheirCells`.

## Step 2: Atlas slicing in the toolchain [done, deviated: added `ReservedCharacterInSourceNameFails`; pixel loading for all images now goes through one `load_channel_pixels()` helper (resample, then crop for pieces)]

**Goal:** an atlas `.meta` can slice images into tile-sized pieces, and
the manifest records each piece's place (DESIGN 3.5).

**Deliverables:**
- `src/toolchains/texture_atlas_toolchain.cpp`/`.hpp`: parse `"slices"`
  (entries `{image, tile_size}`, matched like `"pivots"`); cut every
  channel of a matched logical image row-major into
  `<image>@<col>,<row>` logical images before packing; skip fully
  transparent pieces (by albedo alpha); keep `anim`/`frame` per piece;
  write `"slice": {source, col, row, cols, rows}` on each piece; thumbnails
  per piece; reject a size that is not a multiple of `tile_size`, unknown
  image names, duplicate entries, and source names containing `@` or `,`.
  Class doc comment updated.
- `src/toolchains/asset_meta.*`: accept the new key if the schema
  validates keys.

**Tests (`test_texture_atlas_toolchain.cpp`):**
`TextureAtlasToolchain.NoSlicesBakesUnchangedManifest`;
`TextureAtlasToolchain.SliceCutsImageIntoNamedPieces` (64 × 64 at 16 px:
16 entries with 16 × 16 rects and correct `"slice"` metadata);
`TextureAtlasToolchain.SlicePiecesMatchSourcePixels` (each packed piece
equals its source sub-rect);
`TextureAtlasToolchain.SliceCutsNormalChannelIdentically`;
`TextureAtlasToolchain.TransparentSlicePiecesAreSkipped`;
`TextureAtlasToolchain.SlicedAnimationKeepsFrames`;
`TextureAtlasToolchain.SliceSizeNotMultipleFails`;
`TextureAtlasToolchain.UnknownSliceImageFails`.

## Step 3: `atlas_asset` reads slices [done, deviated: also `image_names()` (needed by `fill_transitions_from_pattern`), test `ImageNamesAreSorted`; tests live in the `AtlasAssetLoadContents` suite]

**Goal:** a loaded atlas reports each piece's slice metadata and lists a
source's pieces.

**Deliverables:**
- `src/assets/atlas_asset.hpp/.cpp`: `struct atlas_slice { std::string
  source; int32_t col, row, cols, rows; }`, `std::optional<atlas_slice>
  atlas_image_entry::slice`, `slices_of(source)` (pieces sorted row-major)
  and `slice_sources()` (sorted, deduplicated).

**Tests (`test_atlas_asset.cpp`):** `AtlasAsset.ImageWithoutSliceHasNone`;
`AtlasAsset.ReadsSliceMetadata`; `AtlasAsset.SlicesOfListsPiecesRowMajor`;
`AtlasAsset.SliceSourcesAreDeduplicated`;
`AtlasAsset.MalformedSliceIsIgnored`.

## Step 4: `tileset_asset` — format, lookup and properties [done, deviated: the definition is a C++ `tileset_definition` mirrored into read-only bison fields (bison keys are hashes, so property maps parsed by `from_json` lose their names; the file is parsed with nlohmann JSON); groups also get stable ids (`next_group_id`); a group-0 tile without corners is a loose tile (exact painting only); extra tests `HexGridRoundTrips`, `MissingAtlasFails`, `CornersMustNameTerrainGroups`, `UnknownPropertyFails`, `SaveToWritesLoadableFile`, `CloneKeepsDefinition`. `SaveRejectsPathOutsideSandbox` is covered by the `save` method's `asset_manager::file_path()` check and moves to step 15's editor tests]

**Goal:** a `.tileset` file loads into a `TilesetAsset` with validated
groups, tiles and properties, indexed for lookup, and saves back
(DESIGN 3.2, 3.4, 5.2).

**Deliverables:**
- `src/assets/tileset_asset.hpp/.cpp`: class registered `"TilesetAsset"`
  (parent `"Asset"`, `EditorIcon`, `Category "Assets"`), record classes
  `"TileGroup"`, `"Tile"`, `"TileProperty"`; `load_contents()` parsing the
  DESIGN 5.2 format (ignore unknown keys; fail on newer `"format"`, missing
  `"atlas"`, duplicate ids, a `"corners"` length other than the grid's
  vertex count, a stamp variant of the wrong size or referencing a tile of
  another group); built-in `collision`/`ramp_heights`/`nav_cost` schema
  entries always present; C++ lookup rebuilt on `"revision"` change:
  `grid()` (returns a `tile_grid`), `tile()`, `group()`, `candidates()`,
  `has_transition()`, `transition_path()`, `property()` with inheritance
  (tile → group → default; transition tiles by corner majority, ties to the
  later group); read-only bison methods `find_candidates`,
  `tile_property`; `save(path)` through the sandbox resolver.
- `src/server/genie_registry.cpp`: register the classes.
- `src/assets/tests/test_tileset_asset.cpp`, CMake entry.

**Tests:** `TilesetAsset.LoadsMinimalFile` (only `"atlas"`);
`TilesetAsset.LoadsDesignExample` (the DESIGN 5.2 JSON);
`TilesetAsset.SaveLoadRoundTrip`; `TilesetAsset.FutureFormatFails`;
`TilesetAsset.DuplicateIdFails`; `TilesetAsset.CornerCountMustMatchGrid`
(square 4, hex 6); `TilesetAsset.StampVariantValidated`;
`TilesetAsset.CandidatesMatchCorners` (weights preserved);
`TilesetAsset.TransitionPathFindsIntermediateGroup`;
`TilesetAsset.PropertyInheritance` (tile, group, default);
`TilesetAsset.TransitionTileInheritsMajorityCorner` (including the tie
rule); `TilesetAsset.BuiltInPropertiesAlwaysPresent`;
`TilesetAsset.SaveRejectsPathOutsideSandbox`.

## Step 5: `tileset_asset` — editing API [done, deviated: `add_stamp_from_slices` takes an optional `into_group` to add a variant; editing methods take/return C++ structs, with bison-method wrappers converting known parameter keys; extra tests `AddTileToTerrainGroupFillsCorners`, `InvalidEditLeavesDefinitionUnchanged`, `BisonMethodsEditTheDefinition`]

**Goal:** every tileset edit the editor needs is a bison method that keeps
the definition valid and bumps `"revision"` (DESIGN 3.2, 3.5, 6.4).

**Deliverables:**
- `tileset_asset`: `add_group`, `remove_group` (its tiles become
  groupless; removing a terrain group used in corners is refused with an
  error), `set_group`, `add_tile` (assigns `"next_tile_id"`), `remove_tile`
  (removes it from stamp variants), `set_tile`, `add_stamp_from_slices`
  (via the tileset's atlas `slices_of()`; one tile per packed piece, one
  variant in source order, 0 for skipped pieces), `add_stamp_variant`,
  `set_property_schema` (built-ins cannot be removed or retyped),
  `set_property` (type-checked), `fill_transitions_from_pattern`
  (`{bits}`, `{bits:02}`, `{a}`, `{b}`; bit order TL = 1, TR = 2, BR = 4,
  BL = 8, hex clockwise; existing images only).

**Tests (`test_tileset_asset.cpp`):** `TilesetAsset.IdsAreNeverReused`;
`TilesetAsset.RemoveTileClearsStampCells`;
`TilesetAsset.RemovingUsedTerrainGroupIsRefused`;
`TilesetAsset.EveryEditBumpsRevision`;
`TilesetAsset.StampFromSlicesKeepsSourceOrder` (an 8 × 8 slice set, with
one skipped piece as 0); `TilesetAsset.StampVariantSizeMustMatch`;
`TilesetAsset.FillTransitionsFromDemoPattern` (against
`edge-grass-water-{bits:02}` image names: 14 tiles, corners per bit);
`TilesetAsset.SetPropertyRejectsWrongType`;
`TilesetAsset.BuiltInPropertiesCannotBeRemoved`.

## Step 6: `tilemap_component` — storage and mapping [done, deviated: `"chunks"` is an index-keyed array of `[cx, cy, 256 ids]` vectors, not a `"<cx>,<cy>"`-keyed map (scene files store hashed keys, so chunk coordinates must live in the value); `"cell_size"` `[0, 0]` means the tileset's tile size; the Create-menu template moves to step 15; extra tests `ChunkRevisionTracksChanges`, `OutOfRangeCellsAreSkipped`, `RawFieldWriteIsPickedUp`, `CellSizeDefaultsToTilesetTileSize`, `BisonMethods`]

**Goal:** a tilemap stores tile ids in sparse 16 × 16 chunks, maps cells
to world space through its object and tileset grid, and round-trips
through scene save/load (DESIGN 3.3).

**Deliverables:**
- `src/scene/tilemap_component.hpp/.cpp`: registered `"TilemapComponent"`
  (`Scriptable`, `ScriptAlias "tilemap"`, `EditorIcon`,
  `Category "Rendering"`, `"chunks"` `Hidden`); fields per DESIGN 3.3;
  lazy `resolved_tileset()` (spec 04 pattern); `get_tile`, `set_tiles`
  (returns previous ids, erases empty chunks, bumps per-chunk revisions,
  marks quad-tree cells dirty), `world_to_cell`, `cell_to_world`,
  `tile_property`, `bounds`, `invalidate`; chunk validation on load
  (pad/truncate with a warning, drop bad keys); cached field pointers for
  hot fields.
- Registration and `object_templates.json` "Tilemap" entry (Create menu
  wiring comes in step 15).
- `src/scene/tests/test_tilemap_component.cpp`, CMake entry.

**Tests:** `TilemapComponent.EmptyMapReadsZero`;
`TilemapComponent.SetTilesReturnsPreviousIds`;
`TilemapComponent.ChunksCreatedAndErased` (including negative cells);
`TilemapComponent.SaveLoadRoundTrip`;
`TilemapComponent.MalformedChunkIsRepaired`;
`TilemapComponent.WorldToCellUnderRotatedScaledParent` (each orientation);
`TilemapComponent.TilePropertyResolvesThroughTileset`;
`TilemapComponent.CloneCopiesTilesNotDerivedState`.

## Step 7: Terrain painting (`tile_autotile`) [done, deviated: propagation leaves a vertex unchanged when no transition chain exists (reported unresolved) instead of overwriting it; erase keeps neighbouring tiles (their corners become unknown), so `EraseReresolvesNeighbours` became `EraseClearsCellsAndKeepsNeighbours`; extra tests `SingleCellGetsTransitionRing`, `EmptyNeighboursStayEmpty`; the bison methods return the changed cells/ids]

**Goal:** painting a terrain group picks weighted random full tiles and
resolves transitions on every grid, inserting intermediate groups where
needed (DESIGN 4.3).

**Deliverables:**
- `src/scene/tile_autotile.hpp/.cpp`: `paint_result paint_terrain(const
  tilemap_component&, const tileset_asset&, cells, group)` (read, set,
  propagate up to 8 rings, resolve with `hash(x, y, seed)` weighted
  choice, best-match fallback, unresolved list), `erase(...)`,
  `fill(...)` (connected same-group region, bounded by used bounds plus one
  chunk). Pure C++, no renderer/editor includes.
- `tilemap_component`: `paint_group`, `erase` and `fill` bison methods
  that apply the result with `set_tiles()`.
- `src/scene/tests/test_tile_autotile.cpp`.

**Tests:** `TileAutotile.AllSixteenSquarePatternsResolve`;
`TileAutotile.IsometricPatternsResolve`;
`TileAutotile.HexPairResolves` (a 64-pattern synthetic tileset);
`TileAutotile.ChoiceIsDeterministicPerCell` (repaint and re-drag give the
same ids; a different seed differs); `TileAutotile.WeightsAreRespected`
(distribution over 10 000 cells within 3%); `TileAutotile.ZeroWeightNeverChosen`;
`TileAutotile.PropagationInsertsIntermediateGroup` (forest next to beach
with only forest↔field and field↔beach transitions);
`TileAutotile.MissingTransitionIsReportedUnresolved`;
`TileAutotile.EraseReresolvesNeighbours`;
`TileAutotile.FillStopsAtOtherGroups`; `TileAutotile.FillIsBounded`.

## Step 8: Stamps [done, deviated: hex stamp origins snap to an even row/column (`stamp_origin()`, test `HexStampOriginKeepsEvenRow`)]

**Goal:** stamps are placed as a whole, recognized when intact, and erased
or picked as a whole (DESIGN 4.3).

**Deliverables:**
- `tile_autotile`: `place_stamp(...)` (anchor, weighted or given variant,
  0 cells untouched), `find_intact_stamp(...)`; terrain painting treats
  stamp pieces as unknown vertices.
- `tilemap_component`: `place_stamp`, `stamp_at`; `erase` clears an intact
  stamp whole unless a single-piece flag is passed.

**Tests (`test_tile_autotile.cpp`):** `TileAutotile.StampPlacedAtAnchor`;
`TileAutotile.StampZeroCellsKeepExistingTiles`;
`TileAutotile.StampVariantChoiceIsWeighted`;
`TileAutotile.IntactStampIsDetected` (and not after one piece is
overwritten); `TileAutotile.EraseRemovesWholeIntactStamp`;
`TileAutotile.EraseSinglePieceKeepsRest`;
`TileAutotile.TerrainFlowsAroundStamp` (painting next to a stamp leaves
its pieces); `TileAutotile.OneByOneStampIsUniqueTile`.

## Step 9: Rendering on `Index`/`Depth` layers and picking [done, deviated: three reserved cell indices (`kTilemapChunkCell` quad-tree entries, expanded by `expand_tilemap_cells()` into `kTilemapCell`/`kTilemapTileCell`); shared draw/pick helpers live in `src/scene/tilemap_draw`; `sync_tilemap_geometry()` resolves tileset/atlas per layer and re-indexes on load or tileset change; `tilemap_component::use_assets()` for in-process callers; render tests are in `test_tilemap_render.cpp` (`RenderViewportTest.*` names became `TilemapRenderTest.*`, hex split into pointy/flat), `AnimatedTileAdvancesWithClock` is a `tile_frame_image()` unit test; the real-backend screenshot moved to step 17's demo scenes]

**Goal:** tilemaps draw through the deferred geometry pass, culled per
chunk, in grid render order, with animation and oversized tiles, and
clicking a tile selects its tilemap (DESIGN 4.2, 4.4, 6.5).

**Deliverables:**
- `src/scene/layer.hpp`: `mesh_cell_ref::tile_x/tile_y` (`int16_t`,
  default 0) and an "is tile" flag or sentinel; `kTilemapCell = 0xFFFE` in
  `sort_order.hpp`; a tilemap's chunks inserted into the layer quad tree
  (AABBs grown by the tileset's largest overhang), refreshed when chunk
  revisions change.
- `src/imgui/genie_ui_renderer.cpp`: collapse a tilemap's visible chunks
  into one `{object, kTilemapCell}` cell; at that cell append one quad per
  visible non-empty tile in `tile_grid::render_order()`, using the
  tileset atlas's albedo/normal pages, the tilemap's tint and emissive;
  animated tiles from the session clock; oversized anchoring (bottom-left
  orthogonal, bottom-centre iso/hex); unknown ids skipped with one warning
  per map and id; picking walks the same cells and tests the tile's texel
  alpha.

**Tests (`test_genie_ui_renderer_deferred.cpp`, mock renderer):**
`RenderViewportTest.TilemapDrawsOneQuadPerVisibleTile`;
`RenderViewportTest.TilemapCullsOffscreenChunks`;
`RenderViewportTest.TilemapIsOneBatchRun` (single atlas page);
`RenderViewportTest.IsometricTilesDrawBackToFront`;
`RenderViewportTest.HexTilesDrawBackToFront` (both stagger axes);
`RenderViewportTest.AnimatedTileAdvancesWithClock`;
`RenderViewportTest.OversizedTileAnchoredAndNotCulled`;
`RenderViewportTest.UnknownTileIdIsSkipped`;
`RenderViewportTest.TilemapWaitsForTilesetLoad`.
**(`test_transform_gizmo.cpp`):** `GizmoTest.ClickOnTileSelectsTilemap`;
`GizmoTest.ClickOnTransparentTileTexelFallsThrough`.
**(`test_demo_lighting.cpp` pattern):** a small orthogonal test scene
screenshot on `sdl3_gl` and `sdl3_gpu` has non-background pixels in every
painted cell.

## Step 10: Per-tile sorting on `YSort`/`Axis` layers [done, deviated: tests live in `test_tilemap_draw.cpp` (`TilemapDraw.*`); the render check is `TilemapRenderTest.YSortLayerDrawsTilesPerTile` (tile order and one batch run) since a mixed sprite/tile render needs no extra coverage beyond the sort tests]

**Goal:** on sorted layers each visible tile is its own sort entry at its
cell's bottom-centre, so tall tiles and stamp pieces sort against
characters (DESIGN 4.4).

**Deliverables:**
- `src/scene/sort_order.cpp`: entries with tile coordinates use the
  tile's world sort point (plus its `sort_offset` property) and form their
  own sorting group; everything else unchanged; doc comments updated.
- `genie_ui_renderer.cpp`: on `YSort`/`Axis` layers expand tilemap chunks
  into per-tile cells instead of one `kTilemapCell`; picking follows.

**Tests:** `SortOrder.TileEntriesInterleaveWithCharacter` (a character
between two tile rows draws between them);
`SortOrder.TileSortOffsetMovesSortPoint`;
`SortOrder.DepthLayerTilemapIsOneEntry`;
`SortOrder.IsometricTileSortPointIsBottomVertex`;
`RenderViewportTest.StampOnYSortLayerSortsPerPiece`.

## Step 11: Physics — full and ramp collisions [done, deviated: polygons come from a shared pure `tilemap_chunk_collision()` (`src/scene/tilemap_collision`, unit tests `TilemapCollision.*`), also used by step 12; shapes are built in world space on one static body per tilemap and rebuilt per tick (not per sub-step); merging ramps with the `Full` cells beneath was dropped (a ball rolls from a merged ramp onto the floor without catching, `CircleRollsDownRampWithoutStopping`); `physics_manager::set_asset_manager()` lets tilemaps resolve tilesets without a Viewport; extra introspection `debug_tilemap_shape_count()`/`debug_tilemap_chunk_builds()`]

**Goal:** collidable tiles become merged static Box2D shapes, including
continuous ramp runs, rebuilt when tiles or the tileset change
(DESIGN 5.3).

**Deliverables:**
- `src/physics/physics_manager.hpp/.cpp`: one static body per tilemap
  object (id-keyed map); per chunk: `Full` merge (orthogonal greedy
  rectangles, iso row parallelograms, hex one polygon per cell), ramp
  polygons from `ramp_heights`, merging continuous ramp runs and the
  `Full` cells beneath when convex; rebuild a chunk on chunk or tileset
  revision change before stepping; `"collision"`, `"friction"`,
  `"restitution"` honoured; ramps on iso/hex treated as `Full` with one
  warning; body removed with the component/object. Collision events name
  the tilemap object.
- `test_physics_manager.cpp` additions.

**Tests:** `PhysicsManager.TilemapFullCellsMergeIntoRectangles` (shape
count for an L-shaped region); `PhysicsManager.TilemapRampRunMerges`
(a 45° run and a two-tile `[0, 0.5]`/`[0.5, 1]` run each become one
polygon); `PhysicsManager.CircleRollsDownRampWithoutStopping` (a dynamic
circle passes every seam and reaches flat ground within N steps);
`PhysicsManager.BoxRestsOnTileFloor`;
`PhysicsManager.RepaintRebuildsOnlyDirtyChunk`;
`PhysicsManager.TilesetEditRebuildsTilemap`;
`PhysicsManager.TilemapCollisionDisabled`;
`PhysicsManager.TilemapCollisionEventNamesTilemap`;
`PhysicsManager.IsoRampTreatedAsFull`.

## Step 12: Navigation bake [done, deviated: `nav_manager::set_asset_manager()` (as physics) so a bake resolves tilesets itself; tile chunks also feed the auto-derived bake bounds]

**Goal:** `nav_manager::bake()` blocks cells under non-`None` tile shapes
and applies `nav_cost` (DESIGN 5.3).

**Deliverables:**
- `src/navigation/nav_manager.cpp`: rasterize each tilemap's collidable
  tile polygons (any orientation) as static blockers and multiply covered
  cells' costs by `nav_cost`, as `NavTerrainComponent` does.

**Tests (`test_nav_manager.cpp`):** `NavManager.BakeBlocksFullTiles`;
`NavManager.BakeBlocksRampTiles`; `NavManager.BakeAppliesTileNavCost`;
`NavManager.BakeHandlesIsometricTilemap`;
`NavManager.PathAvoidsTileWall`.

## Step 13: Scene-view tile tool [done, deviated: the tool lives in `genie_ui_renderer.cpp` beside the gizmo (it shares the Viewport's `gizmo_drag_state` userdata); `tile_brush` is a struct `{kind, id, variant}`; Shift on a terrain brush paints weighted full tiles without transitions; the ghost preview draws translucent tile images, erase previews as red outlines; tests in `test_tile_tool.cpp` plus `ShiftErasesSinglePiece` and `FillPaintsConnectedRegion`; also fixed: a terrain tile without explicit `corners` in a file is a full tile (`TilesetAssetTest.TerrainTileWithoutCornersIsFullTile`)]

**Goal:** with a tile tool active, the Scene view paints terrain, stamps
or exact tiles with brush, rectangle, fill, eraser and picker, with a
preview and grid overlay, one undo step per stroke (DESIGN 4.5, 5.4, 6.1).

**Deliverables:**
- `src/editor/editor_manager.hpp/.cpp`: `tile_tool` enum and
  `set_tile_tool`/`set_tile_brush`/`set_tile_brush_size`/
  `set_show_tile_grid` plus getters, exclusive with the transform tool.
- `genie_ui_renderer.cpp`: tile tool input (per-frame live painting via
  the step 7/8 functions, `tile_grid::line` interpolation, stamp
  non-overlap while dragging, rectangle on release, fill, eraser with
  Shift single piece, picker and Alt-click, Shift exact/auto toggle,
  `[`/`]` variant cycling); commit one `call_method_command(set_tiles)`
  with the stroke's net diff on release; no painting on locked layers or
  without a selected tilemap; ghost preview, tile grid overlay and
  unresolved markers in each orientation; keys B/R/G/E/I.
- `src/imgui/tests/test_tile_tool.cpp`.

**Tests:** `TileToolTest.BrushStrokeIsOneUndoStep`;
`TileToolTest.UndoRedoRestoreExactIds`;
`TileToolTest.FastStrokeLeavesNoGaps`;
`TileToolTest.RectanglePaintsOnRelease`;
`TileToolTest.StampDragDoesNotOverlap`;
`TileToolTest.EraserRemovesWholeStamp`;
`TileToolTest.PickerSelectsGroupOrStamp`;
`TileToolTest.LockedLayerIsNotPainted`;
`TileToolTest.TileToolSuppressesSelectionClick`;
`TileToolTest.TransformToolClearsTileTool`;
`TileToolTest.HexBrushPaintsHexRadius`.

## Step 14: Tiles panel [done, deviated: brush buttons use the atlas toolchain's thumbnails as untinted Button icons; "Edit Tileset" publishes `on_editor_edit_tileset` (handled by step 15); new Material icons `tileset`, `tilemap`, `tile_brush`/`rect`/`fill`/`erase`/`pick`; extra test `ToolButtonsAndSize`; the automation screenshot moved to step 17, once the demo tilesets exist]

**Goal:** a docked Tiles panel selects tools, brush size, terrain groups,
stamps (with variants) and exact tiles for the selected tilemap
(DESIGN 6.2).

**Deliverables:**
- `src/editor/tile_palette_window.hpp/.cpp` (`"TilePaletteWindow"`),
  following 09 §3's stamping, automation and unsubscribe rules: target and
  tileset row with "Edit Tileset", tool buttons, brush size, Terrains /
  Stamps (composed thumbnails, size, variant picker) / Tiles (filterable)
  sections; refreshes on selection change and tileset `"revision"`.
- `src/editor/editor_shell.cpp`: docked as a tab beside the Inspector,
  focused when a tilemap is selected with a tile tool; dock layout version
  bumped; main toolbar "Tiles" toggle; View ▸ Tile Grid; Window menu item.
- `src/editor/tests/test_tile_palette_window.cpp`.

**Tests:** `TilePaletteWindow.ListsGroupsByKind`;
`TilePaletteWindow.ClickSelectsTerrainBrush`;
`TilePaletteWindow.ClickSelectsStampAndVariant`;
`TilePaletteWindow.ExactModeListsTilesFilteredByGroup`;
`TilePaletteWindow.RefreshesOnTilesetRevision`;
`TilePaletteWindow.EmptyWithoutTilemapSelection`;
`EditorShell.TilesPanelDocksBesideInspector`.
Verify with the automation module: screenshot of the panel and a painted
map (`docs/automation.md` workflow).

## Step 15: Tileset panel, `edit_tileset_command`, save and create [done, deviated: like material edits, every `edit_tileset_command` redo/undo writes the `.tileset` file (and its source copy), so there is no separate Save button, unsaved marker or save-with-scene; tilesets are created from the panel's "New tileset" section (path, atlas, grid, tile size) rather than a Create-menu dialog; images are added and assigned to transition slots by picking them in a combo instead of drag-and-drop; Create > 2D > Tilemap makes an empty tilemap (assign the tileset by dropping a `.tileset` on its slot); the panel docks in the bottom tab area beside Assets; tests in `test_tileset_editor_window.cpp` (`TilesetEditorTest.*`, which also covers `edit_tileset_command`) and `ObjectTemplatesParse.BuiltInSetHasATilemap`]

**Goal:** tilesets are created and edited in the editor with undo, and
saved explicitly or with the scene (DESIGN 6.3).

**Deliverables:**
- `src/editor/editor_command.hpp/.cpp`: `edit_tileset_command` (definition
  before/after, addressed by `(class, path)`, re-resolved in redo/undo).
- `src/editor/tileset_editor_window.hpp/.cpp` (`"TilesetEditorWindow"`):
  Terrains, Transitions (template per cell shape: 16 squares/diamonds, 64
  hexagons grouped by B count; drop to add; "Fill from names…"; missing
  slots highlighted), Stamps (from slices, hand-built grid, anchor,
  variants, per-piece properties), Properties (schema editor, property
  grid with inherited values, collision shape preview) tabs; every edit
  through `edit_tileset_command`; Save button; unsaved marker in the
  status bar.
- `editor_shell.cpp`: File ▸ Save Scene also saves modified tilesets;
  Create ▸ Tileset… (atlas, orientation and grid parameters, path) and
  Create ▸ Tilemap; Assets panel: `.tileset` thumbnail/icon, double-click
  opens the panel, context menu "Create Tileset"; Inspector accepts a
  `.tileset` drop on `"tileset"`.
- `src/editor/tests/test_tileset_editor_window.cpp`,
  `test_editor_manager.cpp` additions.

**Tests:** `EditTilesetCommand.UndoRestoresDefinition`;
`EditTilesetCommand.RedoReappliesAndBumpsRevision`;
`TilesetEditorWindow.DropImageAddsFullTile`;
`TilesetEditorWindow.DropOnTransitionSlotSetsCorners`;
`TilesetEditorWindow.TransitionTemplateMatchesGrid` (16 or 64 slots);
`TilesetEditorWindow.StampFromSlicesCreatesGroup`;
`TilesetEditorWindow.PropertyEditIsUndoable`;
`TilesetEditorWindow.SaveWritesFile`;
`EditorShell.SaveSceneSavesModifiedTilesets`;
`EditorShell.CreateTilesetWritesEmptyTileset`;
`ObjectTemplates.CreateTilemapAddsComponent`.

## Step 16: Scripts and MCP [done, deviated: tilemap methods got `ScriptArgs` for positional script calls; `paint_tiles` lives in `src/mcp/tools_tilemap.cpp` and also takes `tile`, `erase` and stamp groups; the sample game script moves to step 17's demo scene]

**Goal:** game scripts and MCP agents paint and query tilemaps through the
same methods (DESIGN 5.5).

**Deliverables:**
- `src/scripting`: no bridge code; confirm `obj.tilemap` exposure and
  argument conversion of flat cell arrays; a sample script in
  `projects/demo/assets/scripts/`.
- `src/mcp/tools_tilemap.cpp` (or the existing tools file): `paint_tiles
  {object, group | tile, rect | cells}` as one undoable command; tool list
  and `docs/mcp.md` updated.

**Tests:** `ScriptManager.ScriptPaintsTilemap` (`paint_group`,
`place_stamp`, `get_tile`, `tile_property`, `world_to_cell` from Python);
`Mcp.PaintTilesIsOneUndoStep`; `Mcp.PaintTilesRejectsUnknownGroup`.

## Step 17: Demo content [done, deviated: `tools/demo_content/tilesets.py` writes the `.tileset` files (transition names follow the `fill_transitions_from_pattern` convention) and `sprites/tiles.py` a new `tiles` atlas (house, props, ramps, iso and hex sets); the terrain groups stay on the existing `terrain` atlas while the house and props are a separate `village.tileset` on the `tiles` atlas; the hub gets one "Tilemaps" entry and Tab cycles the four scenes (`scripts/demos/tile_tour.py`); "no unresolved cells" and "stamps intact" are checked when `genie_scene.py` builds a scene (it raises), tileset files by `DemoContentTilesets.*`; the hex scene has an automated screenshot test (`HexTilemapSceneDrawsAtItsObjectWithLakes`), the other scenes and the ball rolling down both ramps were checked by inspecting screenshots on both backends; the panel screenshot is a plain editor screenshot. Also fixed: a tilemap loaded from a scene file drew at the origin because its `component_owner` is not serialized; `layer::insert_object_cells()` now binds it (`tilemap_component::bind_owner()`, `TilemapDraw.LayerBindsOwnerOfDeserializedTilemap`)]

**Goal:** the demo project shows tilemaps on all three grids, with
transitions, a sliced house stamp and ramps.

**Deliverables:**
- `tools/demo_content/sprites/`: generate (original art, existing palette
  and pixelkit) a 128 × 128 house and a ramp set (45° and two-tile gentle
  slopes, color + normal) into a sliced atlas source, and small isometric
  and hex terrain sets with corner transitions for two groups; `.meta`
  files with `"slices"`.
- `projects/demo/assets/tilesets/`: `terrain.tileset` (grass, dirt, sand,
  water (animated), transitions via `fill_transitions_from_pattern`,
  unique stamps for props, the house stamp), `ramps.tileset`,
  `iso.tileset`, `hex.tileset`.
- Demo scenes `tilemap.scene` (orthogonal ground + decoration layer with
  houses on the characters' `YSort` layer), `tilemap_platformer.scene`
  (ramps with a rolling physics ball), `tilemap_iso.scene`,
  `tilemap_hex.scene`; hub scene links.
- `tests/demo_content/` and `tests/demo_scenes/` additions.

**Tests:** demo content validation (every tileset loads, every referenced
image exists, no unresolved cells in the demo scenes, house stamps intact);
screenshots of the four scenes on `sdl3_gl` and `sdl3_gpu`
(`tests/test_demo_lighting.cpp` pattern), inspected for continuous
borders, an intact house, correct iso/hex overlap; the platformer ball
reaches the bottom of the ramp.

## Step 18: Documentation and wrap-up [done, deviated: the `wasm` preset was not built (no Emscripten SDK in the implementation environment); spec 21's dock diagram was also brought in line with the code (Game tab, split ratios); `build_all.py` lists the tilemap scenes]

**Goal:** every affected document describes the implemented behavior.

**Deliverables:**
- `docs/tilemaps.md`: creating a tileset, slicing art, terrains and
  transitions (naming pattern), stamps, properties and collisions, the
  tile tools and shortcuts, scripting; a row in README's "Further
  Documentation" table and a short README paragraph.
- `spec/13_asset_toolchains/DESIGN.md` (`"slices"`, manifest `"slice"`),
  `spec/03_assets/DESIGN.md` (`tileset_asset`, atlas slices),
  `spec/04_scene_graph/DESIGN.md` (`tilemap_component`),
  `spec/27_sprite_sorting/DESIGN.md` section 7.1 (tile cells),
  `spec/11_physics/DESIGN.md` (tilemap bodies, ramps),
  `spec/17_navigation/DESIGN.md` (tile blockers and costs),
  `spec/09_editor/DESIGN.md` and `spec/21_editor_ux/DESIGN.md` (tile tool,
  panels, menus, layout version), `spec/26_genie_app_and_demos/DESIGN.md`
  (tilemaps no longer out of scope; new scenes), `docs/demo_content.md`;
  this project's `DESIGN.md` updated for any deviation and its
  `spec/INDEX.md` row set to its final status.

**Tests:** none beyond the full suite and `wasm` preset build.

## Completion Criteria

Status: all met on the native build (full suite passing, both SDL3
backends screenshotted) except the `wasm` preset build and the tilemap
scene in the browser, which are still to be verified.

- All new and existing tests pass on the native build; the `wasm` preset
  builds and the tilemap demo scene renders there.
- Scenes, atlases and layers that use no tilemap feature are unchanged in
  output, order and picking.
- In the editor, a user can create a tileset from an atlas, define
  terrains, fill transitions from a naming pattern, add a sliced house as
  a stamp, mark tiles collidable or as ramps, and paint a map with brush,
  rectangle, fill, eraser and picker, every action undoable.
- Painting a terrain group next to another produces continuous borders
  (with intermediate groups where needed) on orthogonal, isometric and hex
  maps; houses are always placed and erased whole.
- Physics bodies follow tile collision, including continuous ramps a
  dynamic body rolls down without catching; the nav bake respects tile
  collision and `nav_cost`.
- Scripts and MCP paint and query tilemaps with the same results as the
  editor.
- Tilemaps render identically on `sdl3_gpu` and `sdl3_gl`.

## Later change: generated tilesets

**Goal:** tilesets are baked from a `.meta` and image names (DESIGN 5.6);
the Tileset panel is removed. Supersedes the steps above that build it.

**Deliverables:** `tileset_toolchain`; demo `.meta` files replacing the
`.tileset` sources and `tools/demo_content/tilesets.py`; demo scenes remapped
to the hashed tile ids; panel and `edit_tileset_command` deleted.

**Tests:** `TilesetToolchainTest.*`, `DemoContentTilesets.*`. [done]
