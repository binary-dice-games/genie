# 30_tilemaps — tilesets, tilemaps and the tile painting editor

Builds on [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md)
(client/server, every capability a bison field or method, vector fields,
one render path). Reference for the feature set: the
[Tiled](https://www.mapeditor.org/) map editor (tilesets, orthogonal/
isometric/hexagonal maps, terrain/Wang sets, stamps, custom properties,
brush/fill/eraser/picker tools).

## 1. Purpose / Scope

Tile-based level building in genie's editor:

1. **`tileset_asset`** (`"TilesetAsset"`, `.tileset` JSON): the tiles of one
   texture atlas, on one grid shape (orthogonal, isometric or hexagonal),
   grouped into named **groups**: *terrain* groups (forest, beach, field,
   ...) with their **transition tiles**, and *stamp* groups (a single tile,
   or a multi-tile object such as a house, placed as a whole). Every tile
   has editable **properties** (collision, navigation cost, custom ones).
2. **Atlas slicing**: the `texture_atlas` toolchain cuts a large image (a
   128 × 128 house) into tile-sized pieces and records their layout, so a
   stamp is built from them in the right order.
3. **`tilemap_component`** (`"TilemapComponent"`): a grid of tile ids on an
   object, drawn by the deferred geometry pass, feeding physics (none,
   full and ramp collisions) and navigation from tile properties.
4. **Editor tooling**: a tile tool in the Scene view (brush, rectangle,
   bucket fill, eraser, picker) that paints terrain groups — choosing a
   random member tile and resolving transitions automatically — places
   stamps, or paints exact tiles; a **Tiles** palette panel. Tilesets are generated at build time (section 5.6);
   the editor only paints their tile properties (section 6.3).

Pages, play-once playback, mirroring a whole map and sorting it as one unit
are spec/45_animated_tilemap, which extends this design.

Not in scope (section 11 lists follow-ups): staggered isometric maps,
flipped/rotated single tiles, edge-based and mixed Wang sets, per-cell instance
properties, Tiled `.tmx`/`.tsx` export (import is `tools/import`,
docs/importing.md), sprite shaders on
tilemaps, polygon collision shapes beyond full cells and ramps.

### 1.1 Files owned or changed

| Path | Change |
|---|---|
| `src/math/tile_grid.hpp` | New, header-only (`genie_math`): cell/vertex/world geometry for the three orientations (section 3.1). |
| `src/assets/tileset_asset.{hpp,cpp}` | New asset class, `.tileset` parse/serialize, lookup indices. |
| `src/assets/atlas_asset.{hpp,cpp}` | Slice metadata on `atlas_image_entry`, `slices_of(source)`. |
| `src/toolchains/texture_atlas_toolchain.{hpp,cpp}`, `asset_meta` | `"slices"` `.meta` option (section 3.5). |
| `src/scene/tilemap_component.{hpp,cpp}` | New component: chunked tile storage, cell/world mapping, bison methods. |
| `src/scene/tile_autotile.{hpp,cpp}` | Pure C++ terrain painting, transition resolution and stamp placement (section 4.3); no renderer/editor dependency. |
| `src/scene/layer.hpp`, `src/scene/sort_order.{hpp,cpp}` | `mesh_cell_ref` tile coordinates, `kTilemapCell`, per-tile sort points (section 4.4). |
| `src/imgui/genie_ui_renderer.cpp` | Tilemap cells in the draw list and picking; tile tool input, brush preview and grid overlay. |
| `src/physics/physics_manager.{hpp,cpp}` | Static collision bodies from collidable tiles (section 5.3). |
| `src/navigation/nav_manager.cpp` | Bake reads tile collision and `nav_cost`. |
| `src/editor/` | `tile_palette_window`,  `editor_manager` tile tool state, EditorShell wiring, Create menu and Assets entries. |
| `src/toolchains/tileset_toolchain.{hpp,cpp}` | The `tileset` toolchain (section 5.6). |
| `src/server/genie_registry.cpp` | Registration. |
| `src/scripting/` | Script exposure via `Scriptable` (no new bridge code). |
| `projects/demo/assets/tilesets/`, demo scenes | An orthogonal terrain tileset from the existing `terrain` atlas, a sliced stamp, a ramp set, and small isometric and hex sample tilesets; one `tilemap` demo scene per orientation. |
| `docs/tilemaps.md` | User guide (README "Further Documentation" row). |

## 2. Design Goals

1. **Painting by group, not by tile.** The common action is "paint forest
   here" or "place a house"; the editor picks a weighted-random variant and
   the transition tiles that keep borders continuous. Exact-tile painting
   stays available for details.
2. **One source of truth per cell.** A cell stores only a tile id. Group,
   corner and stamp-position information is looked up in the tileset, so
   maps never carry stale derived data and a tileset fix updates every map.
3. **One algorithm for every grid.** Painting, transitions, stamps,
   culling, sorting and collision work on a grid abstraction
   (`tile_grid`), not on orthogonal-only arithmetic.
4. **Tilemaps are cheap at scene scale.** Tiles are not objects: no
   Hierarchy rows, no per-tile RMI objects, chunked culling, one batch run
   per tileset atlas page in the common case.
5. **Properties drive gameplay.** `collision` (none, full, ramps) and
   `nav_cost` feed physics and navigation directly; custom properties are
   readable from scripts.
6. **Every edit is undoable and every capability is a bison method**, so
   the editor, MCP and scripts share one API; existing
   pipelines (atlases, the deferred pass, `sort_cells()`, editor commands)
   are reused.

## 3. Key Abstractions

### 3.1 `tile_grid` (grid geometry)

A small value type built from a tileset's `"grid"` and a tilemap's
`"cell_size"`; every other part of this project goes through it.

