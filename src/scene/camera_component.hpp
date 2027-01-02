// MIT License © 2026 Binary Dice Games
/**
 * @file camera_component.hpp
 * @brief genie::camera_component -- the camera the game renders through,
 *        registered as "CameraComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/math/color.hpp"
#include "src/math/vec2.hpp"
#include "src/math/view_2d.hpp"
#include "src/render/post_chain.hpp"
#include "src/scene/component.hpp"

#include <algorithm>
#include <atomic>
#include <string>
#include <vector>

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
 *    (`snap_to_pixels()`). A view with a reference size snaps at that size
 *    instead (`snap_to_reference()`).
 *  - `"perspective"` (`float`, default 0, `[0, 0.9]`) -- fake ground
 *    perspective of the Game view (spec/49_fake_perspective/DESIGN.md): the
 *    ground is tilted so far objects shrink; `Flat` objects lie in it,
 *    `Upright` ones stand on it.
 *  - `"view_direction"` (`North`/`East`/`South`/`West`, default `North`) --
 *    which way the Game view looks at the scene
 *    (spec/53_view_directions/DESIGN.md section 3.2).
 *  - Post-processing: `"gamma"` (brightness curve, the Viewport's own
 *    `"gamma"` semantics), `"exposure"` (linear brightness multiplier) and
 *    `"color_filter"` (`color3` multiply tint). They apply in both render
 *    modes through the composite's tint, so text and overlays are unaffected,
 *    like the Viewport's `"gamma"` (spec/07_rendering/DESIGN.md). With a
 *    post-processing chain they move into its resolve pass instead.
 *  - Post-processing stack (spec/34_post_processing/DESIGN.md sections 3.2
 *    and 5.1): `"post_effects"` (`dynamic_ptr`; slot `i` is the child
 *    `"<i>"` holding `"effect"` (asset path), `"enabled"`, `"weight"`,
 *    `"params"` and `"textures"` overrides; consecutive non-null children,
 *    no count field, like `script_component::"slots"`), `"hdr"` (`bool`),
 *    `"tonemapper"` (`None`/`Reinhard`/`ACES`/`AgX`),
 *    `"internal_resolution"` (`vec2`, `(0, 0)` = the Viewport's size),
 *    `"upscale_filter"` (`Nearest`/`Linear`) and `"distance_range"`
 *    (`vec2`, layer `camera_distance` mapped to the depth input).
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
  /// @brief `"sight_mask"`: the viewer channels that feed the `sight` buffer
  ///        (spec/52_visibility).
  uint32_t sight_mask() const { return static_cast<uint32_t>(get_as<int32_t>(bison::key_t{"sight_mask"}, 1)); }
  bool pixel_snap() const { return get_as<bool>(bison::key_t{"pixel_snap"}, false); }
  /// @brief `"perspective"` clamped to `[0, 0.9]`: the ground perspective
  ///        strength (`view_2d::perspective`, spec/49_fake_perspective).
  /// @brief `"perspective_lean"` clamped to `[0, 1]`: how much tilemap levels
  ///        converge with height (`view_2d::lean`).
  /// @brief `"view_pitch"`: `side` looks along the depth axis (spec/55),
  ///        `isometric` along the cells' diagonals (spec/61).
  view_pitch pitch() const {
    const auto name = get_as<bison::key_t>(bison::key_t{"view_pitch"}, bison::key_t{"Top"});
    return name == bison::key_t{"Side"} ? view_pitch::side
        : name == bison::key_t{"Isometric"} ? view_pitch::isometric
                                            : view_pitch::top;
  }
  /// @brief `"horizon"`: levels the eye of a side view under perspective is
  ///        above the camera's focus.
  float horizon() const { return get_as<float>(bison::key_t{"horizon"}, 2.0f); }

  float perspective_lean() const { return std::clamp(get_as<float>(bison::key_t{"perspective_lean"}, 0.0f), 0.0f, 1.0f); }
  float perspective() const { return std::clamp(get_as<float>(bison::key_t{"perspective"}, 0.0f), 0.0f, 0.9f); }

  /// @brief `"view_direction"` as a `view_2d::heading`; an unknown key reads
  ///        as north.
  view_heading heading() const;

  // ── Post-processing (spec/34_post_processing/DESIGN.md section 5.1) ──────

  bool hdr() const { return get_as<bool>(bison::key_t{"hdr"}, false); }
  post::tonemapper tone_mapper() const {
    return static_cast<post::tonemapper>(get_as<int32_t>(bison::key_t{"tonemapper"}, 0));
  }
  /// @brief `"internal_resolution"`; `(0, 0)` (or any non-positive axis) means
  ///        the Viewport's own size.
  vec2 internal_resolution() const;
  /// @brief `"upscale_filter"` is `Nearest` (the default).
  bool upscale_nearest() const { return get_as<int32_t>(bison::key_t{"upscale_filter"}, 0) == 0; }
  /// @brief `"distance_range"`: (near, far) `camera_distance` for the depth input.
  vec2 distance_range() const;

  /// @brief Number of effect slots.
  int32_t effect_count() const;
  /// @brief Slot @p index, or null if out of range.
  bison::dynamic_ptr effect_slot(int32_t index) const;
  /// @brief Deep copy of `"post_effects"` (for an undoable whole-field edit).
  bison::dynamic_ptr clone_effects() const;
  /// @brief Appends an enabled slot for @p path (weight 1, no overrides);
  ///        the path is not validated (it may load later).
  /// @return The new slot's index.
  int32_t add_effect(const std::string& path);
  /// @brief Inserts a slot at @p index (clamped to [0, count]).
  /// @return The new slot's index.
  int32_t insert_effect(int32_t index, const std::string& path);
  /// @brief Removes slot @p index, shifting later slots down. No-op if out of range.
  void remove_effect(int32_t index);
  /// @brief Moves slot @p from to position @p to. No-op if either is out of range.
  void move_effect(int32_t from, int32_t to);
  /// @brief First slot whose effect is @p path, or -1.
  int32_t find_effect(const std::string& path) const;
  void set_effect_enabled(int32_t index, bool enabled);
  /// @brief Restricts slot @p index to a region of the `sight` buffer
  ///        (spec/52_visibility); out-of-range values mean `All`.
  void set_effect_region(int32_t index, post::effect_region region);
  /// @brief Sets slot @p index's blend weight, clamped to [0, 1].
  void set_effect_weight(int32_t index, float weight);
  /// @brief Overrides parameter @p name (1-4 floats) on slot @p index. The
  ///        shape is checked against the effect when it renders; a
  ///        mismatch is ignored there.
  void set_effect_param(int32_t index, const std::string& name, std::vector<float> value);
  /// @brief Removes parameter override @p name (rebuilds `"params"`).
  void clear_effect_param(int32_t index, const std::string& name);
  /// @brief Overrides texture @p name with asset @p path on slot @p index.
  void set_effect_texture(int32_t index, const std::string& name, const std::string& path);
  /// @brief Removes texture override @p name (rebuilds `"textures"`).
  void clear_effect_texture(int32_t index, const std::string& name);
  /// @brief Invalidates history, feedback and velocity next frame (a cut).
  void reset_history() { history_generation_.fetch_add(1, std::memory_order_relaxed); }
  /// @brief Incremented by every `reset_history()`.
  uint64_t history_generation() const { return history_generation_.load(std::memory_order_relaxed); }

  /**
   * @brief Slot @p index as the planner's input: its effect, flags and the
   *        overrides of @p def's declared parameters and textures (looked up
   *        by name). With a null @p def only the effect and flags are read.
   */
  post::slot_state effect_state(int32_t index, const post::effect_definition* def) const;

  /// @brief A snapped camera view (`snap_to_pixels()`).
  struct pixel_view {
    vec2 position;
    float zoom;
    float height = 0.0f; ///< The camera's height; moved only in a side view.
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
   * @param look  The view's `heading`, `pitch` and `lift` (minus the camera's
   *        height); the rest is not read. In a turned or isometric view the
   *        world origin lands on an integer pixel, and with it every cell
   *        corner whose offset on the screen is whole
   *        (`scene::isometric_cell_width()`, spec/75_buildings 3.6).
   */
  static pixel_view snap_to_pixels(
      vec2 position, float zoom, float viewport_w, float viewport_h, const view_2d& look = {});

  /**
   * @brief `snap_to_pixels()` for a view that stands for a @p reference_w x
   *        @p reference_h screen: the zoom snaps at that size and then scales
   *        with @p viewport_h, so the framed world area does not change as the
   *        view is resized. Equal to `snap_to_pixels()` at the reference size;
   *        at other sizes a world unit may cover a fractional number of screen
   *        pixels. Sizes must be positive.
   * @param zoom  the unsnapped zoom for @p viewport_h.
   */
  static pixel_view snap_to_reference(
      vec2 position, float zoom, float viewport_h, float reference_w, float reference_h, const view_2d& look = {});

 private:
  std::atomic<uint64_t> history_generation_{0};
};

/// @brief Register `camera_component` as `"CameraComponent"` (parent
///        `"Component"_key`). Safe to call more than once.
void register_camera_component();

} // namespace bdg::genie
