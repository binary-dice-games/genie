// MIT License © 2026 Binary Dice Games
/**
 * @file tileset_definition_toolchain.hpp
 * @brief genie::toolchains::tileset_definition_toolchain -- bakes a
 *        hand-edited tileset definition (`<name>.tileset.json`) into the
 *        binary `.tileset`, and `save_tileset_source()`, the editor's path
 *        for persisting tileset edits (spec/40_binary_baked_assets/DESIGN.md
 *        "Tileset edits").
 */
#pragma once

#include "src/baked/tileset_definition.hpp"
#include "src/source_tree/source_tree.hpp"
#include "src/toolchains/toolchain.hpp"
#include "src/toolchains/toolchain_registry.hpp"

#include <filesystem>
#include <string>

namespace bdg::genie::toolchains {

/**
 * Registered under `"tileset_definition"`. Expects one `"definition"` source
 * role: tileset definition JSON (spec/30_tilemaps/DESIGN.md section 5.2).
 * Validates it (an error names the file) and writes `<output_name>.tileset`.
 * Free of image I/O, so the engine can rebake with it in-process.
 */
class tileset_definition_toolchain : public toolchain {
 public:
  std::string name() const override {
    return "tileset_definition";
  }

  uint32_t output_version() const override {
    return 2; // 2: buildings (spec/75_buildings)
  }

  bool supports_thumbnail() const override {
    return false;
  }

  bool process(
      const toolchain_input& input,
      std::vector<std::filesystem::path>& outputs,
      std::string& error) const override;
};

/// @brief Registers a `tileset_definition_toolchain` into @p registry.
void register_tileset_definition_toolchain(toolchain_registry& registry);

/**
 * @brief Persist an edited tileset: write @p def as
 *        `<source_dir>/<dir>/<stem>.tileset.json`, point
 *        `<source_dir>/<dir>/<stem>.meta` at it (a generator `.meta` is
 *        kept under `"generated_from"`, so its rules are not lost) and
 *        rebake into `<output_dir>/<path>`.
 * @param path  The baked tileset's resource-relative path
 *              (`"tilesets/village.tileset"`).
 * @return false with @p error set if a file cannot be written or the bake
 *         fails.
 */
bool save_tileset_source(
    const tileset_definition& def,
    const source_tree& sources,
    const std::filesystem::path& output_dir,
    const std::string& path,
    std::string& error);

} // namespace bdg::genie::toolchains
