# 57_one_tilemap_model — every tilemap is faces on the scene grid

Status: implemented. Implementation steps: [PLAN.md](PLAN.md).

Builds on [../56_scene_grid/DESIGN.md](../56_scene_grid/DESIGN.md) (the
scene grid, snapping, slices; its section 11 names this gap),
[../53_view_directions/DESIGN.md](../53_view_directions/DESIGN.md) (faces,
`"volume"`, wall drawing and order), [../54_tilemap_levels/DESIGN.md](../54_tilemap_levels/DESIGN.md)
(levels, ramps, a physics world per level),
[../55_side_view/DESIGN.md](../55_side_view/DESIGN.md) (vertical-plane
collision), [../30_tilemaps/DESIGN.md](../30_tilemaps/DESIGN.md) (tilesets,
tile properties, chunked storage) and
[../45_animated_tilemap/DESIGN.md](../45_animated_tilemap/DESIGN.md) (pages,
mirroring, `"sort_per_tile"`). Project-wide decisions:
[../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

## 1. Purpose and scope

Spec 56 section 3.4 says a flat orthogonal map is "a volume map with floors
only". The code still has two models, chosen by `TilemapComponent."volume"`:

| | Flat (`"volume"` false) | Volume (`"volume"` true) |
|---|---|---|
| Chunk entry | `[cx, cy, 256 ids]` | `[cx, cy, face, level, 256 ids]` |
| Faces, levels, ramps | floor of level 0 only | all |
| Grids | orthogonal, isometric, hex | orthogonal only |
| `"cell_divisions"` | 1..8 | always 1 |
| `"flip_x"`/`"flip_y"` | mirror | ignored with a warning |
| Order on `YSort`/`Axis` layers | each floor tile sorts at its own sort point, among the objects | floors drawn first ("the ground, under everything"), walls by rows |
| Floor-plane collision | `tilemap_collision_chunks()`, one world | `tilemap_level_collision_chunks()`, a world per level |
| Vertical-plane collision | the flat path in world 0 | `tilemap_slice_collision()`, a world per depth row |
| Editor | "Make Volume" button; picking a wall in the palette sets `"volume"` | faces, levels, ramp tool |

About 45 `volume()` branches in drawing, sorting, collision, navigation,
occluders, the editor and MCP keep the two apart. Spec 56 D6 removed planar
scenes for the same reason: two models double every system's code path and
let content disagree.

This project removes `"volume"`. Every `TilemapComponent` stores faces. What a
map may hold follows from its grid and its cell. Every system runs the
volume path, which the flat path is a subset of.

In scope: one storage format; capability rules in place of the flag; one
collision, navigation, occluder and draw-order path; editor and MCP
surfaces; converting the demo content.

Not in scope: walls or levels on isometric and hex grids; walls on
subdivided maps; `TileSpriteComponent` (it keeps its own rules, spec 56
3.5, but takes over `"sort_per_tile"`); the other open items of spec 56
section 11 (audio, light height, prediction).

Owns or changes: `src/scene` (tilemap_component, tilemap_collision,
tilemap_draw, tilemap_occluder, sort_order, tile_sprite_component,
floor_agent_component), `src/physics`, `src/navigation`, `src/imgui`
(tile tool, wall drawing), `src/editor` (Inspector, tile palette, object
templates), `src/mcp/tools_tilemap`, demo content, `docs/tilemaps.md`.

## 2. Design goals

1. **One model.** A tilemap is faces `(x, y, level, face)` on the scene grid;
   a flat map is one whose faces are all floors of level 0.
2. **Capabilities, not a flag.** Whether a map may take walls, levels and
   ramps follows from data it already has (grid, cell divisions), so no
   field can disagree with the tiles.
3. **One code path** in every consumer, with no `volume()` branch left.
4. **Existing maps behave as before**, except where the flat path
   contradicted spec 56 (section 3.4 below).

## 3. Key abstractions

### 3.1 Storage

Every chunk entry is `[cx, cy, face, level, 256 ids]`. A `[cx, cy, 256 ids]`
entry, written before this project, is read as the floor of level 0.
`rebuild_index()` already reads both, so this costs nothing. The next save
writes the long form. The writer has one format; `kPlanarValues` is used
only by the reader.

`storage_snapshot()`/`restore_storage()` served only Make Volume's undo and
are removed with it. A malformed entry (a length that is neither form) is
repaired to the short form: its header cannot be trusted, so it becomes a
floor of level 0.

### 3.2 What a map may hold

`tilemap_component::takes_structure(tileset)` replaces `volume()`: true
when the map may hold walls, ramps and upper levels, per this table (a map
already holding them keeps taking them):

| Map | Faces | Levels | Ramps |
|---|---|---|---|
| Orthogonal, `divisions()` 1 | all (floor, north, east, south, west, top) | any | yes |
| Orthogonal, `divisions()` above 1 (a detail map) | floor | 0 | no |
| Isometric, hex | floor | 0 | no |
| `TileSpriteComponent` | floor | 0 | no |

- A write the rules reject (`set_tiles`, `fill`, the tile tool, MCP
  `paint_tiles`, scripts) fails as a write of a non-default face to a
  planar map failed before: no change, an error. Reads of a face the map
  cannot hold return 0.
- `divisions()` still reads `"cell_divisions"` (spec 56 3.4). A map that
  holds a wall, ramp or upper level counts as `divisions()` 1 whatever its
  `"cell_divisions"` says, and warns once if that says otherwise. That is
  the "volume maps always use 1" rule of 56 3.4, now decided by the tiles.
- **Mirroring** (`"flip_x"`/`"flip_y"`) mirrors a map that holds floors only.
  A map that holds anything else ignores it with one warning, as volume maps
  do today.
- `has_structure()` (true when any face is not a level-0 floor) is the one
  query that replaces `volume()` where a consumer only needs to know whether
  walls exist (e.g. drawing bounds, `volume_rows_of()`).

### 3.3 Collision and navigation

The volume path becomes the only one:

- **Floor plane.** For each face of each chunk: floors of level `L` add
  `tilemap_chunk_collision(..., at)` to the world of slice `grid_level() +
  L`, walls add their strips, ramps add their guards to both of their
  levels' worlds (54 3.4). A flat map has only level-0 floors, so this gives
  exactly today's single world and the same polygons (same
  `tilemap_chunk_collision()` merge). `tilemap_collision_chunks()` and
  `tilemap_collision_revision()` stay, without a flag, as the level-0
  helpers of tile sprites and top-down occluders.
