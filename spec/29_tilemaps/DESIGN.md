# 29_tilemaps — tilesets, tilemaps and the tile painting editor

Builds on [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md)
(client/server, every capability a bison field or method, vector fields,
one render path). Reference for the feature set: the
[Tiled](https://www.mapeditor.org/) map editor (tilesets, tile layers,
terrain/Wang sets, custom properties, brush/fill/eraser/picker tools).

## 1. Purpose / Scope

Tile-based level building in genie's editor:

1. **`tileset_asset`** (`"TilesetAsset"`, `.tileset` JSON): the tiles of one
   texture atlas grouped into named **groups** (forest, beach, field, ...),
   each tile with editable **properties** (collision, navigation cost,
   custom ones), plus the **transition tiles** between groups.
2. **`tilemap_component`** (`"TilemapComponent"`): a grid of tile ids on an
   object, drawn by the deferred geometry pass, feeding physics and
   navigation from tile properties.
3. **Editor tooling**: a tile tool in the Scene view (brush, rectangle,
   bucket fill, eraser, picker) that paints *groups* — choosing a random
   member tile and resolving transitions automatically — or exact tiles; a
   **Tiles** palette panel; a **Tileset** editor panel for groups,
   transitions and properties.

Not in scope (section 11 lists follow-ups): isometric/hexagonal grids,
flipped/rotated tiles (normal maps would need flipping too; spec 26 has no
mirrored sprites), edge-based and mixed Wang sets, multi-cell stamps,
per-cell instance properties, Tiled `.tmx`/`.tsx` import/export, a
grid-slicing atlas toolchain, custom material shaders on tilemaps.

### 1.1 Files owned or changed

| Path | Change |
|---|---|
| `src/assets/tileset_asset.{hpp,cpp}` | New asset class, `.tileset` parse/serialize, lookup indices. |
| `src/scene/tilemap_component.{hpp,cpp}` | New component: chunked tile storage, cell/world mapping, bison methods. |
| `src/scene/tile_autotile.{hpp,cpp}` | Pure C++ group painting and transition resolution (section 4.3); no renderer/editor dependency, unit-testable. |
| `src/scene/layer.hpp`, `src/scene/sort_order.{hpp,cpp}` | `mesh_cell_ref` tile coordinates, `kTilemapCell`, per-tile sort points (section 4.4). |
| `src/imgui/genie_ui_renderer.cpp` | Tilemap cells in the draw list and picking; tile tool input, brush preview and grid overlay. |
| `src/physics/physics_manager.{hpp,cpp}` | Static collision bodies from collidable tiles. |
| `src/navigation/nav_manager.cpp` | Bake reads tile collision and `nav_cost`. |
| `src/editor/` | `tile_palette_window`, `tileset_editor_window`, `edit_tileset_command`, `editor_manager` tile tool state, EditorShell wiring, Create menu and Assets entries. |
| `src/server/genie_registry.cpp` | Registration. |
| `src/scripting/` | Script exposure via `Scriptable` (no new bridge code). |
| `projects/demo/assets/tilesets/terrain.tileset`, a `tilemap` demo scene | Demo content built from the existing `terrain` atlas. |
| `docs/tilemaps.md` | User guide (README "Further Documentation" row). |

## 2. Design Goals

1. **Painting by group, not by tile.** The common action is "paint forest
   here"; the editor picks a weighted-random member tile and chooses the
   transition tiles that keep borders continuous. Exact-tile painting stays
   available for details and unique tiles.
2. **One source of truth per cell.** A cell stores only a tile id. Group
   and corner information is looked up in the tileset, so maps never carry
   stale derived data and a tileset fix updates every map.
3. **Tilemaps are cheap at scene scale.** Tiles are not objects: no
   Hierarchy rows, no per-tile RMI objects, chunked culling, one batch run
   per tileset atlas page in the common case.
4. **Properties drive gameplay.** `collision` and `nav_cost` feed physics
   and navigation directly; custom properties are readable from scripts.
