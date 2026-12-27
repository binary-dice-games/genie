// MIT License © 2026 Binary Dice Games
/**
 * @file light_selection.hpp
 * @brief Which lights a view uses when more are in view than the lighting
 *        pass takes (spec/66_performance_and_cleanup_review LGT-1).
 */
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <vector>

namespace bdg::genie {

/// @brief A light competing for a slot of the lighting pass.
struct light_rank {
  bool directional = false; ///< Kept before every Point light.
  float score = 0.0f; ///< Intensity x luminance x covered view area.
  uint32_t id = 0; ///< Object id: breaks ties.
  bool chosen_before = false; ///< Used by the last frame.
};

/// @brief How much a light used last frame is favoured, so two lights of
///        nearly equal weight do not swap back and forth.
inline constexpr float kLightHysteresis = 1.1f;

/**
 * @brief The indices of the @p limit most relevant of @p lights, in ascending
 *        order (so the chosen lights keep their original order). All of them
 *        when there are no more than @p limit.
 */
inline std::vector<size_t> select_lights(const std::vector<light_rank>& lights, size_t limit) {
  std::vector<size_t> order(lights.size());
  std::iota(order.begin(), order.end(), size_t{0});
  if (lights.size() <= limit)
    return order;
  const auto weight = [](const light_rank& l) { return l.chosen_before ? l.score * kLightHysteresis : l.score; };
  std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
    const light_rank &l = lights[a], &r = lights[b];
    if (l.directional != r.directional)
      return l.directional;
    if (weight(l) != weight(r))
      return weight(l) > weight(r);
    return l.id < r.id;
  });
  order.resize(limit);
  std::sort(order.begin(), order.end());
  return order;
}

} // namespace bdg::genie
