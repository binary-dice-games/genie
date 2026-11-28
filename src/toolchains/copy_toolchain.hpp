// MIT License © 2026 Binary Dice Games
/**
 * @file copy_toolchain.hpp
 * @brief genie::toolchains::copy_toolchain -- installs a source file into
 *        the baked tree unchanged (spec/13_asset_toolchains/DESIGN.md).
 */
#pragma once

#include "src/toolchains/toolchain.hpp"
#include "src/toolchains/toolchain_registry.hpp"

namespace bdg::genie::toolchains {

/**
 * Registered under `"copy"`. Expects one `"file"` source role and copies it
 * byte-for-byte to `<output_name><source extension>` -- for content the
 * engine reads as-is: sounds (`.wav`/`.mp3`/`.flac`), scenes (`.scene`),
 * prefabs, input maps, video files. Fails on a missing role, a directory
 * source, or a copy error.
 */
class copy_toolchain : public toolchain {
 public:
  std::string name() const override {
    return "copy";
  }

  bool process(
      const toolchain_input& input,
      std::vector<std::filesystem::path>& outputs,
      std::string& error) const override;
};

/// @brief Registers a `copy_toolchain` under `"copy"` into @p registry.
void register_copy_toolchain(toolchain_registry& registry);

} // namespace bdg::genie::toolchains
