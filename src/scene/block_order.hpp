// MIT License © 2026 Binary Dice Games
/**
 * @file block_order.hpp
 * @brief Draw order of a map that holds blocks: its floors, walls and blocks by
 *        cell, and every object tied to the ones its card meets
 *        (spec/71_block_shapes/DESIGN.md sections 4.1 and 4.2).
 */
#pragma once

#include "src/scene/tilemap_draw.hpp"

#include <cstddef>
#include <vector>

namespace bdg::genie {

/// @brief Order (indices into @p items, back to front) of the items of a map
///        whose `volume_rows::blocks` is set. Cells are disjoint boxes, so the
///        map's own items have one exact order; an object goes after what it
///        stands on or in front of and before what it stands behind.
std::vector<size_t> block_draw_order(const std::vector<volume_item>& items, const block_grid& grid);

} // namespace bdg::genie
