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
    const tilemap_component& map, const tileset_asset& tileset, tile_coord chunk);

} // namespace bdg::genie