5. **Every edit is undoable and every capability is a bison method**, so
   the editor, MCP, scripts and the C ABI share one API.
6. **Reuse the existing pipelines**: atlases (spec 13/03) for images and
   animation frames, the single deferred pass (spec 28), `sort_cells()`
   (spec 27), existing editor commands (spec 09).

## 3. Key Abstractions

### 3.1 `tileset_asset`

An `asset` subclass (spec/03_assets/DESIGN.md pattern), registered
`"TilesetAsset"`, loaded with `asset_manager.load(path, "TilesetAsset")`.
Its definition is ordinary bison fields so the Inspector, MCP and
serialization see it; lookup tables built from them are C++ members.

| Field | Type | Meaning |
|---|---|---|
| `"atlas"` | `string` | Sandbox-relative `.atlas` path; every tile image comes from it. |
| `"tile_size"` | `vec2` (`vector<float>`) | Tile size in atlas pixels (default `[32, 32]`). |
| `"next_tile_id"` | `int32` | Next id to assign; ids are never reused. |
| `"groups"` | `dynamic_ptr` array | Group records (below), in palette order. |
| `"tiles"` | `dynamic_ptr` array | Tile records (below). |
| `"properties"` | `dynamic_ptr` array | Property schema (section 3.3). |
| `"revision"` | `int32`, read-only | Bumped on every definition change. |

**Group** (`"TileGroup"` record): `"id"` (`int32`, stable, > 0),
`"name"`, `"kind"` (`key_t`: `Terrain` or `Unique`), `"color"` (`color4`,
the editor overlay/palette colour), `"properties"` (values, section 3.3).

- `Terrain` groups take part in transitions. Their **full tiles** (all
  four corners the group) are the random pool.
- `Unique` groups are single objects (a well, a sign, a single rock) or
  hand-placed variants. They never take part in transitions: painting
  one writes a member tile and leaves neighbours alone. A one-tile `Unique`
  group is the "single tile group" case; several tiles in a `Unique` group
  are random variants of the same object.

**Tile** (`"Tile"` record):

| Field | Type | Meaning |
|---|---|---|
| `"id"` | `int32` (> 0) | Stable id stored in maps. |
| `"image"` | `string` | Atlas image name. |
| `"animation"` | `string` | Optional atlas animation name (`"<base>_<anim>"`, spec 14); frames replace `"image"` while drawing. |
| `"frame_rate"` | `float` | Animation frames per second (default 8). |
| `"group"` | `int32` | Owning group id for a full/unique tile; 0 for a transition tile. |
| `"corners"` | `vector<int32>` [TL, TR, BR, BL] | Group id at each corner. Full tile: four times its group. Transition tile: two or more distinct terrain groups. Unique tile: empty. |
| `"weight"` | `float` | Relative probability among the tiles that match the same corners (default 1; 0 = never chosen randomly, exact painting only). |
| `"properties"` | `dynamic_ptr` | Per-tile overrides (section 3.3). |

Invariants:

- Tile and group ids are unique and stable for the asset's lifetime; deleting
  a tile does not renumber others. A map referencing a deleted id draws
  nothing at that cell and logs one warning per map and id.
- A tile is a full tile of exactly one group, or a transition tile, or a
  unique tile; the same atlas image may back several tile records (for
  example a sand tile that is also the "all sand" slot of a transition).
- All of a tileset's images are on one atlas, so a tilemap is normally
  one batch run per atlas page (spec 07 "Draw-call batching").

