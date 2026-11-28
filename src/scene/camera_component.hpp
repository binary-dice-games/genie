// MIT License © 2026 Binary Dice Games
/**
 * @file camera_component.hpp
 * @brief genie::camera_component -- the camera the game renders through,
 *        registered as "CameraComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/math/color.hpp"
#include "src/math/vec2.hpp"
#include "src/scene/component.hpp"

namespace bdg::genie {

/**
 * @brief A Unity-style 2D camera. The "Game" view (and the `GameShell`)
 *        renders through the highest-`priority` enabled camera in the scene;
 *        the editor's own Scene view ignores cameras.
 *
 * Fields (registered by `register_camera_component()`):
 *  - `"enabled"` (`bool`, default `true`) -- disabled cameras are skipped.
 *  - `"priority"` (`int32_t`, default `0`) -- Unity's "Depth": the enabled
 *    camera with the highest value is the active one (ties: first found).
 *  - `"orthographic_size"` (`float`, default `360`) -- world units from the
 *    view's centre to its top edge (Unity's orthographic "Size"); the zoom
 *    follows from it and the Game view's pixel height.
 *  - `"clear_flags"` (`"SolidColor"`/`"DontClear"`) and `"background_color"`
 *    (`color4`) -- what is drawn behind the scene.
 *  - `"pixel_snap"` (`bool`, default `false`) -- pixel-art mode: the zoom
 *    rounds down to a whole number of screen pixels per world unit and the
 *    position snaps so texel edges land on screen pixels
 *    (`snap_to_pixels()`).
 *  - Post-processing: `"gamma"` (brightness curve, the Viewport's own
 *    `"gamma"` semantics), `"exposure"` (linear brightness multiplier) and
 *    `"color_filter"` (`color3` multiply tint). They apply in both render
 *    modes through the composite's tint, so text and overlays are unaffected,
 *    like the Viewport's `"gamma"` (spec/07_rendering/DESIGN.md).
 *
 * Position and rotation come from the owning object's `pose_component`, like
 * every other component; the camera looks at the object's world origin
 * (rotation is not applied to the view in this version).
 */
class camera_component : public component {
 public:
  explicit camera_component(bison::dynamic&& base) : component(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<camera_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  bool enabled() const { return get_as<bool>(bison::key_t{"enabled"}, true); }
  int32_t priority() const { return get_as<int32_t>(bison::key_t{"priority"}, 0); }
  float orthographic_size() const { return get_as<float>(bison::key_t{"orthographic_size"}, 360.0f); }
  /// @brief Whether the background colour is painted (`"SolidColor"`).
  bool clears() const;
  color4 background_color() const;
  float gamma() const { return get_as<float>(bison::key_t{"gamma"}, 1.0f); }
  float exposure() const { return get_as<float>(bison::key_t{"exposure"}, 1.0f); }
  color3 color_filter() const;
  bool pixel_snap() const { return get_as<bool>(bison::key_t{"pixel_snap"}, false); }

  /// @brief A snapped camera view (`snap_to_pixels()`).
  struct pixel_view {
    vec2 position;
    float zoom;
  };

  /**
   * @brief Pixel-perfect view for a @p viewport_w x @p viewport_h viewport:
   *        @p zoom rounded down to an integer -- within 6% of the next one
   *        counts as reaching it, so window padding does not halve a 2x
   *        view (at least 1, so tiny views
   *        never vanish) and @p position moved by under one screen pixel so
   *        that `(world - position) * zoom + viewport / 2` maps every integer
   *        world coordinate onto an integer screen pixel. Pure; also handles
   *        odd viewport sizes.
   */
  static pixel_view snap_to_pixels(vec2 position, float zoom, float viewport_w, float viewport_h);
};

/// @brief Register `camera_component` as `"CameraComponent"` (parent
///        `"Component"_key`). Safe to call more than once.
void register_camera_component();

} // namespace bdg::genie
