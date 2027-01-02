// MIT License © 2026 Binary Dice Games
/**
 * @file tilemap_collision.hpp
 * @brief Collision polygons of a tilemap chunk from its tiles' `collision`
 *        properties (spec/30_tilemaps/DESIGN.md section 5.3), shared by
 *        `physics_manager` (static Box2D shapes) and `nav_manager::bake()`
 *        (blocked cells).
 */
#pragma once

#include "src/math/tile_grid.hpp"
#include "src/math/vec2.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace bdg::genie {

class tilemap_component;
struct block_ref;
struct block_shape;
struct face_ref;
class tileset_asset;

/// @brief One convex polygon in the tilemap's local space, clockwise in
///        screen terms (+y down), at most 8 points.
using collision_polygon = std::vector<vec2>;

/**
 * @brief The merged collision polygons of chunk @p chunk:
 *        - `Full` cells merged greedily into rectangles (row
 *          runs, then runs with the same span on consecutive rows);
 *        - `RampLeft`/`RampRight` cells as trapezoids under
 *          their `ramp_heights` line, a row's consecutive ramps merged when
 *          their surface continues (same direction and slope, matching
 *          height at the shared edge).
 * @param tileset  Must be loaded.
 */
std::vector<collision_polygon> tilemap_chunk_collision(
    const tilemap_component& map, const tileset_asset& tileset, tile_coord chunk,
    const std::function<bool(int32_t tile_id)>& include = {});

/// @brief `tilemap_chunk_collision()` of the tiles of face and level @p at
///        (upper floors and ramps, spec/54_tilemap_levels
///        DESIGN 3.4).
std::vector<collision_polygon> tilemap_chunk_collision(const tilemap_component& map,
    const tileset_asset& tileset, tile_coord chunk, const std::function<bool(int32_t tile_id)>& include,
    const face_ref& at);

/**
 * @brief The solid strips of chunk @p chunk's wall faces on @p level, in the
 *        tilemap's local space (spec/53_view_directions/DESIGN.md section
 *        3.7): each face whose tile's `collision` is not `None`, centred on
 *        its grid line and `"wall_thickness"` world units wide, collinear
 *        runs merged. Empty for a map without walls or a non-orthogonal one.
 * @param tileset  Must be loaded.
 * @param grow     World units added on every side (a navigation agent's
 *                 radius).
 */
std::vector<collision_polygon> tilemap_chunk_wall_collision(const tilemap_component& map,
    const tileset_asset& tileset, tile_coord chunk, float grow = 0.0f, int32_t level = 0);

/**
 * @brief The side guards of chunk @p chunk's ramps on @p level
 *        (spec/54_tilemap_levels/DESIGN.md section 3.4): a `"wall_thickness"`
 *        strip along each side of a ramp cell that does not continue into a
 *        cell of a ramp with the same direction and level. Both ends stay
 *        open. They collide on @p level and the level above. Empty for a
 *        map without ramps or a non-orthogonal one.
 * @param tileset  Must be loaded.
 */
std::vector<collision_polygon> tilemap_chunk_ramp_guards(
    const tilemap_component& map, const tileset_asset& tileset, tile_coord chunk, int32_t level);

/**
 * @brief One cell-sized box per ramp cell of chunk @p chunk on @p level
 *        (spec/54_tilemap_levels/DESIGN.md section 3.4): a ramp is a solid
 *        block, on @p level and the level above, for bodies without a
 *        `FloorAgentComponent`, which cannot climb it. Empty for a map
 *        without ramps.
 * @param tileset  Must be loaded.
 */
std::vector<collision_polygon> tilemap_chunk_ramp_blocks(
    const tilemap_component& map, const tileset_asset& tileset, tile_coord chunk, int32_t level);

/// @brief What a block of a map stands on in the floor plane.
struct block_footprint {
  collision_polygon polygon;
  /// The shape in @p cell; for merged whole blocks, the cube.
  const block_shape* shape = nullptr;
  tile_coord cell;
};

/// @brief The footprints of the solid blocks of chunk @p chunk on @p level
///        (spec/71_block_shapes DESIGN 6), whole ones merged into rectangles.
///        Thin walls and Ramps are not among them: `tilemap_chunk_wall_collision()`
///        and the ramp functions have those.
/// @param tileset  As returned by `collision_tileset()`.
std::vector<block_footprint> tilemap_chunk_block_collision(
    const tilemap_component& map, const tileset_asset& tileset, tile_coord chunk, int32_t level);

/// @brief What a building stands on, on one of its levels, in the floor plane.
struct building_footprint {
  collision_polygon polygon;
  int32_t level = 0;
};

/// @brief The solid parts of the buildings anchored in chunk @p chunk, as
///        rectangles on every level they cover (spec/75_buildings/DESIGN.md
///        section 5). They may reach past the chunk.
std::vector<building_footprint> tilemap_chunk_building_collision(
    const tilemap_component& map, const tileset_asset& tileset, tile_coord chunk);

/// @brief Whether the block in @p cell, no thin wall nor Ramp, is solid. False
///        without one.
bool tilemap_block_solid(const tilemap_component& map, const tileset_asset* tileset, tile_coord cell, int32_t level);

/// @brief @p tileset if it is loaded; an empty one for a map that names none
///        but holds blocks, which collide by their shapes alone; else null.
const tileset_asset* collision_tileset(const tilemap_component& map, const tileset_asset* tileset);

