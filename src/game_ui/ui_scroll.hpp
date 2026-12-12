// MIT License © 2026 Binary Dice Games
/**
 * @file ui_scroll.hpp
 * @brief Scroll view physics (spec/44_game_ui/DESIGN.md section 6.8): the
 *        allowed content offsets, rubber-band overscroll, elastic return
 *        and inertia, as pure functions of one axis.
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"

namespace bdg::genie::ui {

/// @brief `"movement"` of a scroll view.
enum class scroll_movement { unrestricted, elastic, clamped };

/// @brief The content offsets one axis allows: content larger than the
///        viewport may move between @p lo and @p hi; smaller content has
///        lo == hi (aligned to the viewport's start: left or top).
struct scroll_range {
  float lo = 0.0f;
  float hi = 0.0f;

  /// @brief How far @p offset lies outside the range (0 inside; negative
  ///        below lo).
  float overshoot(float offset) const;
  float clamp(float offset) const;
};

/**
 * @brief The range of one axis for content laid out at
 *        [@p content_min, @p content_max] in a viewport
 *        [@p view_min, @p view_max] (same space, before any offset).
 */
scroll_range scroll_range_of(float view_min, float view_max, float content_min, float content_max);

/// @brief Unity's rubber band: a drag @p overshoot past the end moves the
///        content less the further it goes (never past @p view_size).
float rubber_delta(float overshoot, float view_size);

/**
 * @brief One frame of the elastic return: moves @p offset towards the
 *        range, closing it with time constant @p elasticity (seconds).
 * @return The new offset.
 */
float elastic_step(float offset, const scroll_range& range, float elasticity, float dt);

/**
 * @brief One frame of inertia: advances @p offset by @p velocity and
 *        decays the velocity by `deceleration_rate^dt` (units/s; it stops
 *        below 1 unit/s).
 */
void inertia_step(float& offset, float& velocity, float deceleration_rate, float dt);

/// @brief The normalized position of @p offset in @p range: 1 shows the
///        content's start (top or left), 0 its end; 0 when the range has
///        no extent.
float normalized_of(float offset, const scroll_range& range);

/// @brief The offset of normalized position @p t in @p range.
float offset_of(float t, const scroll_range& range);

/**
 * @brief The offset change that brings [@p item_min, @p item_max] (after
 *        the current offset) inside [@p view_min, @p view_max]: 0 when it
 *        is already inside; aligns the nearer edge otherwise.
 */
float reveal_delta(float view_min, float view_max, float item_min, float item_max);

} // namespace bdg::genie::ui
