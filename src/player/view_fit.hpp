// MIT License © 2026 Binary Dice Games
/**
 * @file view_fit.hpp
 * @brief How the player's game view uses a screen of another shape than the
 *        game's `video.width` x `video.height` (docs/platforms.md).
 */
#pragma once

#include "src/config/config.hpp"

#include <string>
#include <vector>

namespace bdg::genie {

/**
 * @brief Set up the Viewport @p view from `video.fit`.
 *
 * `"keep"`: the view keeps the game's ratio, with black bars. `"expand"`: it
 * fills the screen; the camera frames at least what it does at the game's
 * ratio and shows more on the longer axis.
 * @param dflt  What an unset or unknown value means; "" leaves @p view alone.
 */
inline void apply_view_fit(bison::dynamic& view, const std::string& dflt) {
  std::string fit = config::get_as<std::string>("video.fit", dflt);
  if (fit != "keep" && fit != "expand")
    fit = dflt;
  const auto width = config::get_as<int32_t>("video.width", 1280);
  const auto height = config::get_as<int32_t>("video.height", 720);
  if (fit.empty() || width <= 0 || height <= 0)
    return;
  view[bison::key_t{"reference_size"}] = std::vector<float>{static_cast<float>(width), static_cast<float>(height)};
  view[bison::key_t{"reference_expand"}] = fit == "expand";
}

} // namespace bdg::genie
