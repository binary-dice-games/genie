# 51_tileset_editor — editing tile properties in the Inspector

Builds on [../30_tilemaps/DESIGN.md](../30_tilemaps/DESIGN.md) (tilesets,
properties, the `tileset` toolchain of section 5.6) and
[../09_editor/DESIGN.md](../09_editor/DESIGN.md) ("Asset settings": `.meta`
edits as undoable commands, `pending_bakes`). Reverses 30's section 6.3
("No tileset editor") for tile properties only.

## 1. Purpose / Scope

Selecting a `.tileset` in the Assets panel shows a **Tiles** section in the
Inspector: the tileset's terrains, transitions, loose tiles and stamps as
thumbnails, with a brush that paints tile properties (`collision`,
`ramp_heights`, `nav_cost`, `occluder`, custom ones) and tile `weight`, on
single tiles or whole groups.

Out of scope here (section 6): changing the tileset's structure (groups,
corners, which tiles exist).

### Files

| Path | Role |
|---|---|
| `src/editor/tileset_meta.{hpp,cpp}` | Pure `.meta` edits, the preview (`apply_meta`), property resolution, `make_tileset_meta_command()`. |
| `src/imgui/tileset_editor.{hpp,cpp}` | The `TilesetEditor` element: brush, overlays, painting, selected-tile details. |
| `src/editor/inspector_window.cpp` | `build_tileset_section()` for the `TilesetAsset` selection. |

## 2. Decisions

1. **Edits go into the generator `.meta`; the generator stays the source.**
   30 section 5.6 rejected a hand-edit layer because structural edits (moved
   corners, removed tiles) cannot be replayed once images change. Property
   edits can: tile ids are hashes of group and image names, and the `.meta`
   already has `"tiles"` overrides by image name and `"properties"` on
   terrains and stamps. Painting writes exactly those keys, so a rebake
   replays them and new images still appear. Rejected: switching the tileset
   to the `tileset_definition` JSON on the first edit (the old Tileset
   panel), which abandons the generator.
2. **An override replaces a tile's properties wholesale** (the toolchain's
   `apply_overrides()`). An edit therefore writes the tile's complete own map
   (including values a stamp's `row_properties` gave it), and clearing the
   last value writes `{}` so the generator's value is replaced rather than
   restored. "Clearing" a weight writes `1`, for the same reason.
3. **Edits are not baked on the spot** (spec 09: baking is slow; the Assets
   panel rebuilds). The editor shows them anyway: `apply_meta()` patches the
   serialized baked definition with the `.meta`'s overrides and parses it
   back, so values get the parser's typing and validation, and it is what a
   rebake yields.
4. **One stroke is one undo step**: `execute(cmd, merge_id)` with a fresh
   merge id per press and `set_asset_files_command::try_merge()` (same
   setting).
5. **The editor's UI state lives outside the widget node** (a map keyed by
   session and tileset path): every command sends `on_editor_scene_changed`,
   which rebuilds the Inspector's widgets, so node state would be lost
   after each paint.
6. **Resolution is shared in meaning, not in code**: `resolve_property()`
   repeats `tileset_asset::property()` on a bare definition (the preview is
   not an asset). A test pins the order tile → group → majority corner
   group → default.

7. **Two write paths by source** (`tileset_meta::classify()`):
   *Generated* as in 1; *Definition* and *Unsourced* (a baked file with no
   `.meta`, e.g. from a package) edit the definition itself
   (`apply_edit()`), write `<name>.tileset.json` and rebake at once
   (`save_tileset_source()`, which creates the `.meta` on the first edit).
   They bake immediately because `pending_bakes` tracks the `.meta` text,
   which a JSON edit does not change. Undo rewrites the previous definition;
   the created `.meta` stays and points at it.
8. **The view reloads on `history_serial()`**, not just file times: an undo
   inside one timestamp tick otherwise left a stale preview.

## 3. UI

A row of tool buttons (one per property, then weight, then an eraser), each
drawn like its overlay; the tool's value; Tiles / Whole groups; a group filter
and tile size; then the tiles. Only the selected tool's overlay is drawn
(collision red/orange/green cells, occluder yellow, nav cost tint and `xN`,
weight `w N`, other values as text), and a dot marks a tile's own value.
Left mouse paints, right mouse or the eraser clears; hovering shows resolved
values; group headers paint the group. The selected tile's properties are
listed below with their source and a clear button.

## 4. Constraints

- A tileset is read-only only when the project has no source folder (a
  player build) or its `.meta` is of another toolchain.
- Hex and isometric cells draw their own outline in overlays
  (`tile_grid::cell_polygon`).
- `weight` has no group form; group painting ignores it.

## 5. Testing

`src/editor/tests/test_tileset_meta.cpp`: overrides by image name, retained
own properties, clearing, float formatting, weights, group entries,
`apply_meta` equal to a rebake for the covered keys, invalid edits rejected,
resolution order.

## 6. Future work

Ordered by value:

1. **Validation panel**: terrain pairs with no transition tiles, incomplete
   Wang sets (which corner patterns are missing), animated tiles whose frames
   differ in size, tiles with `Sprite` collision but no collider in the atlas,
   unused images in the atlas directory.
2. **Edit the collision shape**: ramp heights by dragging the slope's ends in
   the thumbnail; per-tile polygon collision (30 section 11).
3. **Copy and paste properties** between tiles; a "paint the same value as
   this tile" picker; multi-select with a rectangle.
4. **Live preview**: a small tilemap that uses the brush tile (collision and
   occluder visible with the scene's light), and a "Test" button that places
   a ball.
5. **Custom property definitions** (name, type, default, key choices) edited
   in the Inspector instead of the `.meta`; key properties with declared
   options so any key gets a combo.
6. **Tile and group management**: rename and recolor groups, set stamp
   anchors and variant weights, reorder the palette.
7. **Bake on edit** for small tilesets, so collision changes are visible in
   a running scene without the rebuild step.
8. **MCP tools** (`paint_tileset_property`, `list_tileset_tiles`) so agents
   can set collision on a tileset as they can paint a map.
