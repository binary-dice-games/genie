// MIT License © 2026 Binary Dice Games
/**
 * @file material_toolchain.hpp
 * @brief genie::toolchains::material_toolchain -- bakes a `.material` source
 *        file into the runtime `.mat` file `material_asset` loads
 *        (spec/13_asset_toolchains/DESIGN.md).
 */
#pragma once

#include "src/toolchains/toolchain.hpp"
#include "src/toolchains/toolchain_registry.hpp"

namespace bdg::genie::toolchains {

/**
 * Validates a material's source description and writes its runtime `.mat`.
 *
 * Registered under the name `"material"`. Expects one `"material"` source
 * role: a JSON file `{ "image": string, "color": [r, g, b, a],
 * "shader_name": string }` (every key optional). Writes
 * `<output_name>.mat` in the same shape with defaults filled in (white
 * color, empty image/shader), so the runtime loader never sees a partial
 * file. Fails on malformed JSON, a wrong-typed key or a color that isn't
 * four finite numbers.
 */
class material_toolchain : public toolchain {
 public:
  std::string name() const override { return "material"; }

  bool process(
      const toolchain_input& input,
      std::vector<std::filesystem::path>& outputs,
      std::string& error) const override;

  /// Renders the material's color as a swatch (checkerboard behind alpha).
  bool make_thumbnail(const toolchain_input& input, thumbnail_image& out) const override;
};

/// @brief Registers a `material_toolchain` under `"material"` into
///        @p registry.
void register_material_toolchain(toolchain_registry& registry);

} // namespace bdg::genie::toolchains
