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
#include <optional>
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

/// @brief A named anchor preset (the Inspector's Anchors combo).
struct anchor_preset {
  const char* name;
  vec2 anchor_min;
  vec2 anchor_max;
};

/// @brief The presets: the nine points (Top Left ... Bottom Right), the
///        three horizontal and three vertical stretches, and Stretch.
const std::vector<anchor_preset>& anchor_presets();

/// @brief The index of the preset with these anchors, or nullopt (custom).
std::optional<std::size_t> find_anchor_preset(vec2 anchor_min, vec2 anchor_max);

/**
 * @brief @p spec with new anchors and the offsets that keep the element's
 *        edges where they are in @p parent (Unity's anchor presets). With
 *        @p set_pivot the pivot also moves to the preset point on each axis
 *        whose anchors meet (the middle on stretched axes).
 */
rect_spec rebase_anchors(const rect& parent, const rect_spec& spec, vec2 anchor_min, vec2 anchor_max,
                         bool set_pivot = false);

/// @brief A part of an element's rect the editor's Rect tool drags. Top is
///        the min-y edge (UI layout is y-down).
enum class rect_handle {
  none,
  body,
  left,
  right,
  top,
  bottom,
  top_left,
  top_right,
  bottom_left,
  bottom_right,
};

/**
 * @brief @p start with the dragged edges moved by @p delta (parent local
 *        space): `body` moves both corners, an edge moves its offset, a
 *        corner moves two. With @p snap the moved offsets round to whole
 *        units. The anchors and pivot never change.
 */
rect_spec drag_rect_handle(const rect_spec& start, rect_handle handle, vec2 delta, bool snap = false);

/// @brief Whether dragging @p handle resizes the element on @p axis (0 = x,
///        1 = y). `body` moves it and resizes neither.
bool handle_resizes(rect_handle handle, int axis);

/**
 * @brief @p spec with the offsets on @p axis (0 = x, 1 = y) that give the
 *        element, resized to @p size about its pivot, the same edges as a
 *        `Fixed` size: where a `Content` sized element is really shown.
 */
rect_spec with_fixed_size(const rect& parent, const rect_spec& spec, int axis, float size);

/**
 * @brief The Rect tool handle under @p point: a corner within @p radius,
 *        else an edge within @p radius, else the body when inside.
 * @param corners  The rect's top-left, top-right, bottom-right and
 *                 bottom-left corners, in the same space as @p point (the
 *                 screen, so @p radius is in pixels; may be rotated).
 */
rect_handle hit_rect_handle(const std::array<vec2, 4>& corners, vec2 point, float radius);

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
