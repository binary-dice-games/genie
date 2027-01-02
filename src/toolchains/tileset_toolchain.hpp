// MIT License © 2026 Binary Dice Games
/**
 * @file tileset_toolchain.hpp
 * @brief genie::toolchains::tileset_toolchain -- generates a `.tileset` from
 *        its `.meta` and the file names of an atlas's source images
 *        (spec/30_tilemaps/DESIGN.md section 5.4), registered as
 *        `"tileset"`.
 */
#pragma once

#include "src/baked/tileset_definition.hpp"
#include "src/toolchains/toolchain.hpp"
#include "src/toolchains/toolchain_registry.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace bdg::genie::toolchains {

/**
 * @brief Id of the generated tile identified by @p key (its group, image and
 *        corners or stamp cell). A hash, so adding or removing other images
 *        never renumbers the tiles maps already store. In `[1, 2^23]`, exact
 *        even in the 32-bit floats script and RMI callers may pass.
 */
int32_t tileset_tile_id(const std::string& key);

/**
 * @brief Bakes the binary `<output_name>.tileset` (spec/40_binary_baked_assets).
 *
 * Sources: `"images"`, the atlas's image directory, and `"atlas"`, the
 * atlas's `.meta` (read for its `"slices"` and for how it names images,
 * `atlas_naming`). The `.meta` declares the grid, the atlas path, the property
 * schema, terrain and stamp groups, transition name patterns and per-tile
 * overrides; which tiles exist follows from the image names.
 */
class tileset_toolchain : public toolchain {
 public:
  std::string name() const override {
    return "tileset";
  }

  uint32_t output_version() const override {
    return baked::kTilesetFormatVersion;
  }

  bool process(const toolchain_input& input, std::vector<std::filesystem::path>& outputs,
      std::string& error) const override;
};

/// @brief Registers the `"tileset"` toolchain into @p registry.
void register_tileset_toolchain(toolchain_registry& registry);

} // namespace bdg::genie::toolchains
