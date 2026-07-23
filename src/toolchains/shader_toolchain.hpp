// MIT License © 2026 Binary Dice Games
/**
 * @file shader_toolchain.hpp
 * @brief genie::toolchains::shader_toolchain -- bakes a `shader_asset`
 *        manifest (`src/assets/shader_asset.hpp`) from GLSL source via
 *        `glslc` (DESIGN.md §17), replacing the manual offline step DESIGN.md
 *        §16.1 originally documented.
 */
#pragma once

#include "src/toolchains/toolchain.hpp"
#include "src/toolchains/toolchain_registry.hpp"

#include <string>

namespace bdg::genie::toolchains {

/**
 * @brief Compiles a material shader's fragment stage into the
 *        `shader_asset`-consumable form (DESIGN.md §16/§17).
 *
 * Registered under the name `"shader"`. Expects a `"fragment"` source role
 * (GLSL source for `sdl3_gpu_renderer`, compiled to SPIR-V via `glslc`) and
 * optionally a `"fragment_es300"` role (hand-authored GLSL ES 300 source
 * for `web_deferred_renderer`, copied through verbatim -- genie never
 * compiles that stage itself, matching DESIGN.md §16.1). Writes
 * `<output_name>.frag.spv` (and `<output_name>.frag.es300` if provided)
 * plus `<output_name>.shader.json`, a manifest in exactly the shape
 * `shader_asset::load_contents()` expects: `"fragment_spv"`,
 * `"fragment_es300"`, and `"params"`/`"textures"` copied straight from the
 * `.meta` file's own `"shader_params"`/`"shader_textures"` fields (already
 * the same shape `shader_asset.cpp`'s `populate_params()`/
 * `populate_textures()` expect, since both are parsed by the same generic
 * `bison::extensions::from_json` machinery).
 */
class shader_toolchain : public toolchain {
 public:
  /// @param glslc_path Path to (or bare name of, if relying on `PATH`) the
  ///                    `glslc` executable.
  explicit shader_toolchain(std::string glslc_path);

  std::string name() const override {
    return "shader";
  }

  bool process(
      const toolchain_input& input,
      std::vector<std::filesystem::path>& outputs,
      std::string& error) const override;

 private:
  std::string glslc_path_;
};

/// @brief Registers a `shader_toolchain` (constructed with @p glslc_path)
///        under the name `"shader"` into @p registry.
void register_shader_toolchain(
    toolchain_registry& registry,
    std::string glslc_path);

} // namespace bdg::genie::toolchains
