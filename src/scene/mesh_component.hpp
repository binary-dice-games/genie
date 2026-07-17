// MIT License © 2026 Binary Dice Games
/**
 * @file mesh_component.hpp
 * @brief genie::mesh_component -- quad/grid geometry component, registered
 *        as "MeshComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/scene/component.hpp"

#include <cstdint>

namespace bdg::genie {

/**
 * @brief World-space quad (or grid of quads) an `object` renders as.
 *
 * Fields (registered by `register_mesh_component()`):
 *  - `"grid_cols"`/`"grid_rows"` (`int32_t`, default `1`) -- a value `>1`
 *    produces a grid of quads rather than a single quad.
 *  - `"width"`/`"height"` (`float`, default `0`) -- world-space size of the
 *    full mesh.
 */
class mesh_component : public component {
 public:
  explicit mesh_component(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `mesh_component` clone stays
  ///        a `mesh_component` (see `component`'s doc comment).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<mesh_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief `"grid_cols" * "grid_rows"`, the number of mesh cells
  ///        `layer`'s quad-tree culling index (DESIGN.md §7.3) inserts one
  ///        entry per, for an `object` carrying this component.
  int cell_count() const;

  /// @brief Local-space rect of grid cell @p cell_index (row-major:
  ///        `cell_index = row * grid_cols + col`). The full mesh spans
  ///        `[-width/2, -height/2]` to `[width/2, height/2]` in the
  ///        owning object's local space, split evenly into `grid_cols` x
  ///        `grid_rows` equal cells. Composed with `object::world_transform()`
  ///        (via `transform2d::transform_rect()`) to get a cell's world AABB.
  rect local_cell_rect(int cell_index) const;
};

/**
 * @brief Register `mesh_component` as `"MeshComponent"` in the `"genie"`
 *        bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_mesh_component();

} // namespace bdg::genie