C++ lookup (rebuilt when `"revision"` changes, under the asset's lock):
`tile(id)`, `group(id)`, `candidates(corners)` (weighted list of tile ids
whose corners equal a [TL, TR, BR, BL] tuple), `has_transition(a, b)` and
`transition_path(a, b)` (section 4.3), `property(tile_id, name)` with
inheritance resolved.

Bison methods (the editing API, all bump `"revision"`):
`add_group(name, kind) -> id`, `remove_group(id)`, `set_group(id, fields)`,
`add_tile(image, group, corners) -> id`, `remove_tile(id)`,
`set_tile(id, fields)`, `set_property_schema(list)`,
`set_property(target, name, value)` (target: tile or group id, tagged),
`fill_transitions_from_pattern(a, b, pattern)` (section 6.4),
`save(path)` (writes the `.tileset` JSON through the sandbox, as
`prefab_manager` writes `.prefab` files), plus read-only queries
`find_candidates(corners)`, `tile_property(id, name)`.

### 3.2 `tilemap_component`

A data-only component (spec/04_scene_graph/DESIGN.md pattern) on an object.
One component is one tile layer; several tile layers are several objects
(usually children of one "Tilemap" object), so each sits in the genie layer
whose sort mode suits it (section 4.4) and has its own collision settings.

| Field | Type | Meaning |
|---|---|---|
| `"tileset"` | `string` | Tileset lookup path (a name, never a `dynamic_ptr`; spec 04 "Referencing assets"). |
| `"cell_size"` | `vec2` | World size of one cell (default `[32, 32]`, the demo's 1 px = 1 unit). |
| `"chunks"` | `dynamic_ptr` | Sparse map: key `"<cx>,<cy>"` → `vector<int32>` of 16 × 16 tile ids, row-major, 0 = empty. |
| `"color"` | `color4` | Tint (default white). |
| `"emissive"` | `float` | As `material_asset::"emissive"` (default 0). |
| `"collision"` | `bool` | Build physics bodies from collidable tiles (default `true`). |
| `"friction"`, `"restitution"` | `float` | Box2D material of those bodies (Box2D defaults). |
| `"seed"` | `int32` | Random seed for group painting (section 4.3). |

Cell `(0, 0)` covers local `[0, cell_size)`; +y is down (spec 07
conventions). The owning object's world transform places, rotates and
scales the grid. The map is unbounded (sparse chunks) within the
`int16` cell range ±32767. Empty chunks are erased.

Invariants:

- `"chunks"` is the only serialized tile state. Derived state (per-chunk
  revision counters, chunk AABBs, the resolved tileset pointer) is C++
  members, never fields (01 "Fields for persisted state").
- All writes go through `set_tiles()`, which bumps the changed chunks'
  revisions and marks the object's quad-tree cells dirty. A raw write to
  `"chunks"` (deserialization, prefab revert) is followed by
  `invalidate()`; loading rebuilds lazily as layers already do.
- Holds no physics or GPU handles (spec 11's "zero live engine state").

Bison methods (`Scriptable`; object/array params through
`ref_param.hpp`'s helpers):

| Method | Result |
|---|---|
| `get_tile(x, y) -> int32` | Tile id or 0. |
| `set_tiles(cells, ids)` | Write exact ids; `cells` is a flat `[x0, y0, x1, y1, ...]` `vector<int32>`. Returns the previous ids (the undo payload). |
| `paint_group(cells, group_id) -> cells, ids` | Auto-tiling paint (section 4.3) applied to the map; returns every cell it changed and the new ids. |
| `erase(cells)` | `paint_group` with group 0 semantics: clears the cells and re-resolves their neighbours' transitions. |
| `fill(x, y, group_id)` | Bucket fill (section 6.1). |
| `world_to_cell(x, y) -> [x, y]`, `cell_to_world(x, y) -> [x, y]` | Through the object's world transform; cell centre. |
| `tile_property(x, y, name)` | Resolved property of the cell's tile; null when empty. |
| `bounds() -> [x0, y0, x1, y1]` | Used-cell bounds. |
| `invalidate()` | Rebuild derived state after a raw field write. |

### 3.3 Properties

The tileset's `"properties"` schema is a list of `{name, type, default}`
(`type`: `bool`, `int`, `float`, `string`, `key`). Two names are built in
and always present:

| Name | Type | Default | Used by |
|---|---|---|---|
| `collision` | `key` | `None` | `None`, `Full` (whole cell), `Rect` (with `collision_rect`). |
| `collision_rect` | `vector<float>` | `[0, 0, 1, 1]` | Normalized x, y, w, h within the cell for `Rect`. |
| `nav_cost` | `float` | `1` | Navigation cost multiplier (spec 17). |

The user adds custom names (`damage`, `footstep_sound`, `slippery`, ...)
in the Tileset panel. A value resolves **tile → its group → schema
default**; a transition tile has no group, so it inherits per corner
majority (ties: the corner group with the higher palette index) — so a
water↔grass edge tile is collidable when most of its corners are water,
unless the tile overrides it. Values are stored as typed fields on the
tile's or group's `"properties"` object; the schema's type is enforced by
`set_property()`.

## 4. Data Flow / Architecture

### 4.1 Load

`scene_manager` loads a scene; the first frame that touches a
`tilemap_component` resolves `"tileset"` with `asset_manager.load()`
(lazy, like `material_component`), which in turn loads the atlas. Until
both are `loaded` the tilemap draws nothing and builds no bodies.

### 4.2 Per frame

```
update_session()
  input, scripts, coroutines, animation, particles, video
  physics_manager.tick(scene)    rebuild dirty tile collision chunks, then step
  nav_manager.tick(scene)        (tile data is baked, not live; section 5.3)
render_viewport_deferred()
  per layer: quad-tree query -> tile chunk cells
             expand to kTilemapCell / per-tile cells (4.4)
             sort_cells()
             draw list: one quad per visible non-empty tile
  editor overlays: tile grid, brush preview, unresolved-transition markers
```

Each 16 × 16 chunk is one quad-tree entry (`mesh_cell_ref` with the chunk
index), its AABB grown by the tileset's largest image overhang (section
6.5). The renderer culls tiles within a visible chunk against the view
rect. An animated tile picks its frame from the session clock
(`frame = floor(t * frame_rate) mod n`), so every copy animates in step and
no per-cell state exists.

### 4.3 Group painting and transitions (`tile_autotile`)

The model is Tiled's **corner Wang set**: every map vertex (tile corner)
carries a group, and a cell's tile is the one whose `"corners"` match its
four vertices. The demo's `edge-<a>-<b>-NN` tiles already follow it
(`tools/demo_content/sprites/terrain.py`: bit TL = 1, TR = 2, BR = 4,
BL = 8 marks the corners of group *b*; 14 transitions plus the two full
tiles cover a pair).

Vertices are not stored (goal 2). `paint_group(cells, g)`:

1. **Read** the vertex groups around the affected area from the current
   tiles' `"corners"` (a cell with a unique tile or no tile contributes
   "unknown" corners).
2. **Set** every vertex of every painted cell to `g`.
3. **Propagate.** Two vertices of one cell are *compatible* when their
   groups are equal or the tileset has at least one tile containing both
   (`has_transition`). Breadth-first from the painted vertices, a
   neighbouring vertex incompatible with an already-fixed one is set to the
   next group on the shortest path from the fixed group to its own
   (`transition_path`, BFS over the group transition graph). Painting
   forest next to beach with only forest↔field and field↔beach tiles
   inserts a ring of field. Propagation stops after 8 rings; vertices
   left incompatible are reported.
4. **Resolve** every cell touching a changed vertex: `candidates(corners)`;
   choose by weight with a hash of `(x, y, seed)`, so repainting a cell
   gives the same tile and dragging over it does not flicker. No exact
   candidate: take the tile with the fewest mismatching corners (ties by
   weight) and mark the cell **unresolved** (an editor overlay, a
   `tile_autotile` result flag; nothing stored).
5. Return the changed cells and ids; the caller writes them with
   `set_tiles()`.

`Unique` groups skip steps 1-3: each painted cell gets a weighted random
member, neighbours are untouched, and the cell's vertices read as unknown
to later terrain painting (terrain flows around the object without
replacing it unless painted over directly). Erase is painting "no group":
cleared cells' vertices become unknown and neighbours are resolved with
unknown corners matching anything.

This runs in C++ on the server: the editor calls it in-process, scripts
and MCP through `paint_group`, so runtime level generation gets the same
auto-tiling.

### 4.4 Draw order

`mesh_cell_ref` gains `int16_t tile_x, tile_y` and a second reserved index
`kTilemapCell = 0xFFFE` (beside `kEmitterCell`):

- **`Index`/`Depth` layers**: the visible chunks of a tilemap collapse into
  one `{object, kTilemapCell}` entry, sorted like any object (its pose
  depth or hierarchy index); at that entry the renderer draws all visible
  tiles row by row. Ground layers live here.
- **`YSort`/`Axis` layers**: each visible non-empty tile is its own entry
  `{object, cell index, tile_x, tile_y}` whose sort point is the cell's
  bottom-centre in world space (plus the tile's optional `sort_offset`
  property) and which forms its own sorting group. Tall tiles (tree
  trunks, walls) on the characters' layer then sort per tile against
  characters, as in Godot's y-sorted tile layers.

`sort_cells()` reads the per-tile sort point when `tile_x/tile_y` are set;
everything else in spec 27's ordering is unchanged. Picking follows the
same order; a hit on a tile selects the tilemap object.

### 4.5 Editing

```
tile tool drag (Scene view)
  per frame: cells under the brush -> tilemap.paint_group() in-process
             (live, like the gizmo's direct pose writes, spec 09 §5)
  mouse up:  editor_manager.execute(call_method_command{
               redo: set_tiles(cells, new_ids), undo: set_tiles(cells, old_ids)})
```

One stroke is one undo step; the command records the stroke's net diff
(first old id, last new id per cell), so redo is exact regardless of
randomness. Tileset edits go through `edit_tileset_command` (section 6.3).

## 5. Public API Contract

### 5.1 Classes

| Class | Namespace / parent | Notes |
|---|---|---|
| `TilesetAsset` | `genie` / `Asset` | Section 3.1. `EditorIcon`, `Category "Assets"`. |
| `TileGroup`, `Tile`, `TileProperty` | `genie` / plain records | Section 3.1, 3.3. |
| `TilemapComponent` | `genie` / `Component` | Section 3.2. `ScriptAlias "tilemap"`, `EditorIcon`, `Category "Rendering"`. |

`"chunks"` is `Hidden` in the Inspector (spec 09 §4: bespoke editing via
the tile tool); `"tileset"` accepts an Assets-panel drop of a `.tileset`.

### 5.2 `.tileset` file

```json
{
  "format": 1,
  "atlas": "textures/terrain.atlas",
  "tile_size": [32, 32],
  "properties": [{"name": "footstep", "type": "string", "default": "grass"}],
  "groups": [
    {"id": 1, "name": "grass", "kind": "Terrain", "color": [0.3, 0.7, 0.3, 1]},
    {"id": 2, "name": "water", "kind": "Terrain", "color": [0.2, 0.4, 0.9, 1],
     "properties": {"collision": "Full", "footstep": "splash"}},
    {"id": 3, "name": "well", "kind": "Unique", "color": [0.6, 0.6, 0.6, 1],
     "properties": {"collision": "Full"}}
  ],
  "tiles": [
    {"id": 1, "image": "tile-grass", "group": 1, "corners": [1, 1, 1, 1]},
    {"id": 2, "image": "tile-grass-1", "group": 1, "corners": [1, 1, 1, 1], "weight": 0.3},
    {"id": 3, "image": "tile-water", "animation": "tile-water_flow", "group": 2, "corners": [2, 2, 2, 2]},
    {"id": 4, "image": "edge-grass-water-01", "corners": [2, 1, 1, 1]}
  ],
  "next_tile_id": 5
}
```

Unknown keys are ignored; a `"format"` newer than supported fails the load
(`state = failed`, logged). Every key but `"atlas"` is optional.

### 5.3 Physics and navigation

- `physics_manager` keeps one static Box2D body per tilemap object (owned in
  its id-keyed map, like rigidbodies). Per chunk it merges `Full` cells into
  rectangles (greedy row-then-column merge) and adds `Rect` cells as their
  own boxes; a chunk whose revision, or the tileset's revision, changed
  since its last build has its shapes destroyed and rebuilt before the
  step. Collision events (spec 11) name the tilemap object; a script
  finds the tile with `world_to_cell()`.
- `nav_manager::bake()` treats `Full`/`Rect` tile areas as static blockers
  and multiplies cell costs by `nav_cost`, rasterized like
  `NavTerrainComponent`. Tile data is baked, not live, as for terrain
  components: repainting at runtime needs a re-bake.

### 5.4 Editor manager additions

`set_tile_tool(tool)` (`none`, `brush`, `rect`, `fill`, `erase`, `pick`),
`set_tile_brush(group_id | tile_id, exact)`, `set_tile_brush_size(n)`
(1-9, square), `set_show_tile_grid(bool)` and their getters — transient,
not undo-tracked, like `set_tool()`/`set_show_grid()`. Selecting a tile
tool clears the transform tool and vice versa.

### 5.5 MCP and scripts

No new transport: scripts reach the methods by `Scriptable` reflection
(`obj.tilemap.paint_group([x, y], forest)`), MCP through its generic
method-call tool. One MCP tool, `paint_tiles {object, group, rect | cells}`,
wraps `paint_group` + `set_tiles` in an undoable command, as spec 22 does
for other edits.

## 6. Editor

### 6.1 Tile tool in the Scene view

Active when a tile tool is selected and the selected object has a
`TilemapComponent` on an unlocked layer; otherwise clicks behave as
before. While active, clicks paint instead of selecting.

| Tool | Key | Behavior |
|---|---|---|
| Brush | B | Paints the active group (auto-tiling) or exact tile under an N × N square brush, continuously while dragging; cells are interpolated between mouse positions so fast strokes leave no gaps. |
| Rectangle | R | Drag a rectangle, paint it on release. |
| Bucket fill | G | Fills the 4-connected region whose cells have the same group (or same exact tile in exact mode), bounded by the used-cell bounds grown by one chunk. |
| Eraser | E | Clears cells; with auto-tiling, neighbours re-resolve. |
| Picker | I, or Alt-click in any tile tool | Sets the brush to the group (or, in exact mode, the tile) under the cursor. |

Shift held while painting toggles exact/auto mode for that stroke. A
ghost preview of the resolved tiles follows the cursor before clicking.
The tile grid overlay (toggle, default on with a tile tool) and red
corner marks on unresolved cells are drawn like the existing grid overlay
(spec 09 §5). The main toolbar gains a "Tiles" toggle button; the View
menu gains Tile Grid.

### 6.2 Tiles panel (`tile_palette_window`, `"TilePaletteWindow"`)

Docked as a tab beside the Inspector and focused when a tilemap object is
selected with a tile tool. It shows:

- the target tilemap (selected object) and its tileset, with an
  "Edit Tileset" button;
- the tool buttons and brush size;
- **Groups** (default view): one large thumbnail per group (its first full
  tile, or first tile for `Unique`), name and colour; clicking selects the
  group as the brush. Terrain and Unique groups are listed in separate
  sections;
- **Tiles** (exact mode): every tile of the tileset as a thumbnail grid,
  filterable by group; clicking selects the exact tile.

Thumbnails reuse the Asset window's atlas sub-image rendering (spec 09
§6 "Texture atlas tile expansion").

### 6.3 Tileset panel (`tileset_editor_window`, `"TilesetEditorWindow"`)

Opened by double-clicking a `.tileset` in Assets or from the Tiles panel.
Three tabs:

- **Groups**: add/rename/remove/reorder groups, kind, colour; drag atlas
  images (from an atlas image list of the tileset's atlas, or the Assets
  panel) into a group to add them as full/unique tiles; per-tile weight
  and animation.
- **Transitions**: pick a group pair (A, B); a fixed 4 × 4 template shows
  the 16 corner patterns, each slot listing its tiles (several tiles per
  slot are random variants). Drag an atlas image onto a slot to add a
  transition tile with those corners; "Fill from names…" calls
  `fill_transitions_from_pattern()` (section 6.4). Missing slots are
  highlighted.
- **Properties**: the schema (add/remove/rename custom properties, type,
  default) and, for the selected group or tile, a property grid (an
  `ObjectInspector` over its `"properties"`) showing inherited values
  greyed out.

Each edit is one `edit_tileset_command` holding the tileset's definition
before and after (a deep clone of its fields; tilesets are small) and
addressed by `(class, path)` like `set_asset_field_command`, so undo/redo
restore it and bump `"revision"`. Edits change the loaded asset; the
panel's Save, and File ▸ Save Scene for every modified tileset, write the
file (`tileset_asset::save`). Unsaved tilesets mark the status bar.

Creating a tileset: Create ▸ Tileset… (and the Assets context menu) asks
for an atlas and a path, writes an empty tileset with that atlas, and opens
the panel. Create ▸ Tilemap creates an object with a `TilemapComponent`
(an `object_templates.json` entry, spec 21 §15), using the last tileset.

### 6.4 Name patterns

`fill_transitions_from_pattern(a, b, "edge-grass-water-{bits:02}")` adds
transition tiles for every `bits` in 1..14 whose image exists, with the
corners set to `b` where the bit is set (TL = 1, TR = 2, BR = 4, BL = 8)
and `a` elsewhere — the demo pack's convention, and a two-click setup for
any art following it. Tokens: `{bits}`, `{bits:02}`, `{a}`, `{b}` (group
names).

### 6.5 Oversized tiles

An image larger than `tile_size` (a 32 × 64 tree) is drawn anchored at the
cell's bottom-left, extending up and right (Tiled's convention), scaled by
`cell_size / tile_size`. Chunk culling AABBs grow by the tileset's
largest overhang.

