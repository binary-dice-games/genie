// MIT License © 2026 Binary Dice Games
/**
 * @file tile_autotile.hpp
 * @brief Terrain painting with corner-based transitions, bucket fill and
 *        stamp placement on a tilemap (spec/30_tilemaps/DESIGN.md section
 *        4.3). Pure functions over a `tilemap_component` and its
 *        `tileset_asset`: they compute the cells to write, and the caller
 *        applies them with `tilemap_component::set_tiles()` (or
 *        `apply_paint()`), so the editor can also preview a result.
 */
#pragma once

#include "src/assets/tileset_asset.hpp"
#include "src/math/tile_grid.hpp"
#include "src/math/view_2d.hpp"
#include "src/scene/tilemap_component.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace bdg::genie {

/// @brief Cells to write and the ids to write there (only cells whose id
///        changes), plus cells that got a best-match tile because no tile
///        has their exact corners.
struct paint_result {
  std::vector<tile_coord> cells;
  std::vector<int32_t> ids;
  std::vector<tile_coord> unresolved;
};

/// @brief An intact stamp on the map: every non-zero cell of variant
///        `variant` of stamp group `group`, laid out from `origin`.
struct stamp_instance {
  int32_t group = 0;
  int32_t variant = 0;
  tile_coord origin;
};

/// @brief A rectangle `{col, row, cols, rows}` of a stamp's layout; the
///        default (zero size) means the whole stamp.
using stamp_region = std::array<int32_t, 4>;

/// @brief @p group cut down to @p region (clamped to the stamp): the size,
///        every variant, and the anchor at the bottom-left of the region.
///        Returns @p group unchanged for an empty region, or one outside it.
tile_group crop_stamp(const tile_group& group, const stamp_region& region);

/// @brief How many rings of neighbouring cells transition propagation may
///        change (DESIGN 4.3 step 3).
inline constexpr int kMaxTransitionRings = 8;

/// @brief Deterministic `[0, 1)` value for cell @p c and @p seed, so
///        repainting a cell picks the same variant.
float tile_random(tile_coord c, int32_t seed, uint32_t salt = 0);

/// @brief Weighted pick among @p candidates using `tile_random(c, seed)`;
///        zero-weight candidates are never chosen.
/// @return The chosen id, or 0 if no candidate has a positive weight.
int32_t pick_weighted(const std::vector<tile_candidate>& candidates, tile_coord c, int32_t seed);

/// @brief @p variant of stamp or building @p group if it has it, else one picked
///        by weight for @p cell and @p seed.
int32_t pick_variant(const tile_group& group, int32_t variant, tile_coord cell, int32_t seed);

/**
 * @brief Paints terrain group @p group over @p cells (DESIGN 4.3): sets
 *        every vertex of the painted cells to @p group, propagates
 *        intermediate groups outward (at most `kMaxTransitionRings` rings)
 *        where neighbouring vertices have no transition with it, and
 *        resolves every affected cell to a weighted-random tile with
 *        matching corners (a best match, reported in `unresolved`, when
 *        none exists). Empty neighbouring cells stay empty; stamp pieces
 *        outside @p cells are left untouched.
 * @return The cells to change. Empty if @p group is not a terrain group.
 */
paint_result paint_terrain(const tilemap_component& map, const tileset_asset& tileset,
    const std::vector<tile_coord>& cells, int32_t group, int32_t seed);

/**
 * @brief `paint_terrain()` on a vertical plane of a volume map (spec/55_side_view
 *        DESIGN section 4): transitions between neighbouring faces in x and z.
 * @param cells    Plane cells to paint: x is the column, y the level (up).
 * @param face_of  The block cell and face holding the plane cell it is given.
 * @return The plane cells to change (x: column, y: level) and their ids.
 */
paint_result paint_plane_terrain(const tilemap_component& map, const tileset_asset& tileset,
    const std::vector<tile_coord>& cells, int32_t group, int32_t seed,
    const std::function<std::pair<tile_coord, face_ref>(tile_coord)>& face_of);

/**
 * @brief Clears @p cells. With @p whole_stamps, a cell of an intact stamp
 *        clears every cell of that stamp. Neighbouring tiles keep their
 *        tiles (their corners at the cleared vertices become unknown).
 */
