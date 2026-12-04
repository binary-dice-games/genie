// MIT License © 2026 Binary Dice Games
/**
 * @file baked_material.hpp
 * @brief The material schema: `.material` JSON source and binary baked
 *        `.mat` (spec/40_binary_baked_assets/DESIGN.md).
 */
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace bdg::genie::baked {

/// @brief Version of the baked `.mat` format.
inline constexpr uint32_t kMaterialFormatVersion = 1;

/// @brief The content of one material.
struct material_data {
  std::string image;       ///< "<atlas path>#<image name>", or empty.
  std::array<float, 4> color{1.0f, 1.0f, 1.0f, 1.0f};
  std::string shader_name; ///< Lookup name of a shader asset, or empty.
  float emissive = 0.0f;   ///< [0, 1].
  bool operator==(const material_data&) const = default;
};

/**
 * @brief Parse and validate `.material` JSON (`image`, `color` of four
 *        finite numbers, `shader_name`, `emissive` in [0, 1]; all optional).
 * @throws std::runtime_error describing the first problem.
 */
material_data material_from_json(const std::string& text);

/// @brief The `.material` JSON source text of @p data.
std::string material_to_json(const material_data& data);

/// @brief The baked `.mat` bytes of @p data.
std::vector<uint8_t> encode_material(const material_data& data);

/// @brief Inverse of encode_material().
/// @throws baked_error on a bad or stale file.
material_data decode_material(const uint8_t* bytes, size_t size);

} // namespace bdg::genie::baked