## 7. Design Decisions

1. **Corner Wang sets, not 47-tile blob or edge sets.** Corners need 16
   tiles per pair and match the existing demo art exactly; blob (47) sets
   need art the project does not have, and edge sets suit roads/fences
   rather than terrain. Edge/mixed sets are a follow-up that fits the same
   `"corners"` record with four more labels.
2. **Store tile ids only; derive vertex groups.** Rejected: storing a
   vertex-group grid beside the ids. It doubles map data and can disagree
   with the tiles after an exact-tile edit or a tileset change. Deriving
   from the tile is what Tiled does.
3. **A component per tile layer; layers are objects.** Rejected: several
   grids inside one component. Separate objects reuse genie layers, sort
   modes, visibility/lock, parallax and per-layer collision settings for
   free.
4. **Chunks of 16 × 16 in a sparse map.** Unbounded maps without resizing,
   a natural culling and physics rebuild unit, and small prefab/serialize
   diffs. Rejected: one dense array (resizes rewrite everything) and one
   field per cell (field count).
5. **Strokes commit through `call_method_command(set_tiles)`.** No new
   primitive command kind for maps (spec 09 keeps that set closed); the
   command's params are the stroke's diff. Tilesets get one new command,
   `edit_tileset_command`, because a field-level command cannot keep the
   lookup indices and `"revision"` in step, the same reason
   `set_material_image_command` exists.
