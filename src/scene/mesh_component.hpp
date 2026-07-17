// MIT License © 2026 Binary Dice Games
/**
 * @file mesh_component.hpp
 * @brief genie::mesh_component -- quad/grid geometry component, registered
 *        as "MeshComponent" in the "genie" bison namespace.
 */
#pragma once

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
};

/**
 * @brief Register `mesh_component` as `"MeshComponent"` in the `"genie"`
 *        bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_mesh_component();

} // namespace bdg::genie