paint_result erase_cells(const tilemap_component& map, const tileset_asset& tileset,
    const std::vector<tile_coord>& cells, bool whole_stamps);

/**
 * @brief The connected region (`tile_grid::neighbours()`) of cells around
 *        @p start that match @p start: the same exact tile with @p exact,
 *        else the same group (terrain or stamp), transition tiles by their
 *        id, empty cells together. Bounded by the map's used bounds grown
 *        by one chunk.
 */
std::vector<tile_coord> fill_region(const tilemap_component& map, const tileset_asset& tileset, tile_coord start,
    bool exact);

/**
 * @brief Places stamp group @p group with its anchor at @p cell (DESIGN
 *        4.3): variant @p variant, or a weighted-random one for -1. Cells
 *        whose layout entry is 0 keep their tiles. With a @p region, only
 *        that part of the layout is placed (`crop_stamp()`).
 * @return The cells to change. Empty if @p group is not a stamp group, has
 *         no variants, or is a block (`place_wall_stamp()`).
 */
paint_result place_stamp(const tilemap_component& map, const tileset_asset& tileset, tile_coord cell,
    int32_t group, int32_t variant, int32_t seed, const stamp_region& region = {});

/// @brief The origin cell @p place_stamp would use for anchor cell
///        @p cell.
tile_coord stamp_origin(const tile_group& group, tile_coord cell);

/// @brief The intact stamp covering @p cell, if any.
std::optional<stamp_instance> find_intact_stamp(
    const tilemap_component& map, const tileset_asset& tileset, tile_coord cell);

/// @brief Writes @p result into @p map. @return The previous ids.
std::vector<int32_t> apply_paint(tilemap_component& map, const paint_result& result);

// ── Painting walls (spec/53_view_directions/DESIGN.md section 4) ─────────────

/// @brief One face to write; 0 erases.
struct wall_write {
  tile_coord cell;
  face_ref at;
  int32_t value = 0;
};

/// @brief The face a brush over cell @p hovered paints in a view looking
///        @p heading: the one turned toward the viewer.
tile_edge wall_slot(tile_coord hovered, view_heading heading);

/// @brief One cell to the screen's right along the walls of that view.
tile_coord wall_run_step(view_heading heading);

/// @brief Where the piece at @p col, @p row of block stamp @p block's layout
///        goes when the block's north-west cell is @p origin and it stands on
///        @p level (spec/62_glb_import/DESIGN.md section 5).
/// @return The face, with value 0; nullopt for the layout's faceless corner,
///         a cell outside it, or a stamp that is no block.
std::optional<wall_write> block_placement(
    const tile_group& block, int32_t col, int32_t row, tile_coord origin, int32_t level);

/// @brief Every piece of the block the tile at @p cell, @p at belongs to.
///        Empty if it belongs to none or the block is not whole any more.
std::vector<wall_write> find_block(
    const tilemap_component& map, const tileset_asset& ts, tile_coord cell, face_ref at);

/// @brief Every piece of the whole block of group @p group that stands on
///        @p level and covers @p cell; empty if there is none.
std::vector<wall_write> find_block_over(
    const tilemap_component& map, const tileset_asset& ts, tile_coord cell, int32_t group, int32_t level);

/// @brief @p erased plus the other pieces of every whole block they touch.
std::vector<wall_write> with_whole_blocks(
    const tilemap_component& map, const tileset_asset& ts, std::vector<wall_write> erased);

/// @brief Stamp group @p group (or its @p region) as a wall: its columns
///        along the run starting at the slot of @p hovered minus the anchor,
///        its bottom row on @p level and each row above on the next level.
///        @p variant -1 picks one by weight. Empty layout cells are skipped.
///        A block stamp covers its faces whatever the @p heading, its anchor
///        cell on @p hovered and its bottom on @p level.
std::vector<wall_write> place_wall_stamp(const tileset_asset& ts, tile_coord hovered, view_heading heading,
    int32_t group, int32_t variant, int32_t seed, const stamp_region& region = {}, int32_t level = 0);

/// @brief Clears the slot under @p hovered: every level of it from @p level
///        up, or with @p bottom_only @p level alone.
std::vector<wall_write> erase_wall(
    const tilemap_component& map, tile_coord hovered, view_heading heading, bool bottom_only, int32_t level = 0);

} // namespace bdg::genie