- **Vertical plane.** Every orthogonal map uses `tilemap_slice_collision()`,
  each row in the world of `row_slice(row)` (56 3.4). Its level-0 floors are
  the ground of each depth row. **Behaviour change:** today a flat map in a
  `Vertical` scene collides through the flat path in world 0, in its (x, y)
  plane. That is the old planar side-scroller meaning, which spec 56 section
  6 converted away, and none of the demo's vertical scenes has a flat map
  (both hold volume maps). Isometric and hex maps in a `Vertical` scene keep
  today's behaviour (world 0, floor-plane polygons) and warn once; they have
  no side view (56 "Not in scope").
- **Navigation** follows the same split: one `for_each_baked_tilemap()` body
  over faces, the vertical bake through `tilemap_slice_collision()`.
- **Occluders**: floor tiles' `occluder` property as today; wall runs for
  any map with walls (`tilemap_occluder.cpp`'s volume branch becomes
  unconditional on orthogonal maps).

### 3.4 Drawing and order

- **Floors are ground on every layer.** On `YSort` and `Axis` layers a
  map's floor faces are drawn before the layer's objects, as volume floors
  already are (53 3.6, `sort_order.cpp`). **Behaviour change:** a flat map's
  floor tiles no longer sort one by one among the objects. That per-tile
  sort was for the `Upright` planar maps that spec 56 3.5 moved to
  `TileSpriteComponent`; for a floor it can draw a tile over the feet of a
  character standing on it.
- **`"sort_per_tile"`** moves to `TileSpriteComponent`, its only meaningful
  user. On a `TilemapComponent` it is no longer a field and is ignored; spec 45's
  "sort a map as one unit" stays a tile sprite feature.
- **Walls, ramps and upper floors** draw and order as 53 3.5–3.6 and 54 3.3
  describe, for any map that has them. `volume_drawable()` (orthogonal,
  unrotated, positive scale) becomes a check on maps with structure only. A
  flat map keeps drawing on every grid.

### 3.5 Editor, MCP and scripts

- The Inspector loses "Make Volume" and its confirmation. The tile palette
  offers faces, levels and the ramp tool whenever the selected map's rules
  allow them (3.2), and stops writing `"volume"`.
  `tilemap_component::make_volume()` and its bison method are removed.
- The "Volume Tilemap" create template (`object_templates.cpp`) is removed;
  the plain "Tilemap" template takes walls.
- MCP `paint_tiles` accepts faces and levels on any map the rules allow. The
  `wrong_state` error "only a volume map has these faces" becomes "this map
  takes floors of level 0 only (isometric, hex or subdivided)". Tilemap
  descriptions lose `volume`; the `face` argument says which maps take it.
- Scripts lose the read-only `tilemap.volume` field (exposed by reflection,
  `ScriptReadOnly`); `docs/tilemaps.md` documents the rules.

## 4. Data flow

1. Load: a `"volume"` key on a `TilemapComponent` is ignored (spec 56's
   unknown-field path). Planar entries are read as level-0 floors.
2. Physics and navigation iterate faces; slices come from `grid_level()`
   and `row_slice()` (56 3.3–3.4).
