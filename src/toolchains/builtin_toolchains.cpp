// MIT License © 2026 Binary Dice Games
/// @file builtin_toolchains.cpp
#include "src/toolchains/builtin_toolchains.hpp"

#include "src/toolchains/animation_toolchain.hpp"
#include "src/toolchains/copy_toolchain.hpp"
#include "src/toolchains/cursor_toolchain.hpp"
#include "src/toolchains/font_toolchain.hpp"
#include "src/toolchains/input_map_toolchain.hpp"
#include "src/toolchains/postfx_toolchain.hpp"
#include "src/toolchains/prefab_toolchain.hpp"
#include "src/toolchains/scene_toolchain.hpp"
#include "src/toolchains/script_toolchain.hpp"
#include "src/toolchains/shader_toolchain.hpp"
#include "src/toolchains/strings_toolchain.hpp"
#include "src/toolchains/texture_atlas_toolchain.hpp"
#include "src/toolchains/tileset_definition_toolchain.hpp"
#include "src/toolchains/tileset_toolchain.hpp"
#include "src/toolchains/world_toolchain.hpp"

namespace bdg::genie::toolchains {

void register_builtin_toolchains(toolchain_registry& registry, const std::string& glslc) {
  register_shader_toolchain(registry, glslc);
  register_postfx_toolchain(registry, glslc);
  register_texture_atlas_toolchain(registry);
  register_tileset_toolchain(registry);
  register_tileset_definition_toolchain(registry);
  register_cursor_toolchain(registry);
  register_font_toolchain(registry);
  register_script_toolchain(registry);
  register_animation_toolchain(registry);
  register_input_map_toolchain(registry);
  register_prefab_toolchain(registry);
  register_scene_toolchain(registry);
  register_world_toolchain(registry);
  register_copy_toolchain(registry);
  register_strings_toolchain(registry);
}

} // namespace bdg::genie::toolchains