6. **Deterministic per-cell randomness.** A hash of `(x, y, seed)` instead
   of a running RNG: dragging back and forth is stable, and two maps with
   the same seed paint identically. Users re-roll by changing `"seed"`
   (repaint to apply).
7. **Per-tile sort entries only on sorted layers.** Ground on `Index`/
   `Depth` layers stays one entry and one batch; only tall-tile layers pay
   for per-tile sorting.
8. **Auto-tiling lives in `src/scene`, not the editor.** Scripts and MCP
   need runtime painting with the same result, and pure C++ keeps it
   unit-testable without a renderer.
9. **Tiles reference atlas images.** No separate tile sheet format: the
   existing atlas toolchain packs, pads and supplies normals and animation
   frames; the tileset adds only grouping and metadata.

## 8. Constraints and Invariants

- Session locking: all map and tileset mutation happens under the session
  write lock (dispatch or render-loop update); the tileset's own
  `read_lock()` guards reads that may race its background load
  (spec 03 "Thread safety").
- Box2D calls only inside `physics_manager` (spec 11).
- One render path: tilemaps draw through the geometry pass on `sdl3_gpu`
  and `sdl3_gl` (and the wasm GLES profile) identically; no backend-
  specific code.
- Hot paths: `tilemap_component` reads `"cell_size"`, `"color"`,
  `"emissive"` and the chunk map through cached field pointers
  (spec 04 "Hot field pointer cache"); per-tile work iterates only visible
  chunks.
