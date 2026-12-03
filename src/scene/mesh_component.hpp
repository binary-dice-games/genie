// MIT License © 2026 Binary Dice Games
/**
 * @file mesh_component.hpp
 * @brief genie::mesh_component -- quad/grid geometry component, registered
 *        as "MeshComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/math/color.hpp"
#include "src/math/vec2.hpp"
#include "src/scene/component.hpp"

#include <cstdint>
#include <optional>

namespace bdg::genie {

/**
 * @brief World-space quad (or grid of quads) an `object` renders as.
 *
 * Fields (registered by `register_mesh_component()`):
 *  - `"grid_cols"`/`"grid_rows"` (`int32_t`, default `1`) -- a value `>1`
 *    produces a grid of quads rather than a single quad.
 *  - `"width"`/`"height"` (`float`, default `0`) -- world-space size of the
 *    full mesh.
 *  - `"pivot"` (`vec2`, a single vector field, default `{0.5, 0.5}`) -- the
 *    normalized point of the mesh (`{0, 0}` top-left, `{1, 1}`
 *    bottom-right, +y down) placed at the owning object's origin.
 *  - `"pivot_source"` (key, `"Mesh"` or `"Image"`, default `"Mesh"`) --
 *    `"Mesh"` uses `"pivot"`; `"Image"` uses the pivot of the atlas image
 *    the object currently shows (`atlas_image_entry::pivot`, pushed in by
 *    `sync_image_pivots()`), falling back to `"pivot"` until one is known.
 *    See spec/27_sprite_sorting/DESIGN.md section 3.5.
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
  ///        `[-width * pivot.x, -height * pivot.y]` to
  ///        `[width * (1 - pivot.x), height * (1 - pivot.y)]` in the owning
  ///        object's local space (`pivot()`; `[-width/2, -height/2]` to
  ///        `[width/2, height/2]` for the default centre pivot), split evenly
  ///        into `grid_cols` x `grid_rows` equal cells. Composed with
  ///        `object::world_transform()` (via `transform2d::transform_rect()`)
  ///        to get a cell's world AABB.
  rect local_cell_rect(int cell_index) const;

  /// @brief `"color"`: per-object tint multiplied with the material's (or
  ///        animated mesh's) own, default white.
  color4 color() const;

  /// @brief `"pivot_source"` (`"Mesh"` or `"Image"`), cached.
  bison::key_t pivot_source() const {
    return cached_field_or<bison::key_t>(*this, pivot_source_field_, bison::key_t{"pivot_source"}, bison::key_t{"Mesh"});
  }

  /// @brief Whether `pivot_source()` is `"Image"`.
  bool uses_image_pivot() const { return pivot_source().id == bison::key_t{"Image"}.id; }

  /// @brief `"cast_shadows"`: the object projects a shadow
  ///        (spec/33_2d_shadows/DESIGN.md section 5.2).
  bool casts_shadows() const {
    return cached_field_or<bool>(*this, cast_shadows_field_, bison::key_t{"cast_shadows"}, false);
  }
  /// @brief `"receive_shadows"`: shadows falling on the object darken it.
  bool receives_shadows() const {
    return cached_field_or<bool>(*this, receive_shadows_field_, bison::key_t{"receive_shadows"}, true);
  }
  /// @brief Whether `"shadow_surface"` is `"Flat"` (a floor decal, never casts).
  bool shadow_surface_flat() const {
    return cached_field_or<bison::key_t>(
               *this, shadow_surface_field_, bison::key_t{"shadow_surface"}, bison::key_t{"Upright"})
               .id == bison::key_t{"Flat"}.id;
  }
  /// @brief The shadow card height `H` in world units, before the object's
  ///        scale (DESIGN 3.1): `"shadow_height"` when > 0, else the mesh
  ///        height above the pivot (`height() * pivot().y`); 0 for `"Flat"`.
  float shadow_card_height() const;
  /// @brief The raw `"shadow_height"` field (0 = auto).
  float shadow_height_override() const {
    return cached_field_or<float>(*this, shadow_height_field_, bison::key_t{"shadow_height"}, 0.0f);
  }

  /// @brief The `"pivot"` field (default `{0.5, 0.5}`).
  vec2 field_pivot() const;

  /// @brief The effective pivot: the last image pivot set via
  ///        `set_image_pivot()` when `uses_image_pivot()`, else
  ///        `field_pivot()`.
  vec2 pivot() const;

  /// @brief Stores the pivot of the image this mesh currently shows (used
  ///        when `uses_image_pivot()`), and marks the owning layer's cells
  ///        for this object dirty when the effective pivot changes -- the
  ///        same dirty-tracking contract as `pose_component::set_position()`.
  ///        Runtime-only: never serialized or cloned.
  void set_image_pivot(vec2 image_pivot);

  /// @brief The pivot last passed to `set_image_pivot()`, if any.
  const std::optional<vec2>& image_pivot() const { return image_pivot_; }

 private:
  /// @brief Marks this component's owning object dirty in its layer's
  ///        quad-tree (no-op when not linked to a layer).
  void mark_owner_dirty() const;

  std::optional<vec2> image_pivot_;
  mutable bison::field* pivot_field_ = nullptr;
  mutable bison::field* pivot_source_field_ = nullptr;
  mutable bison::field* cast_shadows_field_ = nullptr;
  mutable bison::field* receive_shadows_field_ = nullptr;
  mutable bison::field* shadow_surface_field_ = nullptr;
  mutable bison::field* shadow_height_field_ = nullptr;
  mutable bison::field* grid_cols_field_ = nullptr;
  mutable bison::field* grid_rows_field_ = nullptr;
  mutable bison::field* width_field_ = nullptr;
  mutable bison::field* height_field_ = nullptr;
  mutable bison::field* color_field_ = nullptr;
};

/**
 * @brief Register `mesh_component` as `"MeshComponent"` in the `"genie"`
 *        bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_mesh_component();

} // namespace bdg::genie
