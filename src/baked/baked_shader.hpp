// MIT License © 2026 Binary Dice Games
/**
 * @file baked_shader.hpp
 * @brief The sprite-shader manifest schema: binary baked `.shader` beside
 *        its SPIR-V (spec/40_binary_baked_assets/DESIGN.md). The source is a
 *        `.glsl` fragment shader plus the `.meta`'s `shader_params`/
 *        `shader_textures`; the JSON form below is the former manifest
 *        layout, kept for tests.
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bdg::genie::baked {

/// @brief Version of the baked `.shader` format. 2: `fragment_glsl` and
///        `prelude_version` (spec/63_shader_thumbnails).
inline constexpr uint32_t kShaderFormatVersion = 2;

/// @brief One declared uniform parameter.
struct shader_param_record {
  std::string name;
  int32_t component_count = 1;      ///< 1-4.
  std::vector<float> default_value; ///< Sized to component_count.
  std::string usage = "Custom";     ///< A `ShaderParamUsage` name.
  bool operator==(const shader_param_record&) const = default;
};

/// @brief The content of one shader manifest.
struct shader_data {
  std::string fragment_spv;               ///< SPIR-V file name beside it.
  std::vector<shader_param_record> params; ///< In declaration order.
  std::vector<std::string> textures;       ///< Texture slot names, in order.
  std::string fragment_glsl;               ///< GLSL 3.30 file name, or empty (older sources).
  /// `sprite_shader::kPreludeVersion` it was wrapped with; 0: a complete
  /// shader of the older form.
  int32_t prelude_version = 0;
  bool operator==(const shader_data&) const = default;
};

/// @brief The `ShaderParamUsage` names a manifest may use.
const std::vector<std::string>& shader_param_usages();

/// @brief Validate @p data (non-empty SPIR-V name and parameter names,
///        component counts 1-4, default values sized to them, known usages,
///        unique names).
/// @throws std::runtime_error describing the first problem.
void validate_shader(const shader_data& data);

/// @brief The baked `.shader` bytes of @p data.
std::vector<uint8_t> encode_shader(const shader_data& data);

/// @brief Inverse of encode_shader().
/// @throws baked_error on a bad or stale file.
shader_data decode_shader(const uint8_t* bytes, size_t size);

/// @brief Parse the JSON manifest form (`fragment_spv`, `params`
///        `[{name, component_count, default_value, usage}]`, `textures`
///        `[{name}]`). @throws std::runtime_error on invalid JSON.
shader_data shader_from_json(const std::string& text);

} // namespace bdg::genie::baked
