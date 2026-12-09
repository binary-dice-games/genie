// MIT License © 2026 Binary Dice Games
/**
 * @file builtin_toolchains.hpp
 * @brief Registers every toolchain genie ships, for the asset processor CLI
 *        and the `genie` app's in-process rebake.
 */
#pragma once

#include "src/toolchains/toolchain_registry.hpp"

#include <string>

namespace bdg::genie::toolchains {

/**
 * @brief Register every built-in toolchain: shader, postfx, texture_atlas,
 *        tileset, tileset_definition, font, script, animation, input_map,
 *        prefab and copy.
 * @param glslc  `glslc` executable the shader toolchain runs (only needed
 *               when a project bakes shaders).
 */
void register_builtin_toolchains(toolchain_registry& registry, const std::string& glslc = "glslc");

} // namespace bdg::genie::toolchains