3. Drawing sends floors first, then structure in 53's row order.
4. Writes create `[cx, cy, face, level, ids]` entries; a short entry read
   from an old file is saved as read until the content is resaved (6).

## 5. Public API contract

| Surface | Change |
|---|---|
| `TilemapComponent."volume"` | removed (ignored on load) |
| `TilemapComponent.make_volume()` | removed |
| `TilemapComponent."sort_per_tile"` | moved to `TileSpriteComponent` |
| `tilemap_component::volume()` | removed; `takes_structure()` and `has_structure()` replace it |
| `storage_snapshot()`, `restore_storage()` | removed (Make Volume's undo) |
| `tilemap_collision_chunks()`, `tilemap_collision_revision()` | kept as level-0 helpers (tile sprites, top-down occluders); no flag |
| `get_tile`/`set_tiles`/`erase`/`fill`/`bounds` | unchanged signatures; faces and levels accepted per 3.2 |
| MCP `paint_tiles`, tilemap descriptions | rules per 3.2 and 3.5 |
| Scripts | read-only `tilemap.volume` removed |
| Chunk storage | one entry format; the old short entry still reads |

Failure behaviour: a rejected face write is an error naming the rule; a
map with structure and `"cell_divisions"` above 1, or with a mirror, logs
once and is treated per 3.2.

## 6. Converting existing content

The demo scenes and prefabs are loaded and saved once (as in spec 56
section 6): `"volume"` and `TilemapComponent."sort_per_tile"` drop out, and
short chunk entries become long ones. The short-entry reader stays, so an
unconverted project still loads. A project whose flat maps sit on a
`YSort` layer under characters draws them as ground from now on (3.4).
Review its screenshots.

## 7. Design decisions

- **D1. Faces everywhere** rather than a flag. The flag duplicated what the
  tiles already say, and `set_field_command` could flip it without
  converting the storage (the palette does today, relying on the reader's
  tolerance).
- **D2. Rules from the grid and the cell.** Isometric/hex walls and
  subdivided walls have no design (53 and 56 only define orthogonal,
  whole-cell faces), so those maps are floor-only by construction rather
  than by a user setting.
- **D3. Floors are ground.** Spec 56 made upright tile art a separate
  component; what is left in a map is ground and walls, and ground draws
  under what stands on it. Rejected: keeping per-tile floor sorting for
  compatibility. Its only correct use (upright planar maps) no longer
  exists.
- **D4. Keep reading short entries** instead of a converter (spec 56 deleted
  its converters after one resave). The reader is four lines that already
  exist, and a converter would be more code.
- **D5. Vertical-plane flat maps use slice collision.** A flat floor in a
  side-scroller is the ground of its depth rows (55 3.4), not a top-down
  plane. Rejected: keeping the flat path in world 0, the planar
  side-scroller model 56 removed.

## 8. Constraints and invariants

- No `volume()` call or `"volume"` field remains outside the load path.
- A flat orthogonal map in a floor-plane scene produces the same collision
  polygons, navigation cells, occluders and floor drawing as before (only
  its order relative to objects on sorted layers changes, 3.4).
- Isometric and hex maps behave as before in every system.
- Rendering changes land on `sdl3_gpu`, `sdl3_gl` and the GLES profile.
- Linux, MSYS2, MSVC and `wasm` builds stay green.

## 9. Integration boundaries

Depends on 56 (grid, slices, `row_slice()`), 53/54/55 (faces, levels, ramps,
vertical collision), 30 and 45 (storage, pages, mirroring, sort per tile),
11 and 17 (worlds, nav bake), 50 (tile occluders), 22 (MCP tilemap tools),
23 (script API). When this lands, the `DESIGN.md` files of 30, 45 and 53
lose `"volume"` and planar entries, 45 moves `"sort_per_tile"` to tile
sprites, and spec 56's section 11 item closes. No bison or wish change
expected.

## 10. Testing

- Storage: a short entry reads as level-0 floor; saving writes the long
  form; round trip of a map with floors, walls, ramps and pages.
- Rules: isometric, hex, subdivided and tile-sprite maps reject walls,
  levels and ramps; an orthogonal map at divisions 1 accepts them; a map
  with walls ignores `"cell_divisions"` 2 and a mirror, warning once.
- Collision parity: a flat orthogonal map's floor-plane polygons and world
  are identical before and after (golden polygons from today's
  `tilemap_chunk_collision()`); a flat map in a `Vertical` scene collides by
  depth row.
- Navigation parity on the demo's top-down tilemap scenes: same walkable
  cells.
- Order: on a `YSort` layer a character standing on a floor tile is drawn
  over it; screenshots of the demo tilemap scenes on both backends, unchanged
  except for that case.
- Editor: painting a wall on a flat orthogonal map works with no
  conversion step, and undo restores the map; MCP `paint_tiles` faces on
  flat and on hex maps (error).
