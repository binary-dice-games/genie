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
 *
 * `grid_cols()`/`grid_rows()`/`width()`/`height()` below are cached
 * accessors (`component.hpp`'s "Hot field pointer cache" section) -- every
 * mesh cell of every object is read via `cell_count()`/`local_cell_rect()`
 * on (nearly) every render/picking pass, so both route through them rather
 * than `get_as()`.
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

  /// @brief Cached `get_as<int32_t>("grid_cols"_key, 1)`.
  int32_t grid_cols() const { return cached_field_or<int32_t>(*this, grid_cols_field_, bison::key_t{"grid_cols"}, 1); }

  /// @brief Cached `get_as<int32_t>("grid_rows"_key, 1)`.
  int32_t grid_rows() const { return cached_field_or<int32_t>(*this, grid_rows_field_, bison::key_t{"grid_rows"}, 1); }

  /// @brief Cached `get_as<float>("width"_key, 0.0f)`.
  float width() const { return cached_field_or<float>(*this, width_field_, bison::key_t{"width"}, 0.0f); }

  /// @brief Cached `get_as<float>("height"_key, 0.0f)`.
  float height() const { return cached_field_or<float>(*this, height_field_, bison::key_t{"height"}, 0.0f); }

  /// @brief `grid_cols() * grid_rows()`, the number of mesh cells
  ///        `layer`'s quad-tree culling index (spec/07_rendering/DESIGN.md's
  ///        "Quad-tree culling" section) inserts one entry per, for an `object`
  ///        carrying this component.
  int cell_count() const;

  /// @brief Local-space rect of grid cell @p cell_index (row-major:
  ///        `cell_index = row * grid_cols + col`). The full mesh spans
  ///        `[-width/2, -height/2]` to `[width/2, height/2]` in the
  ///        owning object's local space, split evenly into `grid_cols` x
  ///        `grid_rows` equal cells. Composed with `object::world_transform()`
  ///        (via `transform2d::transform_rect()`) to get a cell's world AABB.
  rect local_cell_rect(int cell_index) const;

 private:
  mutable bison::field* grid_cols_field_ = nullptr;
  mutable bison::field* grid_rows_field_ = nullptr;
  mutable bison::field* width_field_ = nullptr;
  mutable bison::field* height_field_ = nullptr;
};

/**
 * @brief Register `mesh_component` as `"MeshComponent"` in the `"genie"`
 *        bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_mesh_component();

} // namespace bdg::genie
