// MIT License © 2026 Binary Dice Games
/**
 * @file receding_card.hpp
 * @brief genie::receding_card -- an upright sprite whose picture runs away from
 *        the viewer (spec/49_fake_perspective/DESIGN.md section 3.10).
 */
#pragma once

#include "src/math/transform2d.hpp"
#include "src/math/vec2.hpp"
#include "src/math/view_2d.hpp"
#include "src/scene/shown_image.hpp"
#include "src/scene/sprite_component.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace bdg::genie {

/**
 * @brief Where the points of a picture with a `"ground_depth"` are in space.
 *        The picture shows a body from above at an angle, as all art of a top
 *        view does: from the bottom up its near end, as high as the body, then
 *        its top, as long as the depth. So in a view without perspective it is
 *        drawn as any card, and under perspective like a wall.
 *        All in the space of a `facing_north()` view (y: screen down).
 */
struct receding_card {
  float near_y = 0.0f; ///< Ground row of the near end.
  float height = 0.0f; ///< Of the body: the top's height above the ground.

  /// @brief A point: the ground below it, and how high above that it is.
  struct place {
    vec2 ground;
    float z = 0.0f;
  };

  /// @brief Where picture point @p p is. Points below the near end's foot
  ///        belong to its face.
  place at(vec2 p) const {
    const float rise = near_y - p.y;
    return {{p.x, near_y - std::max(rise - height, 0.0f)}, std::min(rise, height)};
  }
  /// @brief The row of the picture where the near end meets the top.
  float edge_y() const { return near_y - height; }

  /// @brief Clip position of picture point @p p in @p view.
  vec2 to_clip(const view_2d& view, vec2 p) const {
    const place q = at(p);
    return view.to_clip_raised(q.ground, {q.ground.x, q.ground.y - q.z});
  }
  /// @brief The point of the picture (extended to its sides) drawn at
  ///        @p screen in @p view.
  vec2 from_screen(const view_2d& view, vec2 screen) const {
    if (const auto top = view.point_on_floor(screen, height); top && top->y < near_y)
      return {top->x, top->y - height};
    vec2 p = view.to_world_upright({view.camera.x, near_y}, screen);
    p.x = view.camera.x + (p.x - view.camera.x) * view.depth_after_rise(near_y, near_y - p.y + view.lift) /
            view.depth_after_rise(near_y, view.lift);
    return p;
  }
};

/// @brief The card of @p sprite drawn with @p world (`view_transform()`) in
///        @p view, standing on the local point @p floor, or none: it has no
///        depth, or the view does not look down along the rows of the grid.
inline std::optional<receding_card> receding_card_of(const sprite_component& sprite, const shown_sprite_image& shown,
    const transform2d& world, vec2 floor, const view_2d& view) {
  const float depth = sprite.ground_depth() * std::hypot(world.m01, world.m11);
  if (depth <= 0.0f || view.pitch != view_pitch::top || is_diagonal(view.heading))
    return std::nullopt;
  const float above = shown.set ? shown.size.y * shown.pivot.y : sprite.height() * sprite.pivot().y;
  receding_card card;
  card.near_y = world.apply(floor).y + depth * 0.5f;
  card.height = std::max(card.near_y - depth - world.apply({0.0f, -above}).y, 0.0f);
  return card;
}

} // namespace bdg::genie
