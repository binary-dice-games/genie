// MIT License © 2026 Binary Dice Games
/**
 * @file shader_toolchain.hpp
 * @brief genie::toolchains::shader_toolchain -- bakes a `shader_asset`
 *        manifest (`src/assets/shader_asset.hpp`) from GLSL source via
 *        `glslc` (spec/13_asset_toolchains/DESIGN.md), replacing the manual
 *        offline step spec/03_assets/DESIGN.md's "Material shaders" section
 *        originally documented.
 */
#pragma once

#include "src/baked/baked_shader.hpp"
#include "src/toolchains/toolchain.hpp"
#include "src/toolchains/toolchain_registry.hpp"

#include <string>

namespace bdg::genie::toolchains {

/**
 * @brief Compiles a material shader's fragment stage into the
 *        `shader_asset`-consumable form (spec/03_assets/DESIGN.md's "Material
 *        shaders" section, spec/13_asset_toolchains/DESIGN.md).
 *
 * Registered under the name `"shader"`. Expects a `"fragment"` source role
 * (GLSL source for `sdl3_gpu_renderer`, compiled to SPIR-V via `glslc`);
 * other roles are ignored. Writes `<output_name>.frag.spv` plus
 * `<output_name>.shader`, a binary baked manifest
 * (`src/baked/baked_shader.hpp`): the SPIR-V file name and the `.meta`'s
 * `"shader_params"` (`{name, component_count, default_value, usage}`) and
 * `"shader_textures"` (`{name}`), validated (see
 * `baked::validate_shader()`).
 */
class shader_toolchain : public toolchain {
 public:
  /// @param glslc_path Path to (or bare name of, if relying on `PATH`) the
  ///                    `glslc` executable.
  explicit shader_toolchain(std::string glslc_path);

  std::string name() const override {
    return "shader";
  }

  /// 1: binary `.shader` manifest (spec/40_binary_baked_assets).
  uint32_t output_version() const override {
    return 1;
  }

  bool process(
      const toolchain_input& input,
      std::vector<std::filesystem::path>& outputs,
      std::string& error) const override;

 private:
  std::string glslc_path_;
};

/**
 * @brief The validated manifest for SPIR-V file @p fragment_spv from a
 *        shader `.meta`'s `"shader_params"`/`"shader_textures"` arrays.
 * @throws std::runtime_error on an invalid declaration.
 */
baked::shader_data shader_manifest_from_meta(const bison::dynamic_ptr& meta, const std::string& fragment_spv);

/// @brief Registers a `shader_toolchain` (constructed with @p glslc_path)
///        under the name `"shader"` into @p registry.
void register_shader_toolchain(
    toolchain_registry& registry,
    std::string glslc_path);

} // namespace bdg::genie::toolchains
