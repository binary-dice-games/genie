// MIT License © 2026 Binary Dice Games
/**
 * @file ui_layout.hpp
 * @brief The geometry of game UI layout (spec/44_game_ui/DESIGN.md
 *        sections 5.1-5.3): anchored rects, canvas scaling and the
 *        horizontal, vertical and grid arrangements. Pure functions, used
 *        by `ui_manager`'s layout pass and by tests.
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"

#include <array>
#include <vector>

namespace bdg::genie::ui {

/// @brief Left, top, right, bottom.
using edges4 = std::array<float, 4>;

/// @brief A rect transform's placement inputs.
struct rect_spec {
  vec2 anchor_min{0.5f, 0.5f};
  vec2 anchor_max{0.5f, 0.5f};
  vec2 offset_min{-50.0f, -15.0f};
  vec2 offset_max{50.0f, 15.0f};
  vec2 pivot{0.5f, 0.5f};
};

/// @brief The edges of an element in its parent's local space: the anchors
///        as points of @p parent, then the offsets. A negative extent
///        collapses to zero size at its pivot point.
rect anchored_rect(const rect& parent, const rect_spec& spec);

/// @brief Moves @p r on one axis (0 = x, 1 = y) so it has @p size there,
///        keeping its pivot point (`Content` size mode).
rect resize_about_pivot(const rect& r, int axis, float size, vec2 pivot);

/// @brief `UiCanvasComponent::"scale_mode"`.
enum class scale_mode { constant_layer_units, reference_resolution, constant_pixels };

/**
 * @brief The canvas scale factor: layer units per reference unit.
 * @param view  The canvas's visible size in layer units.
 * @param zoom  Window pixels per layer unit.
 * `reference_resolution` blends the width and height ratios
 * logarithmically by @p match (0 = width, 1 = height), like Unity's
 * `CanvasScaler`; `constant_pixels` makes one reference unit one window
 * pixel; every mode is multiplied by @p scale.
 */
float canvas_scale(scale_mode mode, vec2 view, vec2 reference, float match, float scale, float zoom);

/// @brief `UiLayoutComponent::"layout"`.
enum class layout_kind { horizontal, vertical, grid };
/// @brief `UiLayoutComponent::"grid_constraint"`.
enum class grid_constraint { flexible, fixed_columns, fixed_rows };

/// @brief A `UiLayoutComponent`'s inputs.
struct layout_spec {
  layout_kind kind = layout_kind::vertical;
  edges4 padding{};
  vec2 spacing{0.0f, 0.0f};
  vec2 align{0.0f, 0.0f}; ///< 0 / 0.5 / 1 per axis (child alignment).
  bool control_width = true;
  bool control_height = false;
  bool expand_width = false;
  bool expand_height = false;
  bool reverse = false;
  vec2 cell{100.0f, 100.0f};
  grid_constraint constraint = grid_constraint::flexible;
  int count = 2;
};

/// @brief One laid-out child's sizes.
struct layout_item {
  vec2 min{0.0f, 0.0f};
  vec2 preferred{0.0f, 0.0f};
  vec2 flexible{0.0f, 0.0f};
  vec2 own{0.0f, 0.0f}; ///< Its size when the layout does not control an axis.
  edges4 margin{};
};

/// @brief The rects of @p items (in their order) inside @p area.
std::vector<rect> arrange(const layout_spec& spec, const rect& area, const std::vector<layout_item>& items);

/// @brief The size the layout of @p items prefers (padding included).
vec2 preferred_size(const layout_spec& spec, const std::vector<layout_item>& items);

} // namespace bdg::genie::ui