/// @brief A run of side faces on one grid line of a chunk.
struct wall_line_run {
  bool along_x = true; ///< An east-west line (north and south faces).
  int32_t line = 0;    ///< Grid line within the chunk, 0..16.
  int32_t start = 0;   ///< First cell along it, within the chunk.
  int32_t end = 0;     ///< One past the last.
};

/// @brief The runs of side faces on @p level of chunk @p chunk whose tile
///        satisfies @p solid; back-to-back faces make one run. Tiles on the
///        slots of a block that is no thin wall make none.
/// @param by_block  Decides for the walls of a cell with a thin wall entry
///                  instead of the tile; nothing leaves it to the tile.
std::vector<wall_line_run> tilemap_wall_runs(const tilemap_component& map, tile_coord chunk,
    const std::function<bool(int32_t tile_id)>& solid, int32_t level,
    const std::function<std::optional<bool>(const block_ref&)>& by_block);

/// @brief The chunks of the active page holding tiles that can collide: the
///        level-0 floor and wall chunks (top-down occluders, tile sprites).
std::vector<tile_coord> tilemap_collision_chunks(const tilemap_component& map);

/// @brief Changes when any surface `tilemap_collision_chunks()` covers at
///        @p chunk changes.
uint64_t tilemap_collision_revision(const tilemap_component& map, tile_coord chunk);

/// @brief The chunks of the active page holding tiles on any face and level
///        (per-level physics, spec/54_tilemap_levels DESIGN 3.4).
std::vector<tile_coord> tilemap_level_collision_chunks(const tilemap_component& map);

/// @brief Changes when any face or level at @p chunk changes, or a ramp in a
///        chunk beside it (its side guards look across the chunk edge).
uint64_t tilemap_level_collision_revision(const tilemap_component& map, tile_coord chunk);

/// @brief The collision of one depth row of an orthogonal map in the vertical
///        plane, in the map's local x and height (y down: level L spans
///        `[-(L+1), -L]` cells).
struct slice_collision {
  int32_t row = 0; ///< The cell row (depth).
  std::vector<collision_polygon> polygons;  ///< Filled cells (and ramps).
  std::vector<collision_polygon> platforms; ///< `floor` faces.
  std::vector<collision_polygon> one_way;   ///< Platforms of `"one_way"` tiles.
  std::vector<collision_polygon> walls;     ///< `east` and `west` faces.
};

/**
 * @brief The collision of an orthogonal map played in the vertical plane
 *        (spec/55_side_view/DESIGN.md section 3.4), row by row: a `north` or
 *        `south` face fills its cell in (x, z), by its tile's `collision`
 *        (ramps included); a `floor` face is a platform, its top on the
 *        face, and an `east` or `west` face a wall centred on it, each
 *        `"wall_thickness"` wide. A `north` or `south` face of a `"one_way"`
 *        tile is a platform along the top of its cell (`Full`) or the
 *        tile's own shape (`Sprite`); ramps ignore the property.
 * @param tileset  Must be loaded.
 */
std::vector<slice_collision> tilemap_slice_collision(const tilemap_component& map, const tileset_asset& tileset);

/// @brief The occluders of one tilemap chunk, in the tilemap's local space.
struct tile_occluder_outline {
  /// `Full` tiles merged into the outlines of their blobs: outer loops
  /// clockwise on screen, holes counter-clockwise. One shape (one polygon
  /// id): the loops must keep their orientation.
  std::vector<collision_polygon> loops;
  /// The collision polygons of `Collision` tiles; each its own convex shape.
  std::vector<collision_polygon> shapes;
  /// Wall faces of a map whose tile's `occluder` is not
  /// `None`, as open segments, collinear runs merged.
  std::vector<std::array<vec2, 2>> walls;
};

/**
 * @brief The light occluders of chunk @p chunk (spec/50_light_occlusion
 *        DESIGN 3.2): the tiles whose `occluder` property is `Full` with
 *        shared cell edges cancelled and collinear edges merged, plus the
 *        collision polygons of `Collision` tiles.
 * @param level  The map's level to outline: its floor tiles, walls and blocks.
 */
tile_occluder_outline tilemap_chunk_occluders(
    const tilemap_component& map, const tileset_asset& tileset, tile_coord chunk, int32_t level = 0);

/// @brief The chunks with something on @p level of the active page, and a stamp
///        for each that changes when any of it does.
std::vector<std::pair<tile_coord, uint64_t>> tilemap_occluder_chunks(const tilemap_component& map, int32_t level);

/// @brief The light occluders of one depth row of an orthogonal map in the
///        vertical plane, in the coordinates of `tilemap_slice_collision()`.
struct slice_occluders {
  int32_t row = 0; ///< The cell row (depth).
  std::vector<tile_occluder_outline> outlines;
};

/**
 * @brief The occluding `north` and `south` faces of an orthogonal map, row by
 *        row, as `tilemap_chunk_occluders()` outlines a floor of them
 *        (spec/55_side_view/DESIGN.md section 3.6).
 * @param tileset  Must be loaded.
 */
std::vector<slice_occluders> tilemap_slice_occluders(const tilemap_component& map, const tileset_asset& tileset);

} // namespace bdg::genie
