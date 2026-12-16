// MIT License © 2026 Binary Dice Games
/**
 * @file baked_postfx.hpp
 * @brief The post-effect manifest schema: binary baked `.postfx` beside its
 *        per-pass shaders (spec/40_binary_baked_assets/DESIGN.md,
 *        spec/34_post_processing/DESIGN.md section 5.3). One record covers
 *        both an effect and a preset (`base` set). The JSON form is the
 *        former `.postfx.json` manifest layout: the `postfx` toolchain builds
 *        it before encoding, and tests use it to write fixtures.
 */
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace bdg::genie::baked {

/// @brief Version of the baked `.postfx` format.
inline constexpr uint32_t kPostfxFormatVersion = 1;

/// @brief One declared parameter.
struct postfx_param_record {
  std::string name;
  int32_t component_count = 1;
  std::vector<float> default_value;
  std::string display_name;
  std::string description;
  std::string kind = "Float";
  bool has_range = false;
  float min = 0.0f;
  float max = 1.0f;
  std::vector<std::string> options;
  bool operator==(const postfx_param_record&) const = default;
};

/// @brief One declared texture.
struct postfx_texture_record {
  std::string name;
  std::string default_path;
  std::string filter = "Linear"; ///< `Linear` or `Nearest`.
  std::string wrap = "Clamp";    ///< `Clamp` or `Repeat`.
  bool operator==(const postfx_texture_record&) const = default;
  std::string display_name; ///< Empty: show the name.
  std::string description;
};

/// @brief One pass.
struct postfx_pass_record {
  std::string name;
  bool viewport_scale = false;
  float scale = 1.0f;            ///< Unused with viewport_scale.
  std::string format = "Auto";   ///< `Auto`, `LDR` or `HDR`.
  std::vector<std::string> inputs;
  std::string fragment_spv;      ///< File names beside the manifest.
  std::string fragment_glsl;
  bool operator==(const postfx_pass_record&) const = default;
};

/// @brief The content of one `.postfx`: an effect, or a preset of one.
struct postfx_data {
  int32_t prelude_version = 0;
  std::string display_name, description, category;
  // Effect (empty `base`):
  std::string stage = "Final";   ///< `Scene` or `Final`.
  int32_t history = 0;
  bool feedback = false;
  std::vector<postfx_param_record> params;
  std::vector<postfx_texture_record> textures;
  std::vector<postfx_pass_record> passes;
  // Preset:
  std::string base;              ///< The base effect's `.postfx` path.
  std::map<std::string, std::vector<float>> param_values;
  std::map<std::string, std::string> texture_values;
  bool operator==(const postfx_data&) const = default;

  bool is_preset() const {
    return !base.empty();
  }
};

/// @brief The baked `.postfx` bytes of @p data.
std::vector<uint8_t> encode_postfx(const postfx_data& data);

/// @brief Inverse of encode_postfx().
/// @throws baked_error on a bad or stale file.
postfx_data decode_postfx(const uint8_t* bytes, size_t size);

/**
 * @brief Parse the JSON manifest form. Lenient like the former loader:
 *        absent keys take their defaults, a scalar `default_value` is one
 *        component; structural checks are the loader's.
 * @throws std::runtime_error on invalid JSON or a non-object root.
 */
postfx_data postfx_from_json(const std::string& text);

} // namespace bdg::genie::baked
