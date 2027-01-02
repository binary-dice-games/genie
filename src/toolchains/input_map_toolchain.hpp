// MIT License © 2026 Binary Dice Games
/**
 * @file input_map_toolchain.hpp
 * @brief genie::toolchains::input_map_toolchain -- bakes a JSON or YAML
 *        input-map source into the binary `.inputmap`
 *        `input_manager::load_action_maps()` reads
 *        (spec/40_binary_baked_assets, spec/12_input/DESIGN.md).
 */
#pragma once

#include "src/toolchains/toolchain.hpp"
#include "src/toolchains/toolchain_registry.hpp"

namespace bdg::genie::toolchains {

/**
 * Registered under `"input_map"`. Expects one `"input_map"` source role: a
 * `.json`, `.yaml` or `.yml` file shaped `{"action_maps": [...]}`, chosen by
 * extension. Validates every map (an error names the map, action, binding
 * and field) and writes `<output_name>.inputmap`.
 */
class input_map_toolchain : public toolchain {
 public:
  std::string name() const override {
    return "input_map";
  }

  uint32_t output_version() const override {
    return 2;
  }

  bool supports_thumbnail() const override {
    return false;
  }

  bool process(
      const toolchain_input& input,
      std::vector<std::filesystem::path>& outputs,
      std::string& error) const override;
};

/// @brief Registers an `input_map_toolchain` into @p registry.
void register_input_map_toolchain(toolchain_registry& registry);

} // namespace bdg::genie::toolchains
