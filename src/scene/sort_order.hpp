// MIT License © 2026 Binary Dice Games
/**
 * @file sort_order.hpp
 * @brief genie::sort_cells() and friends -- the one draw order of a
 *        layer's objects, shared by Forward drawing, Deferred rank depth
 *        and picking (spec/27_sprite_sorting/DESIGN.md sections 3-5, 7.1).
 */
#pragma once

#include "src/math/vec2.hpp"
#include "src/scene/layer.hpp"

#include <compare>
#include <cstdint>
#include <vector>

namespace bdg::genie {

class object;

/// @brief A layer's `"sort_mode"` (DESIGN section 4).
enum class sort_mode { Index, Depth, YSort, Axis };

/// @brief @p lyr's `"sort_mode"`; an unknown key reads as `Depth`.
sort_mode layer_sort_mode(const layer& lyr);

/// @brief Total order of one sorting group within its layer, compared
///        lexicographically (smaller is drawn first, i.e. further back).
struct sort_key {
  int32_t order = 0;    ///< Root pose `"sort_order"`.
  float primary = 0;    ///< Axis projection, or hierarchy index for Index.
  float secondary = 0;  ///< Sort point x (0 for Index).
  uint64_t id = 0;      ///< Root object id: deterministic tie-break.
  auto operator<=>(const sort_key&) const = default;
};

/// @brief Where one sorted cell sits: its group's rank among the visible
///        groups, and its object's rank among the group's visible objects.
struct sort_rank {
  int32_t group = 0;
  int32_t group_count = 0;
  int32_t item = 0;
  int32_t item_count = 0;
};

/// @brief The top-level object of @p obj's layer whose subtree contains
///        @p obj (@p obj itself when it has no parent).
object& group_root(object& obj);

/// @brief The world-space point @p obj is sorted by: its world transform
///        applied to its pose `"sort_offset"` (the origin when it has no
///        `pose_component`).
vec2 sort_point(object& obj);

/// @brief Key of the group rooted at @p root under @p lyr's mode.
/// @param hierarchy_index  @p root's position among the layer's top-level
///        objects (used by `Index` mode only).
/// Not meaningful for `sort_mode::Depth`.
sort_key group_key(const layer& lyr, object& root, int32_t hierarchy_index);

/**
 * @brief Stable-sorts @p cells into draw order (back to front) for
 *        @p lyr's sort mode: groups by `group_key()`, then the objects of a
 *        group by child `"sort_order"` and hierarchy order (parent before
 *        children; siblings by `"sibling_order"`, then key -- the
 *        Hierarchy window's order), then cell index.
 *
 * A no-op for `sort_mode::Depth`, whose callers keep their own per-quad
 * depth sort. The result is independent of the input order.
 *
 * @param rank_out  Optional: resized to `cells.size()` and filled, per
 *                  sorted cell, with its `sort_rank`.
 */
void sort_cells(layer& lyr, std::vector<mesh_cell_ref>& cells, std::vector<sort_rank>* rank_out = nullptr);

/**
 * @brief The Deferred rank depth of an item (DESIGN section 6.3): groups
 *        spread over @p lyr's `"sort_depth_range"` `{near, far}`, the
 *        front-most group nearest; items of one group step slightly nearer
 *        in draw order. Always strictly inside the range.
 */
float rank_depth(const layer& lyr, const sort_rank& rank);

} // namespace bdg::genie