- `"chunks"` keys and arrays are validated on load: wrong-length arrays
  are padded/truncated with a warning, unparsable keys are dropped.
- File writes go through the sandbox resolver (wish CLAUDE.md security
  rules); `.tileset` `"atlas"` paths are relative and resolved like any
  asset path.
- Linux, MSYS2 and MSVC; no new platform code.

## 9. Integration Boundaries

- **Depends on:** spec 03 (asset base, atlases), spec 04 (components,
  quad tree, asset references), spec 07/28 (draw list, batching), spec 27
  (`sort_cells()`, extended here), spec 11 (static bodies, collision
  events), spec 17 (bake inputs), spec 09/21 (commands, Inspector, shell,
  Assets, Create menu), spec 22 (MCP), spec 23 (script reflection),
  spec 24 (a tilemap inside a prefab overrides `"chunks"` as a whole),
  spec 26 (terrain art, project sandbox write-back).
- **Changes to earlier designs** (update their `DESIGN.md` when
  implemented): spec 27 section 7.1 (`mesh_cell_ref` tile fields,
  `kTilemapCell`, per-tile sort points); spec 11 (tilemap bodies);
  spec 17 (tile blockers and costs); spec 09/21 (tile tool, two panels,
  toolbar/menu items, dock layout version bump).
