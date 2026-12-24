// MIT License © 2026 Binary Dice Games
/**
 * @file world_toolchain.hpp
 * @brief genie::toolchains::world_toolchain -- bakes a `.world` JSON source
 *        into the binary `.world` the engine loads (docs/worlds.md).
 */
#pragma once

#include "src/baked/world_definition.hpp"
#include "src/toolchains/toolchain.hpp"
#include "src/toolchains/toolchain_registry.hpp"

namespace bdg::genie::toolchains {

/// Registered under `"world"`. Expects one `"world"` source role naming a
/// `.world` JSON file; validates it and writes `<output_name>.world`.
class world_toolchain : public toolchain {
 public:
  std::string name() const override {
    return "world";
  }

  uint32_t output_version() const override {
    return kWorldFormatVersion;
  }

  bool supports_thumbnail() const override {
    return false;
  }

  bool process(
      const toolchain_input& input,
      std::vector<std::filesystem::path>& outputs,
      std::string& error) const override;
};

/// @brief Registers a `world_toolchain` into @p registry.
void register_world_toolchain(toolchain_registry& registry);

} // namespace bdg::genie::toolchains