| Orientation | Cell shape | Coordinates | Vertices per cell |
|---|---|---|---|
| `Orthogonal` | Square/rectangle | `(x, y)`, +x right, +y down | 4: TL, TR, BR, BL |
| `Isometric` | Diamond (Tiled "isometric", not staggered) | `(x, y)` along the two diamond axes; screen x = (x − y) · w/2, screen y = (x + y) · h/2 | 4: top, right, bottom, left (the grid-space TL, TR, BR, BL) |
| `Hexagonal` | Hexagon, pointy-top (`stagger_axis` `Y`) or flat-top (`X`) | Offset `(col, row)`, odd rows (pointy) or odd columns (flat) shifted by half a cell | 6, clockwise from the top (pointy) or top-left (flat) |

Operations: `cell_to_local(c)` (cell bounding box and polygon),
`local_to_cell(p)` (orthogonal/iso by inverse transform; hex by
cube-coordinate rounding), `vertex_ids(c)` (canonical lattice ids, so the
cells sharing a vertex agree on its id: 4 cells per vertex on
orthogonal/iso, 3 on hex), `neighbours(c)` (4 or 6),
`render_order(range)` (back to front: orthogonal row by row; isometric by
`x + y` then `x`; hex row by row, and on flat-top within a row the
unshifted columns before the shifted ones), `brush(c, n)` (an n × n
grid-space square on orthogonal/iso, a hex-distance radius on hex) and
`line(a, b)` (cells between two mouse samples). `cell_size` is the cell's
bounding box in world units; hex also uses `hex_side` (the length of the
flat edges, Tiled's "hex side length") scaled the same way.

Chunks are 16 × 16 in cell coordinates for every orientation; their world
AABB comes from `tile_grid`.

### 3.2 `tileset_asset`

An `asset` subclass (spec/03_assets/DESIGN.md pattern), registered
`"TilesetAsset"`, loaded with `asset_manager.load(path, "TilesetAsset")`.
Its definition is a C++ `tileset_definition` (parsed from and written to
JSON with nlohmann, since bison keys are hashes and a `from_json` parse
would lose property and group names), mirrored into read-only bison fields
so the Inspector, MCP and scripts can read it; lookup tables are C++
members. Run-time edits go through the editing API below, never through field
writes.

| Field | Type | Meaning |
|---|---|---|
| `"atlas"` | `string` | Sandbox-relative `.atlas` path; every tile image comes from it. |
| `"grid"` | `dynamic_ptr` | `{orientation, tile_size, hex_side, stagger_axis}`: `orientation` `key_t` (`Orthogonal` default), `tile_size` `vec2` in atlas pixels (default `[32, 32]`; for iso/hex the cell's bounding box), `hex_side` `float` px, `stagger_axis` `key_t` (`X`/`Y`, hex only). |
| `"next_tile_id"`, `"next_group_id"` | `int32` | Next ids to assign; ids are never reused. |
| `"groups"` | `dynamic_ptr` array | Group records (below), in palette order. |
| `"tiles"` | `dynamic_ptr` array | Tile records (below). |
| `"properties"` | `dynamic_ptr` array | Property schema (section 3.4). |
| `"revision"` | `int32`, read-only | Bumped on every definition change. |

The grid lives on the tileset, not the map, because the art is drawn for
one cell shape and its transition tiles have that shape's corner count; a
map using the tileset cannot disagree with it (section 7, decision 3).

**Group** (`"TileGroup"` record): `"id"` (`int32`, stable, > 0), `"name"`,
`"kind"` (`key_t`: `Terrain` or `Stamp`), `"color"` (`color4`, overlay and
palette colour), `"properties"` (values, section 3.4), and for stamps
`"size"` (`[cols, rows]`, default `[1, 1]`), `"anchor"` (`[col, row]`, the
stamp cell under the cursor; default bottom-left, `[0, rows − 1]`) and
`"variants"` (array of layouts, each a row-major `vector<int32>` of
`cols × rows` tile ids, 0 = leave the cell as it is).

- A tile in no group (`"group"` 0) without `"corners"` is a loose tile,
  placed only by exact painting. A terrain tile written without
  `"corners"` is a full tile of its group.
- `Terrain` groups take part in transitions. Their **full tiles** (every
  corner the group) are the random pool.
- `Stamp` groups are placed as a whole and never take part in
  transitions. A 1 × 1 stamp is a unique tile (a well, a sign, a rock); a
  1 × 1 stamp with several variants is random variants of one object; an
  8 × 8 stamp is the house in section 3.5. One variant is chosen per
  placement, weighted by `"variant_weights"` (default all 1).

**Tile** (`"Tile"` record):

| Field | Type | Meaning |
|---|---|---|
| `"id"` | `int32` (> 0) | Stable id stored in maps. |
| `"image"` | `string` | Atlas image name. |
| `"animation"` | `string` | Optional atlas animation name (`"<base>_<anim>"`, spec 14); frames replace `"image"` while drawing. |
| `"frame_rate"` | `float` | Animation frames per second (default 8). |
| `"group"` | `int32` | Owning group: a terrain group for a full tile, a stamp group for a stamp piece, 0 for a transition tile. |
| `"corners"` | `vector<int32>` | Terrain group at each cell vertex, in `tile_grid` vertex order (4 or 6 entries). Full tile: all its group. Transition tile: two or more distinct terrain groups. Stamp piece: empty. |
| `"stamp_cell"` | `[col, row]` | Position within its stamp (stamp pieces only). |
| `"weight"` | `float` | Relative probability among tiles with the same corners (default 1; 0 = exact painting only). |
| `"properties"` | `dynamic_ptr` | Per-tile overrides (section 3.4). |

Invariants:

- Tile and group ids are unique and stable for the asset's lifetime;
  deleting a tile does not renumber others. A map referencing a deleted id
  draws nothing at that cell and logs one warning per map and id.
- Every `"corners"` array has exactly the grid's vertex count; a stamp
  piece appears in its group's variants at its `"stamp_cell"` (validated
  on load and by every editing method).
- All of a tileset's images are on one atlas, so a tilemap is normally one
  batch run per atlas page (spec 07 "Draw-call batching").

C++ lookup (rebuilt when `"revision"` changes, under the asset's lock):
`grid()`, `tile(id)`, `group(id)`, `candidates(corners)` (weighted tile
ids whose corners equal a tuple), `has_transition(a, b)`,
`transition_path(a, b)` (section 4.3), `property(tile_id, name)` with
inheritance resolved.

Bison methods (the editing API, all bump `"revision"`):
`add_group(name, kind) -> id`, `remove_group(id)`, `set_group(id, fields)`,
`add_tile(image, group, corners) -> id`, `remove_tile(id)`,
`set_tile(id, fields)`, `add_stamp_from_slices(source, name[, into_group])
-> group id` (section 3.5; `into_group` adds the slices as a variant), `add_stamp_variant(group, layout)`,
`set_property_schema(list)`, `set_property(target, name, value)` (target:
a tile or group id, tagged), `fill_transitions_from_pattern(a, b,
pattern)` (section 6.4), `save(path)` (with a source tree, writes the
definition source `<name>.tileset.json` and rebakes it; otherwise writes the
baked `.tileset` through the sandbox -- spec/40_binary_baked_assets), plus
read-only
`find_candidates(corners)` and `tile_property(id, name)`.

### 3.3 `tilemap_component`

A data-only component (spec/04_scene_graph/DESIGN.md pattern) on an object.
One component is one tile layer; several tile layers are several objects
(usually children of one "Tilemap" object), so each sits in the genie layer
whose sort mode suits it (section 4.4) and has its own collision settings.
Ground goes on one tile layer and stamps with transparent pixels (a house
roof's edges) on a layer above it, since a cell holds one tile.

| Field | Type | Meaning |
|---|---|---|
| `"tileset"` | `string` | Tileset lookup path (a name, never a `dynamic_ptr`; spec 04 "Referencing assets"). |
| `"cell_size"` | `vec2` | World size of one cell's bounding box (`[0, 0]`, the default: the tileset's `tile_size`, the demo's 1 px = 1 unit). |
| `"chunks"` | `dynamic_ptr` | Sparse array, one entry per non-empty chunk: `vector<int32>` `[cx, cy, 256 tile ids]`, ids row-major, 0 = empty. Coordinates live in the value because scene files store keys as hashes. |
| `"color"` | `color4` | Tint (default white). |
| `"emissive"` | `float` | As `sprite_component::"emissive"` (default 0). |
| `"collision"` | `bool` | Build physics bodies from collidable tiles (default `true`). |
| `"friction"`, `"restitution"` | `float` | Box2D material of those bodies (Box2D defaults). |
| `"seed"` | `int32` | Random seed for group painting (section 4.3). |
| `"cast_shadows"`, `"receive_shadows"`, `"shadow_height"` | | Shadows for the whole map (spec/33_2d_shadows/DESIGN.md section 5.3). A tilemap is floor; upright tiles are a `TileSpriteComponent` (spec/56_scene_grid/DESIGN.md 3.5), whose every tile is a standing wall card. The former `"ground_orientation"` field loads as that split. |

Cell `(0, 0)`'s bounding box starts at the local origin; +y is down
(spec 07 conventions). The owning object's world transform places, rotates
and scales the grid. The component reaches its object through the
`component_owner` userdata, which is not serialized; for a tilemap loaded
from a scene file `layer::insert_object_cells()` binds it
(`bind_owner()`), so the map is placed correctly from its first frame. The map is unbounded (sparse chunks) within the
`int16` cell range ±32767. Empty chunks are erased.

Invariants:

- `"chunks"` is the only serialized tile state. Derived state (per-chunk
  revision counters, chunk AABBs, the resolved tileset pointer and its
  `tile_grid`) is C++ members, never fields (01 "Fields for persisted
  state").
- All writes go through `set_tiles()`, which bumps the changed chunks'
  revisions and marks the object's quad-tree cells dirty. A raw write to
  `"chunks"` (deserialization, prefab revert) is followed by
  `invalidate()`; loading rebuilds lazily as layers already do.
- Holds no physics or GPU handles (spec 11's "zero live engine state").

Bison methods (`Scriptable`; array params are flat `vector<int32>`
`[x0, y0, x1, y1, ...]`):

| Method | Result |
|---|---|
| `get_tile(x, y) -> int32` | Tile id or 0. |
| `set_tiles(cells, ids)` | Write exact ids. Returns the previous ids (the undo payload). |
| `paint_group(cells, group_id) -> cells, ids` | Terrain painting (section 4.3); returns every cell it changed and the new ids. |
| `place_stamp(x, y, group_id, variant) -> cells, ids` | Places a stamp with its anchor at `(x, y)`; `variant` −1 = weighted random. |
| `erase(cells)` | Clears cells; neighbouring tiles stay as they are (their shared corners become unknown). A cell of an intact stamp clears the whole stamp (section 4.3). |
| `fill(x, y, group_id)` | Bucket fill (section 6.1). |
| `world_to_cell(x, y) -> [x, y]`, `cell_to_world(x, y) -> [x, y]` | Through the object's world transform and `tile_grid`; cell centre. |
| `tile_property(x, y, name)` | Resolved property of the cell's tile; null when empty. |
| `stamp_at(x, y) -> [group, variant, origin_x, origin_y]` | The intact stamp covering the cell, or empty. |
| `set_tileset(name)` | Sets `"tileset"` and resolves it. |

The painting methods return `{cells, ids, unresolved}`. Methods carry
`ScriptArgs`, so scripts call them positionally.
| `bounds() -> [x0, y0, x1, y1]` | Used-cell bounds. |
| `invalidate()` | Rebuild derived state after a raw field write. |

### 3.4 Properties

The tileset's `"properties"` schema is a list of `{name, type, default}`
(`type`: `bool`, `int`, `float`, `string`, `key`). These names are built
in and always present:

| Name | Type | Default | Used by |
|---|---|---|---|
| `collision` | `key` | `None` | `None`, `Full`, `RampLeft`, `RampRight`, `Sprite` (section 5.3). |
| `ramp_heights` | `vector<float>` | `[0, 1]` | Low and high edge of a ramp as a fraction of the cell height, for gentle slopes spanning several tiles. |
| `nav_cost` | `float` | `1` | Navigation cost multiplier (spec 17). |
| `occluder` | `key` | `None` | `None`, `Full`, `Collision`: blocks light (`spec/50_light_occlusion/DESIGN.md` section 3.2). |
| `one_way` | `bool` | `false` | A platform passed from below (`spec/55_side_view/DESIGN.md`). |
| `ambient_occluder` | `key` | `Auto` | `Auto`, `None`, `Full`: darkens the faces it meets (`spec/59_tilemap_ambient_occlusion/DESIGN.md` section 3.2). |

The user adds custom names (`damage`, `footstep_sound`, `slippery`, ...)
in the `.meta` (section 5.6). A value resolves **tile → its group → schema
default**. A transition tile has no group, so it inherits from the
majority of its corner groups (ties: the group later in palette order), so
a water↔grass edge tile is collidable when most of its corners are water,
unless the tile overrides it. Stamp pieces inherit from their stamp group
and are usually overridden per piece (a house's walls `Full`, its roof
overhang `None`). Values are typed fields on the tile's or group's
`"properties"` object; `set_property()` enforces the schema's type.

### 3.5 Atlas slicing (stamp source)

The atlas `.meta` gains `"slices"`, entries `{"image", "tile_size"}`
matched like `"pivots"` (a logical image, animation or base name; spec 13
"Pivots"):

```json
{"toolchain": "texture_atlas", "sources": [{"role": "images", "path": "buildings"}],
 "output_name": "buildings", "filter": "nearest", "padding": 2,
 "slices": [{"image": "house", "tile_size": [16, 16]}]}
```

The toolchain cuts each matched logical image (every channel, so normals
line up) into `tile_size` pieces before packing, row-major from the
top-left, and packs each piece as its own logical image named
`<image>@<col>,<row>` (`@` and `,` never appear in source names; `_` would
be read as an animation frame suffix). Each piece gets the usual padding,
so pieces never bleed into each other. A fully transparent piece is not
packed. A size that is not a multiple of `tile_size` fails the bake.
Every piece's manifest entry carries
`"slice": {"source": "house", "col": c, "row": r, "cols": 8, "rows": 8}`,
read into `atlas_image_entry::slice`; `atlas_asset::slices_of("house")`
lists them. A sliced animation keeps its `anim`/`frame` per piece, so an
animated stamp (a windmill) animates every piece in step.

`tileset_asset::add_stamp_from_slices("house", name)` creates the stamp
group (`"size"` = `[cols, rows]`), one tile per packed piece with its
`"stamp_cell"`, and one variant in source order (0 for unpacked transparent
pieces), so the house is always reassembled exactly as drawn. A
`"house-b"` sliced the same way is added as a second variant of the same
group with `add_stamp_variant()`, provided its size matches.

Slicing is rectangular, which suits orthogonal maps. On isometric and hex
maps a large object is usually one oversized tile (section 6.5); a stamp of
pre-cut pieces also works there, laid out in that grid's cell coordinates.

## 4. Data Flow / Architecture

### 4.1 Load

`scene_manager` loads a scene; the first frame that touches a
`tilemap_component` resolves `"tileset"` with `asset_manager.load()`
(lazy, like `sprite_component::"image"`), which in turn loads the atlas. Until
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
             draw list: one quad per visible non-empty tile, in render_order
  editor overlays: tile grid, brush preview, unresolved-transition markers
```

Each 16 × 16 chunk is one quad-tree entry (`mesh_cell_ref` with the chunk
index), its AABB grown by the tileset's largest image overhang (section
6.5). The renderer culls tiles within a visible chunk against the view
rect; a chunk wholly inside it skips the per-tile test. Only the visible
chunks are read, each by one index lookup (`chunk_tiles()`), and each tile
id resolves its image once per pass. An animated tile picks its frame from the session clock
(`frame = floor(t * frame_rate) mod n`), so every copy animates in step and
no per-cell state exists.

A tile edit re-indexes only the chunks it touched
(`tilemap_component::set_tiles` -> `layer::mark_tilemap_chunks_dirty`):
the layer keeps each map's chunk entries and swaps just those, falling back
to a full re-insert only when the wall rise changes. A run of consecutive
per-tile cells of one map on a sorted layer resolves in one batch
(`tiles_at`, `walls_at`), one index lookup per chunk rather than per cell.
The walls built for a layer's shadow pass are filtered to the view's
visible faces (`filter_walls`) for its draw pass instead of being built
again.

### 4.3 Terrain painting, transitions and stamps (`tile_autotile`)

**Terrain.** The model is Tiled's **corner Wang set**, on `tile_grid`
vertices: every map vertex carries a terrain group, and a cell's tile is
the one whose `"corners"` match its vertices (4 on orthogonal/iso, 6 on
hex). The demo's `edge-<a>-<b>-NN` tiles already follow it on orthogonal
(`tools/demo_content/sprites/terrain.py`: bit TL = 1, TR = 2, BR = 4,
BL = 8 marks the corners of group *b*; 14 transitions plus two full tiles
cover a pair). A complete hex pair needs 62 transitions plus two full
tiles; fewer still paints, with best matches (step 4).

Vertices are not stored (goal 2). `paint_group(cells, g)`:

1. **Read** the vertex groups around the affected area from the current
   tiles' `"corners"` (a stamp piece or empty cell contributes "unknown").
2. **Set** every vertex of every painted cell to `g`.
3. **Propagate.** Two vertices of one cell are *compatible* when their
   groups are equal or the tileset has a tile containing both
   (`has_transition`). Breadth-first from the painted vertices, a
   neighbouring vertex incompatible with a fixed one is set to the next
   group on the shortest path from the fixed group to its own
   (`transition_path`, BFS over the group transition graph). Painting
   forest next to beach with only forest↔field and field↔beach tiles
   inserts a ring of field. Propagation stops after 8 rings. With no path
   at all the neighbouring vertex is left unchanged and the cell between
   them is reported unresolved.
4. **Resolve** every cell touching a changed vertex: `candidates(corners)`,
   chosen by weight with a hash of `(x, y, seed)`, so repainting a cell
   gives the same tile and dragging over it does not flicker. No exact
   candidate: the tile with the fewest mismatching corners (ties by
   weight), and the cell is reported **unresolved** (an editor overlay;
   nothing stored).
5. Return the changed cells and ids; the caller writes them with
   `set_tiles()`.

**Stamps.** `place_stamp` writes the chosen variant's non-zero ids at
`origin = anchor cell − "anchor"` plus each layout position (on hex grids
the origin snaps to an even row or column, `stamp_origin()`, so the
staggered layout keeps its shape), overwriting
whatever is there (including pieces of other stamps), and leaves
neighbours alone. Stamp pieces read as "unknown" vertices to later terrain
painting, so terrain flows around a stamp without replacing it unless
painted over directly.

**Stamp integrity.** A cell holding a stamp piece knows its group and
`"stamp_cell"` from the tileset, so `stamp_at()` recovers the origin and
checks that every non-zero cell of some variant matches: that is an
*intact* stamp. Erase and the picker act on intact stamps as a whole
(Shift erases a single piece); painting over part of a stamp replaces only
the painted cells, and the remainder is no longer intact. Nothing about
stamp instances is stored.

This runs in C++ on the server: the editor calls it in-process, scripts
and MCP through the bison methods, so runtime level generation gets the
same results.

### 4.4 Draw order

`mesh_cell_ref` gains `int16_t tile_x, tile_y` and three reserved indices
beside `kEmitterCell`: `kTilemapChunkCell` (0xFFFC) is the quad-tree entry
of one chunk; `expand_tilemap_cells()` (`src/scene/tilemap_draw`) turns a
query's chunk entries into `kTilemapCell` (0xFFFE) or `kTilemapTileCell`
(0xFFFD) entries:

- **`Index`/`Depth` layers**: the visible chunks of a tilemap collapse into
  one `{object, kTilemapCell}` entry, sorted like any object (its pose
  depth or hierarchy index); at that entry the renderer draws all visible
  tiles in `tile_grid::render_order()`, which is what makes overlapping
  isometric and hex tiles correct. Ground layers live here.
- **`YSort`/`Axis` layers**: each visible non-empty tile is its own entry
  `{object, cell index, tile_x, tile_y}`, its sort point the bottom-centre
  of its cell's bounding box in world space (the bottom vertex of an
  isometric diamond; plus the tile's optional `sort_offset` property), each
  its own sorting group. Tall tiles and stamp pieces on the characters'
  layer then sort per tile against characters, as in Godot's y-sorted tile
  layers.

`sort_cells()` reads the per-tile sort point when `tile_x/tile_y` are set;
everything else in spec 27's ordering is unchanged. Picking follows the
same order; a hit on a tile selects the tilemap object.

### 4.5 Editing

```
tile tool drag (Scene view)
  per frame: cells under the brush -> paint_group()/place_stamp()/erase()
             in-process (live, like the gizmo's direct pose writes, spec 09 §5)
  mouse up:  editor_manager.execute(call_method_command{
               redo: set_tiles(cells, new_ids), undo: set_tiles(cells, old_ids)})
```

One stroke is one undo step; the command records the stroke's net diff
(first old id, last new id per cell), so redo is exact regardless of
randomness. Tilesets change only by rebuilding them (section 5.6).

## 5. Public API Contract

### 5.1 Classes

| Class | Namespace / parent | Notes |
|---|---|---|
| `TilesetAsset` | `genie` / `Asset` | Section 3.2. `EditorIcon`, `Category "Assets"`. |
| `TileGroup`, `Tile`, `TileProperty` | `genie` / plain records | Sections 3.2, 3.4. |
| `TilemapComponent` | `genie` / `Component` | Section 3.3. `ScriptAlias "tilemap"`, `EditorIcon`, `Category "Rendering"`. |

`"chunks"` is `Hidden` in the Inspector (spec 09 §4: bespoke editing via
the tile tool); `"tileset"` accepts an Assets-panel drop of a `.tileset`.

### 5.2 Tileset definition JSON

The definition a `.tileset` holds, as JSON. The baked `.tileset` itself is
binary (spec/40_binary_baked_assets); this JSON is what the generator of
section 5.6 produces internally and what a hand-edited
`<name>.tileset.json` source contains (`tileset_definition` toolchain,
section 5.6).

```json
{
  "format": 1,
  "atlas": "textures/terrain.atlas",
  "grid": {"orientation": "Orthogonal", "tile_size": [32, 32]},
  "properties": [{"name": "footstep", "type": "string", "default": "grass"}],
  "groups": [
    {"id": 1, "name": "grass", "kind": "Terrain", "color": [0.3, 0.7, 0.3, 1]},
    {"id": 2, "name": "water", "kind": "Terrain", "color": [0.2, 0.4, 0.9, 1],
     "properties": {"collision": "Full", "footstep": "splash"}},
    {"id": 3, "name": "well", "kind": "Stamp", "color": [0.6, 0.6, 0.6, 1],
     "variants": [[5]], "properties": {"collision": "Full"}},
    {"id": 4, "name": "house", "kind": "Stamp", "size": [2, 2], "anchor": [0, 1],
     "variants": [[6, 7, 8, 9]]}
  ],
  "tiles": [
    {"id": 1, "image": "tile-grass", "group": 1, "corners": [1, 1, 1, 1]},
    {"id": 2, "image": "tile-grass-1", "group": 1, "corners": [1, 1, 1, 1], "weight": 0.3},
    {"id": 3, "image": "tile-water", "animation": "tile-water_flow", "group": 2, "corners": [2, 2, 2, 2]},
    {"id": 4, "image": "edge-grass-water-01", "corners": [2, 1, 1, 1]},
    {"id": 5, "image": "well", "group": 3, "stamp_cell": [0, 0]},
    {"id": 6, "image": "house@0,0", "group": 4, "stamp_cell": [0, 0]},
    {"id": 7, "image": "house@1,0", "group": 4, "stamp_cell": [1, 0]},
    {"id": 8, "image": "house@0,1", "group": 4, "stamp_cell": [0, 1], "properties": {"collision": "Full"}},
    {"id": 9, "image": "house@1,1", "group": 4, "stamp_cell": [1, 1], "properties": {"collision": "Full"}}
  ],
  "next_tile_id": 10
}
```

A hex tileset's `"grid"` is e.g. `{"orientation": "Hexagonal",
"tile_size": [32, 28], "hex_side": 16, "stagger_axis": "Y"}` and its
`"corners"` have six entries. Unknown keys are ignored; a `"format"` newer
than supported fails the load (`state = failed`, logged). Every key but
`"atlas"` is optional.

### 5.3 Physics and navigation

`collision` values (ramps are side-view slopes; "left"/"right" name the
high side, +y down):

| Value | Solid shape within the cell |
|---|---|
| `None` | Nothing. |
| `Full` | The whole cell polygon (square, diamond or hexagon). |
| `RampRight` | Triangle/trapezoid under a line rising to the right: from the bottom-left corner at height `ramp_heights[0]` to the right edge at `ramp_heights[1]` (default a 45° diagonal on square cells). |
| `RampLeft` | The mirror image: rising to the left. |
| `Sprite` | The collider of the tile's (first-frame) atlas image mapped onto its quad, a separate polygon per cell (spec/27_sprite_sorting/DESIGN.md section 3.7); `Full` when the image has none. |

Ramp heights let a gentle slope span tiles (`[0, 0.5]` then `[0.5, 1]`).
Ramps are defined on orthogonal grids; on isometric and hex grids
(top-down views) they are treated as `Full`, with one load warning.

- `physics_manager` keeps one static Box2D body per tilemap object (owned
  in its id-keyed map, like rigidbodies), its shapes in world space. Per
  chunk the pure `tilemap_chunk_collision()` (`src/scene/tilemap_collision`,
  shared with navigation) merges shapes so bodies slide along runs without
  catching on cell seams: `Full` cells into rectangles (orthogonal: greedy
  row-then-column) or row parallelograms (isometric); a row of ramps whose
  surface lines continue (same direction, matching heights at the shared
  edge) into one polygon closed down to the cells' bottom edge; hex cells
  as one hexagon each. Ramps are not merged with the `Full` cells beneath:
  a body rolls from the merged ramp onto the floor without catching
  anyway. Once per tick (not per sub-step) a chunk whose revision, or the
  tileset's revision, changed since its last build has its shapes
  destroyed and rebuilt before the step. `physics_manager::
  set_asset_manager()` (and the same on `nav_manager`) lets tilemaps
  resolve their tileset with no Viewport open. Collision events (spec 11)
  name the tilemap object; a script finds the tile with `world_to_cell()`.
- `nav_manager::bake()` rasterizes non-`None` tile shapes onto the nav grid
  as static blockers (nav is top-down, so a ramp blocks like a wall) and
  multiplies cell costs by `nav_cost`, like `NavTerrainComponent`. Tile
  data is baked, not live: repainting at runtime needs a re-bake.

Orthogonal maps on the scene cell also hold wall faces on the grid lines,
which collide as thin strips, block navigation steps, cast shadows and
occlude light: `spec/53_view_directions/DESIGN.md` section 3. There is one
tilemap model, with no `"volume"` flag:
`spec/57_one_tilemap_model/DESIGN.md`.

### 5.4 Editor manager additions

`set_tile_tool(tool)` (`none`, `brush`, `rect`, `fill`, `erase`, `pick`),
`set_tile_brush(kind, id)` (terrain group, stamp group + variant, or exact
tile), `set_tile_brush_size(n)` (1-9), `set_show_tile_grid(bool)` and
their getters — transient, not undo-tracked, like `set_tool()`/
`set_show_grid()`. Selecting a tile tool clears the transform tool and
vice versa.

### 5.5 MCP and scripts

No new transport: scripts reach the methods by `Scriptable` reflection
(`obj.tilemap.place_stamp(4, 7, house, -1)`), MCP through its generic
method-call tool. One MCP tool, `paint_tiles {object, group | tile, rect |
cells}`, wraps the painting methods and `set_tiles` in an undoable command,
as spec 22 does for other edits.

### 5.6 `tileset` toolchain

A tileset's source is `assets/<dir>/<name>.meta` with `"toolchain":
"tileset"`, sources `"images"` (an atlas's image directory) and `"atlas"`
(that atlas's `.meta`, for `"slices"`). It declares `"atlas"` (baked path),
`"grid"`, `"properties"`, `"frame_rate"`, `"terrains"`, `"transitions"`,
`"stamps"`, `"loose"` and per-image `"tiles"` overrides; which tiles exist
follows from the image names (the key table is in
[docs/tilemaps.md](../../docs/tilemaps.md)).

- **Group ids** are positions (terrains, then stamps), so scripts can name
  them and appending is safe.
- **Tile ids** are a hash of group, image and stamp cell
  (`tileset_tile_id()`), not a sequence: maps store them, and adding an
  image must not renumber the others. They stay within 2^23, exact in the
  floats RMI callers may pass. A collision fails the bake.
- It reads image *sources*, not the baked `.atlas`, because assets bake in
  parallel with no ordering; it therefore tests slice transparency itself.
- A declared name matching no image fails the bake.

The run-time editing methods of section 3.2 (and `save`) remain for scripts
and tools. Manual edits cannot live in a generated file: `save` writes the
whole definition to `<name>.tileset.json` and points the `.meta` at the
`"tileset_definition"` toolchain (role `"definition"`), which bakes that
JSON as it is. The generator `.meta` is kept under `"generated_from"`;
restoring it (and deleting the JSON) returns to generation. One authority
per tileset, rather than generated tiles plus a layer of edits, because
edits (renamed groups, moved corners, removed tiles) cannot be replayed
reliably once the images change.

## 6. Editor

### 6.1 Tile tool in the Scene view

Active when a tile tool is selected and the selected object has a
`TilemapComponent` on an unlocked layer; otherwise clicks behave as
before. While active, clicks paint instead of selecting. Brush shapes,
lines and the grid overlay follow the map's orientation.

| Tool | Key | Terrain brush | Stamp brush |
|---|---|---|---|
| Brush | B | Paints under an N-cell brush while dragging; cells between mouse samples are interpolated (`tile_grid::line`). | Places one stamp per click; dragging places further stamps only where they no longer overlap the last one. |
| Rectangle | R | Drag a grid-space rectangle, paint on release. | Tiles the rectangle with stamps. |
| Bucket fill | G | Fills the connected region of the same terrain group (or same exact tile), bounded by the used-cell bounds grown by one chunk. | — |
| Eraser | E | Clears cells; neighbours re-resolve. An intact stamp is erased whole (Shift: one piece). | |
| Picker | I, or Alt-click | Sets the brush to the cell's terrain group, the intact stamp under it, or (exact mode) its tile. | |

Shift while painting a terrain places its weighted full tiles without
transitions for that stroke;
`[`/`]` cycle a stamp's variant (default: random per placement). A ghost
preview of the resolved tiles or stamp follows the cursor. The tile grid
overlay (default on with a tile tool) and red marks on unresolved cells
are drawn like the existing grid overlay (spec 09 §5). The main toolbar
gains a "Tiles" toggle; the View menu gains Tile Grid.

### 6.2 Tiles panel (`tile_palette_window`, `"TilePaletteWindow"`)

Docked as a tab beside the Inspector. For the selected tilemap object it
shows its tileset , the five tool buttons and brush
size, and:

- **Terrains**: one button per terrain group (its first full tile's
  thumbnail), click to select;
- **Stamps**: a combo of the stamp groups by name. Below, a
  `TileStampPicker` (a genie element, like `Timeline`) lays the brush stamp
  out and a drag over it sets `tile_brush::region`; then a variant combo.
  A region brush places `crop_stamp()` of the stamp, anchored at its
  bottom-left (`place_stamp`'s `region`, also on the bison method), as
  Tiled paints a selection of its tileset;
- **Tiles**: every tile, filtered by group, for exact painting. Past 256
  tiles (imported tilesets) the unfiltered list leaves out stamp pieces and
  every list stops at 256 buttons.

Thumbnails are the atlas toolchain's per-image thumbnails, shown as
untinted Button icons filling the button. A **Tile size** slider (24-128 px,
default 64) resizes the buttons in place. Without a tilemap selection the panel shows a hint.

### 6.3 Tileset editor (properties only)

The Tileset panel (and its `edit_tileset_command`) of the first
implementation was removed: tilesets are generated assets like atlases
(section 5.6), so hand edits of the structure had two sources of truth.
Properties are different: they are keyed by image or group name, which the
generator already accepts as `"tiles"` overrides and group `"properties"`, so
the Inspector's **Tiles** section for a selected `.tileset` paints them into
the `.meta` and a rebake replays them
([../51_tileset_editor/DESIGN.md](../51_tileset_editor/DESIGN.md)). Create >
2D > Tilemap creates an object with an empty `TilemapComponent`; a `.tileset`
dropped on its `tileset` slot assigns it.

### 6.4 Name patterns

`fill_transitions_from_pattern(a, b, "edge-grass-water-{bits:02}")` adds
transition tiles for every `bits` in 1..2ⁿ−2 (n = vertex count) whose
image exists, with corner i set to `b` where bit i is set (orthogonal and
iso: TL = 1, TR = 2, BR = 4, BL = 8; hex: clockwise from the first vertex)
and `a` elsewhere — the demo pack's convention, and a two-click setup for
any art following it. Tokens: `{bits}`, `{bits:02}`, `{a}`, `{b}` (group
names).

### 6.5 Oversized tiles

An image larger than `tile_size` (a 32 × 64 tree) is scaled by
`cell_size / tile_size` and anchored at its cell's bounding box: bottom-left
on orthogonal maps, bottom-centre on isometric and hex maps (Tiled's
conventions). Chunk culling AABBs grow by the tileset's largest overhang.
A single oversized tile is the simple choice for decoration that needs no
per-cell collision; a sliced stamp is the choice when parts need different
collision or must sort separately against characters.

## 7. Design Decisions

1. **Corner Wang sets on any grid, not blob or edge sets.** Corners need 16
   tiles per pair on square/diamond cells and match the existing demo art
   exactly; generalizing "corners" to the grid's vertices gives hex the same
   algorithm. Blob (47-tile) sets need art the project does not have; edge
   sets suit roads/fences and are a follow-up in the same record shape.
2. **Store tile ids only; derive vertex groups and stamp instances.**
   Rejected: storing a vertex-group grid or stamp-instance list beside the
   ids. Both can disagree with the tiles after an exact edit or a tileset
   change; deriving them from the tile, as Tiled does, cannot.
3. **The grid belongs to the tileset.** Rejected: orientation on the
   tilemap. Tiles are drawn for one cell shape and transition tiles have
   its corner count, so a map with a different orientation could only
   render garbage. The map keeps only `cell_size` (world scale).
4. **Not staggered isometric.** Diamond isometric and hex cover the common
   cases; staggered isometric is a coordinate variant `tile_grid` can add
   later without touching anything else.
5. **Stamps are groups; a unique tile is a 1 × 1 stamp.** One concept for
   "place this object", whether one tile or 64. Slicing happens in the
   toolchain, which already pads, packs and pairs normals; recording each
   piece's `col`/`row` in the manifest is what guarantees reassembly in the
   original order.
6. **Ramps as named collision values, merged along runs.** `RampLeft`/
   `RampRight` plus optional heights cover 45° and gentle slopes with no
   polygon editing. Merging continuous runs avoids bodies catching on
   seams between cells. Rejected for now: per-tile polygon editing (Tiled's
   collision editor) and Box2D chain outlines; both are follow-ups if
   seams still snag.
7. **A component per tile layer; layers are objects.** Separate objects
   reuse genie layers, sort modes, visibility/lock, parallax and per-layer
   collision settings.
8. **Chunks of 16 × 16 in a sparse map.** Unbounded maps without resizing,
   a natural culling and physics rebuild unit, small prefab/serialize
   diffs. Rejected: one dense array (resizes rewrite everything) and one
   field per cell.
9. **Strokes commit through `call_method_command(set_tiles)`.** No new
   primitive command kind for maps (spec 09 keeps that set closed).
   
10. **Deterministic per-cell randomness.** A hash of `(x, y, seed)` keeps
    dragging stable and makes painting reproducible; users re-roll by
    changing `"seed"` and repainting.
11. **Per-tile sort entries only on sorted layers.** Ground on `Index`/
    `Depth` layers stays one entry and one batch.
12. **Auto-tiling lives in `src/scene`, not the editor**, so scripts and MCP
    get the same results, and it is unit-testable without a renderer.

## 8. Constraints and Invariants

- Session locking: all map and tileset mutation happens under the session
  write lock (dispatch or render-loop update); the tileset's own
  `read_lock()` guards reads that may race its background load (spec 03
  "Thread safety").
- Box2D calls only inside `physics_manager` (spec 11).
- One render path: tilemaps of every orientation draw through the geometry
  pass on `sdl3_gpu` and `sdl3_gl` (and the wasm GLES profile)
  identically; no backend-specific code.
- Hot paths: `tilemap_component` reads `"cell_size"`, `"color"`,
  `"emissive"` and the chunk map through cached field pointers (spec 04
  "Hot field pointer cache"); per-tile work iterates only visible chunks.
- `"chunks"` keys and arrays are validated on load: wrong-length arrays
  are padded/truncated with a warning, unparsable keys are dropped.
- The atlas toolchain stays free of wish/genie runtime dependencies
  (spec 13); slice metadata is a JSON contract, not a shared C++ type.
- File writes go through the sandbox resolver (wish CLAUDE.md security
  rules); `.tileset` `"atlas"` paths are relative and resolved like any
  asset path.
- Linux, MSYS2 and MSVC; no new platform code.

## 9. Integration Boundaries

- **Depends on:** spec 02 (math, new `tile_grid`), spec 03 (asset base,
  atlases), spec 13 (atlas toolchain, extended with slicing), spec 04
  (components, quad tree, asset references), spec 07/28 (draw list,
  batching), spec 27 (`sort_cells()`, extended here), spec 11 (static
  bodies, collision events), spec 17 (bake inputs), spec 09/21 (commands,
  Inspector, shell, Assets, Create menu), spec 22 (MCP), spec 23 (script
  reflection), spec 24 (a tilemap inside a prefab overrides `"chunks"` as a
  whole), spec 26 (terrain art, project sandbox write-back).
- **Changes to earlier designs** (update their `DESIGN.md` when
  implemented): spec 13 (`"slices"` option, manifest `"slice"` entries),
  spec 03 (`atlas_image_entry::slice`), spec 27 section 7.1
  (`mesh_cell_ref` tile fields, `kTilemapCell`, per-tile sort points),
  spec 11 (tilemap bodies, ramps), spec 17 (tile blockers and costs),
  spec 09/21 (tile tool, two panels, toolbar/menu items, dock layout
  version bump).
- **wish:** none expected. Thumbnail grids, tabs, drag-and-drop and the
  property grid use existing widgets; the hex/diamond transition template
  and shape previews are drawn in the Viewport-style canvas genie already
  owns. If an implementation step finds a gap, it is proposed to the user
  first, per CLAUDE.md.
- **bison:** none expected.
- **Depends on this project:** spec 33 (tile shadow cards, section 5.3), a future adventure demo, platformer demos
  using ramps, and level-generation scripts.

## 10. Testing

- `tile_grid`: `local_to_cell(cell_to_local(c)) == c` and vertex sharing
  (4 or 3 cells agree on a vertex id) for each orientation and hex stagger
  axis; render order back to front.
- `tile_autotile`: all 16 square patterns and a sample of hex patterns
  resolve; weighted choice determinism; propagation inserting an
  intermediate group; unresolved reporting; stamp placement with anchor,
  variant choice, overwriting, intact detection and whole-stamp erase.
- Toolchain: slicing a 64 × 64 image at 16 px yields 16 named pieces with
  correct rects and `"slice"` metadata, normals sliced identically,
  transparent pieces skipped, a non-multiple size failing the bake.
- `tileset_asset`: parse/serialize round trip, id stability on removal,
  property inheritance (tile → group → default, transition majority),
  `add_stamp_from_slices` order, `fill_transitions_from_pattern` against the
  demo names, corner-count validation, future `"format"` failing.
- `tilemap_component`: chunk creation/erasure, `world_to_cell` under a
  rotated/scaled parent for each orientation, save/load round trip,
  `set_tiles` return values.
- Sorting: per-tile entries interleave with a character on a `YSort` layer;
  one `kTilemapCell` on `Depth`; isometric overlap order.
- Physics: merge counts for `Full` runs and continuous ramp runs; a dynamic
  circle rolls down a `RampRight` run and onto flat ground without
  stopping at seams; rebuild after repaint.
- Editor: a brush stroke is one undo step; undo/redo restore exact ids.
- `tileset` toolchain: tiles from image names, stable ids, failures on
  missing images (`src/toolchains/tests/test_tileset_toolchain.cpp`).
- Render: `TilemapRenderTest.*` on a mock renderer; the hex demo scene's
  screenshot on both backends (`tests/test_demo_lighting.cpp`); the demo
  scene builder (`tools/demo_content/scenes/genie_scene.py`) fails on
  unresolved cells or a broken stamp, and `DemoContentTilesets.*` check
  the demo tilesets against their atlas sources.

## 11. Future Work

Staggered isometric; edge and mixed Wang sets; per-tile polygon collision
editing and Box2D chain outlines; flipped/rotated single tiles; per-cell
instance properties;
live (non-baked) navigation updates from repainting; sprite
shaders on tilemaps.
