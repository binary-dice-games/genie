// MIT License © 2026 Binary Dice Games
/**
 * @file postfx_toolchain.hpp
 * @brief genie::toolchains::postfx_toolchain -- bakes post-processing
 *        effects (spec/34_post_processing/DESIGN.md section 5.3).
 *
 * A `.meta` with `"toolchain": "postfx"` declares the effect (stage,
 * history, feedback, params, textures, passes) and lists one source per
 * pass, its `"role"` being the pass name. Per pass, the author's GLSL body
 * is wrapped in the generated prelude (`post_shader_prelude.hpp`) twice:
 * the `#version 450` unit is compiled with `glslc` to
 * `<output_name>.<pass>.frag.spv`, the `#version 330 core` unit is written
 * as `<output_name>.<pass>.frag.glsl` (validated, together with its
 * GLSL ES 3.00 rewrite, by `glslangValidator` when that is on `PATH`).
 * `<output_name>.postfx` is the binary manifest `post_effect_asset` loads
 * (spec/40_binary_baked_assets).
 *
 * A preset instead has a single `"preset"` source: a JSON file with
 * `"base"` (the base effect's manifest path) and `"param_values"`/
 * `"texture_values"`, baked to `<output_name>.postfx` after
 * validation.
 */
#pragma once

#include "src/toolchains/toolchain.hpp"
#include "src/toolchains/toolchain_registry.hpp"

#include <string>

namespace bdg::genie::toolchains {

class postfx_toolchain : public toolchain {
 public:
  /// @param glslc_path            `glslc` executable (as for the shader toolchain).
  /// @param glslang_validator_path `glslangValidator`, or empty to look it up on
  ///                               `PATH`; validation is skipped if absent.
  explicit postfx_toolchain(std::string glslc_path, std::string glslang_validator_path = "glslangValidator");

  std::string name() const override {
    return "postfx";
  }

  bool process(
      const toolchain_input& input,
      std::vector<std::filesystem::path>& outputs,
      std::string& error) const override;

  /// 2: the manifest is the first output, which names the thumbnail.
  uint32_t output_version() const override {
    return 2;
  }

 private:
  std::string glslc_path_;
  std::string glslang_validator_path_;
};

void register_postfx_toolchain(toolchain_registry& registry, std::string glslc_path);

} // namespace bdg::genie::toolchains
