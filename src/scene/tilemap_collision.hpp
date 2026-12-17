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

#include <cstdint>
#include <functional>
#include <vector>

namespace bdg::genie {

class tilemap_component;
class tileset_asset;

/// @brief One convex polygon in the tilemap's local space, clockwise in
///        screen terms (+y down), at most 8 points.
using collision_polygon = std::vector<vec2>;

/**
 * @brief The merged collision polygons of chunk @p chunk:
 *        - orthogonal `Full` cells merged greedily into rectangles (row
 *          runs, then runs with the same span on consecutive rows);
 *        - orthogonal `RampLeft`/`RampRight` cells as trapezoids under
 *          their `ramp_heights` line, a row's consecutive ramps merged when
 *          their surface continues (same direction and slope, matching
 *          height at the shared edge);
 *        - isometric `Full` cells merged along each row into
 *          parallelograms;
 *        - hexagonal `Full` cells as one hexagon each.
 *        On isometric and hexagonal grids ramps count as `Full`.
 * @param tileset  Must be loaded.
 */
std::vector<collision_polygon> tilemap_chunk_collision(
    const tilemap_component& map, const tileset_asset& tileset, tile_coord chunk,
    const std::function<bool(int32_t tile_id)>& include = {});

/// @brief The occluders of one tilemap chunk, in the tilemap's local space.
struct tile_occluder_outline {
  /// `Full` tiles merged into the outlines of their blobs: outer loops
  /// clockwise on screen, holes counter-clockwise. One shape (one polygon
  /// id): the loops must keep their orientation.
  std::vector<collision_polygon> loops;
  /// The collision polygons of `Collision` tiles; each its own convex shape.
  std::vector<collision_polygon> shapes;
};

/**
 * @brief The light occluders of chunk @p chunk (spec/50_light_occlusion
 *        DESIGN 3.2): the tiles whose `occluder` property is `Full` with
 *        shared cell edges cancelled and collinear edges merged, plus the
 *        collision polygons of `Collision` tiles.
 */
tile_occluder_outline tilemap_chunk_occluders(
    const tilemap_component& map, const tileset_asset& tileset, tile_coord chunk);

} // namespace bdg::genie
