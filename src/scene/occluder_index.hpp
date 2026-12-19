// MIT License © 2026 Binary Dice Games
/**
 * @file occluder_index.hpp
 * @brief Collects the occluder edges of a layer for a light
 *        (spec/50_light_occlusion/DESIGN.md section 3.6).
 *
 * There is no persistent index: the layer's component index already finds
 * every `OccluderComponent` and `TilemapComponent` in O(matches), tile
 * outlines are cached per chunk, and the renderer skips rebuilding a light's
 * row when the hash of its edges is unchanged. See PLAN step 2.
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/render/occlusion_map.hpp"

#include <vector>

namespace bdg::genie {

class layer;

/**
 * @brief Appends, in world space, the edges of every enabled occluder of
 *        @p lyr whose shape's bounds intersect @p bounds.
 *
 * Shapes are appended whole (the "light inside" test needs closed loops) and
 * get consecutive polygon ids from @p first_polygon_id.
 * @return The next unused polygon id.
 */
int gather_occluder_edges(layer& lyr, const rect& bounds, std::vector<occlusion::edge>& out, int first_polygon_id = 1);

/**
 * @brief The side-view counterpart of `gather_occluder_edges()`: the edges,
 *        in the vertical plane (x, -height) moved by @p offset, of the
 *        occluding faces that volume tilemaps of @p lyr have in the depth row
 *        @p row (rows @p level_height deep). Other rows never occlude
 *        (spec/55_side_view/DESIGN.md section 3.6).
 * @return The next unused polygon id.
 */
int gather_slice_occluder_edges(layer& lyr, int32_t row, float level_height, vec2 offset, const rect& bounds,
    std::vector<occlusion::edge>& out, int first_polygon_id = 1);

/**
 * @brief Cheap test whether anything of @p lyr can occlude: an enabled
 *        `OccluderComponent`, or a tilemap with occlusion on whose tileset
 *        (already resolved) has occluder tiles. When false, edge gathering
 *        and row building can be skipped
 *        (spec/52_visibility/DESIGN.md section 3.9).
 */
bool layer_has_occluders(layer& lyr);

/// @brief FNV-1a hash over the edge data, a cheap "did the occluders this
///        light sees change" key for the row cache.
uint64_t hash_edges(const std::vector<occlusion::edge>& edges);

} // namespace bdg::genie
