// MIT License © 2026 Binary Dice Games
/**
 * @file ui_manager.hpp
 * @brief genie::ui_manager -- the per-session game UI manager
 *        (spec/44_game_ui/DESIGN.md section 4): the layout pass of UI
 *        canvases. Input routing, focus, panels, actions and bindings are
 *        added by later steps of spec/44_game_ui/PLAN.md.
 */
#pragma once

#include "src/bison/bison_object.hpp"
#include "src/game_ui/ui_layout.hpp"
#include "src/math/vec2.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>

namespace bdg::genie {

class layer;
class object;
class scene;
class text_component;
class ui_manager;
using ui_manager_ptr = std::shared_ptr<ui_manager>;

/// @brief The view a scene's screen canvases are laid out for.
struct ui_viewport {
  vec2 size_px{0.0f, 0.0f}; ///< Window (render target) size in pixels.
  float zoom = 1.0f;        ///< Window pixels per layer unit (the camera zoom).
  vec2 camera{0.0f, 0.0f};  ///< Camera centre (world layers' Screen canvases).
  /// Safe-area insets in pixels: left, top, right, bottom.
  ui::edges4 safe_insets{};

  bool operator==(const ui_viewport&) const = default;
};

/// @brief Measures a text's natural size: the widest line and the height,
///        wrapped at @p wrap_width when it is > 0. `std::nullopt` when the
///        font is not available yet (the layout then keeps the box).
using ui_text_measurer = std::function<std::optional<vec2>(text_component& text, float wrap_width)>;

/// @brief Counters of the last layout() call, for tests and the profiler.
struct ui_layout_stats {
  int canvases = 0;
  int elements = 0; ///< Rects placed.
  int writes = 0;   ///< Fields that changed (a clean UI writes none).
};

/**
 * @brief Lays out the session's UI canvases.
 *
 * Every frame the renderer calls layout() for the scene it draws, with the
 * game camera's view, before culling. Each canvas root (a
 * `UiCanvasComponent` with no canvas above it) is sized from the view
 * (`Screen`) or its `"size"` (`World`); then, top-down, every visible child
 * with a `UiRectComponent` is placed by its parent's `UiLayoutComponent` or
 * by its own anchors, its `Content` sizes coming from its text, image or
 * layout. The pass writes the pose position, the mesh and text box sizes and
 * pivots -- only values that changed, re-indexing those objects for culling
 * -- so an unchanged UI costs one walk and writes nothing. Hidden objects
 * take no space; a subtree under an object without a `UiRectComponent` is
 * not laid out.
 */
class ui_manager : public bison::dynamic {
 public:
  /// @brief A new manager.
  static ui_manager_ptr instantiate();

  explicit ui_manager(bison::dynamic&& base);

  /// @brief Lay out @p sc's canvases for @p viewport. @p measure sizes
  ///        `Content` text (may be empty: text keeps its box).
  void layout(scene& sc, const ui_viewport& viewport, const ui_text_measurer& measure);

  /// @brief The viewport of the last layout() of @p sc, if any (views of
  ///        the scene without a game camera reuse it).
  std::optional<ui_viewport> last_viewport(const scene& sc) const;

  /// @brief The player's `ui.scale` (accessibility), multiplied into every
  ///        canvas scale. Default 1.
  void set_ui_scale(float scale);
  float ui_scale() const { return ui_scale_; }

  /// @brief Counters of the last layout() call.
  const ui_layout_stats& last_stats() const { return stats_; }

 private:
  struct pass;
  float ui_scale_ = 1.0f;
  ui_layout_stats stats_;
  std::unordered_map<const scene*, ui_viewport> viewports_;
};

/// @brief Register `ui_manager` as `"__GenieUiManager"`.
void register_ui_manager();

} // namespace bdg::genie
