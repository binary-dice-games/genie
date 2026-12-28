// MIT License © 2026 Binary Dice Games
/**
 * @file scene_toolchain.hpp
 * @brief Bakes scene source JSON into the binary `.scene` the engine loads
 *        (spec/40_binary_baked_assets/DESIGN.md "Baked scenes"), and writes
 *        scene sources for the editor.
 */
#pragma once

#include "src/source_tree/source_tree.hpp"
#include "src/toolchains/toolchain.hpp"
#include "src/toolchains/toolchain_registry.hpp"

#include <filesystem>
#include <string>

namespace bdg::genie::toolchains {

/// @brief `"toolchain": "scene"`: one `"scene"` source (scene JSON) to
///        `<name>.scene`.
class scene_toolchain : public toolchain {
 public:
  std::string name() const override {
    return "scene";
  }
  uint32_t output_version() const override {
    return 1;
  }
  bool process(
      const toolchain_input& input,
      std::vector<std::filesystem::path>& outputs,
      std::string& error) const override;
};

void register_scene_toolchain(toolchain_registry& registry);

/**
 * @brief Write @p text as the scene source `<source_dir>/<path>` and, unless
 *        it already names the scene toolchain, its `.meta`.
 * @return false with @p error set if the path escapes @p source_dir or a
 *         file cannot be written.
 */
bool save_scene_source(
    const source_tree& sources,
    const std::string& path,
    const std::string& text,
    std::string& error);

} // namespace bdg::genie::toolchains
