// MIT License © 2026 Binary Dice Games
/**
 * @file occluder_component.hpp
 * @brief genie::occluder_component -- a shape in the ground plane that blocks
 *        light, registered as "OccluderComponent" in the "genie" bison
 *        namespace (spec/50_light_occlusion/DESIGN.md section 3.2).
 */
#pragma once

#include "src/assets/atlas_asset.hpp"
#include "src/render/occlusion_map.hpp"
#include "src/scene/component.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace bdg::genie {

class object;

/// @brief Where an `occluder_component`'s shape comes from (`"source"`).
enum class occluder_source : uint8_t {
  Auto = 0,      ///< Image when the shown image has an occluder, else Footprint.
  Footprint = 2, ///< A rectangle centred on the object's floor point.
  Image = 3,     ///< The shown image's occluder: a box or circle drawn in the sprite preview (atlas `.meta`).
};

/**
 * @brief A shape that blocks light from lights with `"occlusion"` on.
 *
 * Fields (registered by `register_occluder_component()`):
 *  - `"enabled"` (bool, default true).
 *  - `"source"` (key `Auto`/`Footprint`/`Image`, default `Auto`).
 *  - `"light_mask"` (int, default 1): bits shared with a light's
 *    `"occlusion_mask"`.
 *  - `"footprint_width"` (default 0 = the sibling sprite's width) and
 *    `"footprint_depth"` (default 8): the `Footprint` rectangle.
 *
 * One component holds one shape; an object holds one component of a class,
 * so several shapes are child objects.
 */
/// @brief Everything an occluder's object-local outline is made from: equal
///        values give equal outlines (spec/66 LGT-3).
struct occluder_outline_inputs {
  enum class kind : uint8_t { None, Footprint, ImageBox, ImageCircle };
  kind shape = kind::None;
  float at[10] = {}; ///< Read by `occluder_outline()` only.
  bool operator==(const occluder_outline_inputs&) const = default;
};

/// @brief The object-local outline for @p in: a rectangle's four corners, or
///        a circle as a polygon. Empty when there is no shape.
std::vector<vec2> occluder_outline(const occluder_outline_inputs& in);

class occluder_component : public component {
 public:
  explicit occluder_component(bison::dynamic&& base) : component(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<occluder_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  bool enabled() const { return cached_field_or<bool>(*this, enabled_field_, bison::key_t{"enabled"}, true); }
  uint32_t light_mask() const {
    return static_cast<uint32_t>(cached_field_or<int32_t>(*this, light_mask_field_, bison::key_t{"light_mask"}, 1));
  }
  float footprint_width() const {
    return cached_field_or<float>(*this, footprint_width_field_, bison::key_t{"footprint_width"}, 0.0f);
  }
  float footprint_depth() const {
    return cached_field_or<float>(*this, footprint_depth_field_, bison::key_t{"footprint_depth"}, 8.0f);
  }
  /// @brief `"source"` as set (`Auto` is not resolved; see `resolved_source()`).
  occluder_source source() const;

  /// @brief `source()` with `Auto` resolved against @p owner's sprite.
  occluder_source resolved_source(const object& owner) const;

  /// @brief Pushes the occluder of the image the sibling sprite currently
  ///        shows (`sync_image_pivots()`, every frame): @p image is the atlas
  ///        entry's box or circle in image pixels (none when the image has
  ///        none) and @p pixel_size its size. Runtime state, not serialized.
  void set_image_occluder(std::optional<atlas_occluder> image, vec2 pixel_size);

  /// @brief What the outline is made from now. Ignores `"enabled"`.
  occluder_outline_inputs outline_inputs(const object& owner) const;

  /// @brief `occluder_outline(outline_inputs(owner))`.
  std::vector<vec2> local_points(const object& owner) const { return occluder_outline(outline_inputs(owner)); }

  /**
   * @brief Appends the shape's edges, in world space, to @p out.
   * @param owner       The owning object (its world transform applies).
   * @param polygon_id  Id given to all appended edges.
   * @return Whether anything was appended; false when disabled or empty.
   */
  bool append_edges(const object& owner, int polygon_id, std::vector<occlusion::edge>& out) const;

 private:
  std::optional<atlas_occluder> image_occluder_;
  vec2 image_pixel_size_{};
  mutable bison::field* enabled_field_ = nullptr;
  mutable bison::field* light_mask_field_ = nullptr;
  mutable bison::field* footprint_width_field_ = nullptr;
  mutable bison::field* footprint_depth_field_ = nullptr;
};

/// @brief Registers `occluder_component` as `"OccluderComponent"`; safe to call more than once.
void register_occluder_component();

} // namespace bdg::genie
