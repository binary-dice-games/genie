// MIT License © 2026 Binary Dice Games
/**
 * @file animation_toolchain.hpp
 * @brief genie::toolchains::animation_toolchain -- bakes `.animation` JSON
 *        into the binary `.anim` the engine loads
 *        (spec/37_animation_system/DESIGN.md section 2.4).
 */
#pragma once

#include "src/animation/animation_data.hpp"
#include "src/toolchains/toolchain.hpp"
#include "src/toolchains/toolchain_registry.hpp"

namespace bdg::genie::toolchains {

/**
 * Registered under `"animation"`. Expects one `"animation"` source role
 * naming a `.animation` file; validates it (an error names the animation,
 * track and frame) and writes `<output_name>.anim`.
 */
class animation_toolchain : public toolchain {
 public:
  std::string name() const override {
    return "animation";
  }

  uint32_t output_version() const override {
    return kAnimationFormatVersion;
  }

  bool supports_thumbnail() const override {
    return false;
  }

  bool process(
      const toolchain_input& input,
      std::vector<std::filesystem::path>& outputs,
      std::string& error) const override;
};

/// @brief Registers an `animation_toolchain` into @p registry.
void register_animation_toolchain(toolchain_registry& registry);

} // namespace bdg::genie::toolchains
