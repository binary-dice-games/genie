// MIT License © 2026 Binary Dice Games
/**
 * @file volume_convert.hpp
 * @brief Converts an old planar side-scroller (a scene saved with
 *        `"nav_mode": "Sideview"` before every scene was the 3D grid) into a
 *        scene played in the vertical plane (spec/56_scene_grid/DESIGN.md
 *        sections 3.6 and 6; spec/55_side_view/DESIGN.md section 4).
 */
#pragma once

#include <functional>

namespace bdg::genie {

class scene;
class tilemap_component;
class tileset_asset;

/// @brief Returns a map's tileset, or null when it cannot be loaded.
using tileset_lookup = std::function<const tileset_asset*(const tilemap_component&)>;

/**
 * @brief Converts the planar side-scroller @p sc in place.
 *
 * An object at `(x, y, z)` moves to `(x, 0, z - y)`; a tile `(cx, cy)`
 * becomes the facing (`south`) face of block `(cx, 0, -cy - 1)` of a volume
 * map; cameras look from the side, and `"physics_plane"` becomes
 * `Vertical`. `"cell_size"` becomes the cell height of the first tilemap
 * (kept without one). The drawing and the physics of the converted scene
 * match the planar one; tile sprites move with their poses like any object.
 *
 * @param tileset_of  Resolves a map's tileset for its cell size; may be
 *        empty or return null (the map's authored cell is used then).
 * @return false, changing nothing, if @p sc holds a tilemap that is not
 *         orthogonal.
 */
bool convert_side_scroller(scene& sc, const tileset_lookup& tileset_of = {});

} // namespace bdg::genie
