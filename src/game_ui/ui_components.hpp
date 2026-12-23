// MIT License © 2026 Binary Dice Games
/**
 * @file ui_components.hpp
 * @brief The game UI foundation components (spec/44_game_ui/DESIGN.md
 *        sections 5.1-5.4): `UiCanvasComponent` (the root of a UI tree),
 *        `UiRectComponent` (anchored rect transform),
 *        `UiLayoutComponent` (horizontal, vertical and grid layouts) and
 *        `UiMaskComponent` (clips a subtree to a rect).
 *
 * They hold settings only; `ui_manager`'s layout pass reads them and writes
 * the pose position and the mesh/text box of each element.
 */
#pragma once

#include "src/game_ui/ui_layout.hpp"
#include "src/scene/component.hpp"

#include <optional>

namespace bdg::genie {

class object;

/// @brief `UiRectComponent::"size_mode_x"`/`"size_mode_y"`.
enum class ui_size_mode { fixed, content, parent };

/**
 * @brief The root of a UI tree. Fields: `"render_mode"` (`Screen`/`World`),
 *        `"scale_mode"` (`ConstantLayerUnits`/`ReferenceResolution`/
 *        `ConstantPixels`), `"reference_resolution"`, `"match"`,
 *        `"scale"`, `"size"` (`World` mode), `"respect_safe_area"`,
 *        `"sort_offset"`, `"navigation"`.
 *
 * In `Screen` mode the layout pass owns the canvas object's pose: position
 * at the view's centre, scale = the canvas scale, so children are authored
 * in reference units.
 */
class ui_canvas_component : public component {
 public:
  explicit ui_canvas_component(bison::dynamic&& base) : component(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_canvas_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Whether `"render_mode"` is `World`.
  bool world_mode() const;
  ui::scale_mode scale_mode() const;
  vec2 reference_resolution() const;
  float match() const;
  float scale() const;
  /// @brief `"size"`, the `World` canvas size in local units.
  vec2 world_size() const;

  /// @brief The root rect the last layout pass gave the canvas's children,
  ///        in the canvas object's local space (safe area applied).
  ///        Runtime-only.
  const rect& laid_out_rect() const { return laid_out_; }
  void set_laid_out_rect(const rect& r) { laid_out_ = r; }

 private:
  rect laid_out_{};
};

/**
 * @brief Anchored rect transform: `"anchor_min"`, `"anchor_max"`,
 *        `"offset_min"`, `"offset_max"`, `"pivot"`, `"size_mode_x"`,
 *        `"size_mode_y"`, `"min_size"`, `"preferred_size"` (`-1` = from
 *        content), `"flexible"`, `"ignore_layout"`, `"blocks_input"`,
 *        `"margin"` (left, top, right, bottom). Positions are in the parent
 *        rect's units, +y down.
 */
class ui_rect_component : public component {
 public:
  explicit ui_rect_component(bison::dynamic&& base) : component(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_rect_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Anchors, offsets and pivot.
  ui::rect_spec spec() const;
  vec2 pivot() const;
  ui_size_mode size_mode(int axis) const;
  vec2 min_size() const;
  vec2 preferred_size() const;
  vec2 flexible() const;
  ui::edges4 margin() const;
  bool ignore_layout() const;
  bool blocks_input() const;

  /// @brief Set the anchors (keeps the offsets).
  void set_anchors(vec2 anchor_min, vec2 anchor_max);
  /// @brief Set the offsets.
  void set_offsets(vec2 offset_min, vec2 offset_max);
  /// @brief Set the size mode of @p axis (0 = x, 1 = y).
  void set_size_mode(int axis, ui_size_mode mode);

  /// @brief The rect the last layout pass gave this element, in its own
  ///        local space (pivot at the origin). Runtime-only.
  const rect& laid_out_rect() const { return laid_out_; }
  void set_laid_out_rect(const rect& r) { laid_out_ = r; }

 private:
  rect laid_out_{};
};

/// @brief The rect @p obj's UI rect is anchored in: its parent's laid-out
///        UI rect, or the canvas root rect when the parent is a canvas
///        (both from the last layout pass). Nullopt when @p obj has no UI
///        parent or its parent was never laid out.
std::optional<rect> ui_parent_rect(const object& obj);

/// @brief Arranges the object's direct children that have a
///        `UiRectComponent` (DESIGN 5.3).
class ui_layout_component : public component {
 public:
  explicit ui_layout_component(bison::dynamic&& base) : component(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_layout_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief All the layout fields.
  ui::layout_spec spec() const;
};

/**
 * @brief Clips the drawing (and, from PLAN Step 7, the hit testing) of its
 *        object's descendants to the object's laid-out rect, shrunk by
 *        `"padding"` (left, top, right, bottom). `"enabled"` turns it off.
 *        Needs a `UiRectComponent` on the same object. Nested masks
 *        intersect; a rotated mask clips to its bounding box.
 */
class ui_mask_component : public component {
 public:
  explicit ui_mask_component(bison::dynamic&& base) : component(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_mask_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  bool enabled() const;
  ui::edges4 padding() const;
};

/// @brief Register `UiCanvasComponent`, `UiRectComponent`,
///        `UiLayoutComponent` and `UiMaskComponent` in the `"genie"`
///        namespace (parent `"Component"`).
void register_ui_components();

} // namespace bdg::genie
