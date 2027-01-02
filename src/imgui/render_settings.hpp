// MIT License © 2026 Binary Dice Games
/**
 * @file render_settings.hpp
 * @brief The `render.*` settings a viewport uses every frame, read from the
 *        configuration once per load of it (spec/66 CPU-7).
 */
#pragma once

#include "src/config/config.hpp"
#include "src/imgui/occlusion_pass.hpp"
#include "src/imgui/shadow_pass.hpp"
#include "src/math/texture_filter.hpp"
#include "src/render/geometry_batch.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace bdg::genie {

/// @brief The values, with their limits applied.
struct render_settings {
  shadow_quality shadows{};
  occlusion_quality occlusion{};
  int occlusion_samples = 1024;
  float occlusion_bias = 1.0f;
  size_t occlusion_max_edges = 4096;
  float shadow_scale = 0.5f;
  int shadow_max_casters = 256;
  int batch_textures = viewport::kTextureSlots;
  /// Of the whole game; none ("Auto"): each atlas's own.
  std::optional<texture_filter> filter;
  bool sprite_backlight = true;
  float backlight_strength = 0.15f;
  bool ambient_occlusion = true;
  int max_resolution = 0; ///< Of a game view's shorter side; 0: no limit.

  occlusion_params occlusion_map() const { return {occlusion_samples, occlusion_bias, occlusion_max_edges}; }
};

/// @brief Keeps `render_settings` until the configuration changes. One per
///        renderer (`gpu.state<render_settings_cache>()`).
class render_settings_cache {
 public:
  const render_settings& get() {
    const uint64_t revision = config::revision();
    if (revision != revision_) {
      revision_ = revision;
      settings_.shadows = parse_shadow_quality(config::get_as<std::string>("render.shadow_quality", "soft"));
      settings_.occlusion = parse_occlusion_quality(config::get_as<std::string>("render.occlusion_quality", "soft"));
      settings_.occlusion_samples = std::clamp(config::get_as<int32_t>("render.occlusion_resolution", 1024), 64, 4096);
      settings_.occlusion_bias = std::max(config::get_as<float>("render.occlusion_bias", 1.0f), 0.0f);
      settings_.occlusion_max_edges =
          static_cast<size_t>(std::max(config::get_as<int32_t>("render.occlusion_max_edges", 4096), 16));
      settings_.shadow_scale = std::clamp(config::get_as<float>("render.shadow_scale", 0.5f), 0.125f, 1.0f);
      settings_.shadow_max_casters = config::get_as<int32_t>("render.shadow_max_casters", 256);
      settings_.batch_textures = config::get_as<int32_t>("render.batch_textures", viewport::kTextureSlots);
      settings_.filter = texture_filter_named(config::get_as<std::string>("render.texture_filter", "Auto"));
      settings_.sprite_backlight = config::get_as<bool>("render.sprite_backlight", true);
      settings_.backlight_strength = std::clamp(config::get_as<float>("render.backlight_strength", 0.15f), 0.0f, 1.0f);
      settings_.ambient_occlusion = config::get_as<bool>("render.ambient_occlusion", true);
      const int32_t limit = config::get_as<int32_t>("render.max_resolution", 0);
      settings_.max_resolution = limit > 0 ? std::max(limit, 64) : 0;
    }
    return settings_;
  }

 private:
  render_settings settings_;
  uint64_t revision_ = 0; ///< Of the configuration `settings_` was read from.
};

} // namespace bdg::genie
