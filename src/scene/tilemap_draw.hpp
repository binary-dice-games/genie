// MIT License © 2026 Binary Dice Games
/**
 * @file tilemap_draw.hpp
 * @brief Geometry shared by drawing and picking tilemaps
 *        (spec/30_tilemaps/DESIGN.md sections 4.2, 4.4 and 6.5): the
 *        quad-tree chunk entries, their expansion into sort entries, tile
 *        image rectangles, animation frames and visible-tile culling.
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/math/tile_grid.hpp"
#include "src/scene/layer.hpp"

#include <array>
#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

class asset_manager;
class atlas_asset;
class tilemap_component;
class tileset_asset;
struct tile_def;

/// @brief The visible chunks of each tilemap object of one layer, as found
///        by `expand_tilemap_cells()`.
using tilemap_visibility = std::unordered_map<object*, std::vector<tile_coord>>;

/// @brief World AABB of chunk @p chunk of @p map, grown by the map's
///        recorded overhang: what the layer's quad tree indexes.
rect tilemap_chunk_world_rect(const tilemap_component& map, tile_coord chunk);

/**
 * @brief Resolves every tilemap's tileset and atlas on @p lyr through
 *        @p manager, records their geometry (`tilemap_component::
 *        update_geometry()`), and marks a tilemap dirty in the quad tree
 *        when its tileset/atlas identity, revision or load state changed.
 *        Call once per layer before querying it.
 */
void sync_tilemap_geometry(layer& lyr, asset_manager& manager);

/**
 * @brief Replaces the `kTilemapChunkCell` entries of a layer query result
 *        with sort entries (DESIGN 4.4): one `kTilemapCell` per tilemap on
 *        `Index`/`Depth` layers (and for a map with `"sort_per_tile"` off),
 *        one `kTilemapTileCell` per visible non-empty tile on `YSort`/`Axis`
 *        layers (tiles whose image rect
 *        misses @p visible_world are dropped). The chunks found per object
 *        go to @p visibility.
 */
void expand_tilemap_cells(
    layer& lyr, std::vector<mesh_cell_ref>& cells, const rect& visible_world, tilemap_visibility& visibility);

/// @brief Local-space rectangle tile image @p image_px (atlas pixels)
///        covers at cell @p c (DESIGN 6.5): scaled by
///        `cell_size / tile_size`, anchored at the cell bounding box's
///        bottom-left (orthogonal) or bottom-centre (isometric, hex).
rect tile_image_rect(const tile_grid& grid, vec2 tile_size, tile_coord c, vec2 image_px);

/// @brief The atlas image to draw for @p tile at @p time_seconds: a frame
///        of its `"animation"` (`floor(t * frame_rate) mod n`, or clamped to
///        the last frame without @p loop), else its `"image"`.
const std::string& tile_frame_image(
    const tile_def& tile, const atlas_asset& atlas, double time_seconds, bool loop = true);

/// @brief One tile to draw: its cell, id, image and local-space rect.
struct tile_draw {
  tile_coord cell;
  int32_t tile_id = 0;
  const std::string* image = nullptr;
  rect local;
};

/// @brief Non-empty tiles of @p chunks whose image rect, transformed to
///        world space, overlaps @p visible_world, in
///        `tile_grid::render_order()`. Requires the map's tileset and
///        atlas to be loaded (returns nothing otherwise). Frames follow the
///        map's `playback_time()` when set, else @p time_seconds, the session
///        clock; reversed when the map is mirrored upside down.
std::vector<tile_draw> visible_tiles(const tilemap_component& map, const std::vector<tile_coord>& chunks,
    const rect& visible_world, double time_seconds);

/// @brief The tile drawn at @p cell (for per-tile sort entries), or
///        nothing if the cell is empty or its tileset/atlas is not loaded.
std::vector<tile_draw> tile_at(const tilemap_component& map, tile_coord cell, double time_seconds);

/// @brief How many cells below @p cell the floor of the tile standing there
///        is, under fake perspective (spec/49 DESIGN 3.4): within one stamp,
///        a piece with another piece of the same stamp directly below it is
///        stacked in z (it stands where the pieces below stand), while a
///        piece with nothing below it stands on its own cell. 0 for every
///        other tile, for non-orthogonal grids and for mirrored maps.
int tile_stack_rows(const tilemap_component& map, tile_coord cell);
/// @overload With an explicit @p tileset (the map's own when null).
int tile_stack_rows(const tilemap_component& map, const tileset_asset* tileset, tile_coord cell);

/// @brief Local y of the floor line the tile at @p cell stands on: the bottom
///        edge of its cell (the top one when mirrored upside down), moved
///        down by `tile_stack_rows()` cells.
float tile_floor_y(const tilemap_component& map, tile_coord cell);

/// @brief World sort point of the tile at @p cell: its cell's bounding-box
///        bottom-centre plus the tile's `sort_offset` property (DESIGN 4.4).
vec2 tile_sort_point(const tilemap_component& map, tile_coord cell);

} // namespace bdg::genie