- **wish:** none expected. Thumbnail grids, tabs, drag-and-drop and the
  property grid use existing widgets. If an implementation step finds a
  gap (for example a selectable image grid), it is proposed to the user
  first, per CLAUDE.md.
- **bison:** none expected.
- **Depends on this project:** a future adventure demo and level
  generation scripts.

## 10. Testing

- `tile_autotile` unit tests: two-group corner resolution for all 16
  patterns, weighted choice determinism, propagation inserting an
  intermediate group, unresolved reporting, unique groups leaving
  neighbours alone, erase.
- `tileset_asset`: parse/serialize round trip, id stability on removal,
  property inheritance (tile → group → default, transition majority),
  `fill_transitions_from_pattern` against the demo names, future `"format"`
  failing the load.
- `tilemap_component`: chunk creation/erasure, `world_to_cell` under a
  rotated/scaled parent, save/load round trip, `set_tiles` return values.
- Sorting: per-tile entries interleave with a character on a `YSort`
  layer; one `kTilemapCell` on `Depth`.
- Physics: greedy merge counts, rebuild after repaint, a dynamic body
  resting on a collidable tile row.
- Editor: a brush stroke is one undo step; undo/redo restore exact ids;
  `edit_tileset_command` undo restores the definition.
- Render: screenshot of the demo tilemap scene on both backends
  (`tests/test_demo_lighting.cpp` pattern), checked for continuous
  grass↔water borders.

## 11. Future Work

Edge and mixed Wang sets; multi-cell stamps and Tiled-style random
"stamp" brushes; flipped/rotated tiles with normal-map correction;
isometric and hex grids; per-cell instance properties; Tiled `.tmx`/`.tsx`
import; a grid-slicing source role in the atlas toolchain; live
(non-baked) navigation updates from repainting; custom material shaders on
tilemaps.
