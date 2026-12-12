// MIT License © 2026 Binary Dice Games
/**
 * @file letterbox.hpp
 * @brief Fitting a fixed aspect ratio inside an area, leaving bars.
 */
#pragma once

#include <cmath>

#include "src/math/rect.hpp"

namespace bdg::genie {

/**
 * @brief The largest rectangle of ratio @p aspect (width / height) centred in
 *        an area of @p area pixels, snapped to whole pixels.
 * @return Offsets from the area's top-left corner. The whole area when
 *         @p aspect or either side of @p area is not positive.
 */
inline rect fit_aspect(vec2 area, float aspect) {
  if (!(aspect > 0.0f) || !(area.x > 0.0f) || !(area.y > 0.0f))
    return rect{{0.0f, 0.0f}, area};
  vec2 size = area;
  if (area.x > area.y * aspect)
    size.x = std::round(area.y * aspect); // bars left and right
  else
    size.y = std::round(area.x / aspect); // bars above and below
  const vec2 min{std::floor((area.x - size.x) / 2.0f), std::floor((area.y - size.y) / 2.0f)};
  return rect{min, {min.x + size.x, min.y + size.y}};
}

} // namespace bdg::genie
