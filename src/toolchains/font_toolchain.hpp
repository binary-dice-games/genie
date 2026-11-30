// MIT License © 2026 Binary Dice Games
/**
 * @file font_toolchain.hpp
 * @brief genie::toolchains::font_toolchain -- validates a TTF/OTF source font
 *        and installs it for the runtime (spec/13_asset_toolchains/DESIGN.md).
 */
#pragma once

#include "src/toolchains/toolchain.hpp"
#include "src/toolchains/toolchain_registry.hpp"

namespace bdg::genie::toolchains {

/**
 * Registered under `"font"`. Expects one `"font"` source role naming a
 * `.ttf`/`.otf`/`.ttc` file; checks its SFNT signature (the same check
 * `font_asset::load_contents()` makes, so a corrupt font fails the build
 * instead of the session) and copies it to `<output_name><extension>`.
 */
class font_toolchain : public toolchain {
 public:
  std::string name() const override { return "font"; }

  bool process(
      const toolchain_input& input,
      std::vector<std::filesystem::path>& outputs,
      std::string& error) const override;

  /// Renders "Abc" in the font.
  bool make_thumbnail(const toolchain_input& input, thumbnail_image& out) const override;
};

/// @brief Registers a `font_toolchain` under `"font"` into @p registry.
void register_font_toolchain(toolchain_registry& registry);

} // namespace bdg::genie::toolchains
