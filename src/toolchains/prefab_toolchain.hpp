// MIT License © 2026 Binary Dice Games
/**
 * @file prefab_toolchain.hpp
 * @brief genie::toolchains::prefab_toolchain -- bakes a `.prefab` JSON
 *        source into the binary `.prefab` `prefab_asset` loads
 *        (spec/40_binary_baked_assets, spec/24_prefabs/DESIGN.md).
 */
#pragma once

#include "src/source_tree/source_tree.hpp"
#include "src/toolchains/toolchain.hpp"
#include "src/toolchains/toolchain_registry.hpp"

namespace bdg::genie::toolchains {

/**
 * Registered under `"prefab"`. Expects one `"prefab"` source role: prefab
 * JSON. Validates the document (an error names the file and the node) and
 * writes `<output_name>.prefab`. Needs no engine classes, so it runs in the
 * asset processor and in-process in the editor alike.
 */
class prefab_toolchain : public toolchain {
 public:
  std::string name() const override {
    return "prefab";
  }

  uint32_t output_version() const override {
    return 1;
  }

  bool supports_thumbnail() const override {
    return false;
  }

  bool process(
      const toolchain_input& input,
      std::vector<std::filesystem::path>& outputs,
      std::string& error) const override;
};

/// @brief Registers a `prefab_toolchain` into @p registry.
void register_prefab_toolchain(toolchain_registry& registry);

/**
 * @brief Writes prefab JSON @p text as the source `<source_dir>/<path>` and
 *        gives it a `"prefab"` `.meta` (replacing a missing one, or the
 *        `"copy"` one prefabs had before they were baked), so the next
 *        rebake reproduces the baked file the editor wrote.
 * @param path Resource-relative prefab path; absolute or escaping paths
 *        are refused.
 * @return false, with @p error set, if a file cannot be written.
 */
bool save_prefab_source(
    const source_tree& sources,
    const std::string& path,
    const std::string& text,
    std::string& error);

/**
 * @brief Removes the source `<source_dir>/<path>` and its `.meta` when that
 *        meta is a `"prefab"` one, so a deleted prefab does not come back
 *        at the next rebake. Missing files and unsafe paths are ignored.
 */
void delete_prefab_source(const source_tree& sources, const std::string& path);

} // namespace bdg::genie::toolchains
