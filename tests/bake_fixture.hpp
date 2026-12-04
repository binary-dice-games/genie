// MIT License © 2026 Binary Dice Games
/**
 * @file bake_fixture.hpp
 * @brief Test helpers that produce baked resources from JSON source text
 *        (spec/40_binary_baked_assets PLAN step 1), so tests never
 *        hand-write a baked file.
 */
#pragma once

#include "src/baked/baked_atlas.hpp"
#include "src/baked/baked_input_map.hpp"
#include "src/baked/baked_material.hpp"
#include "src/baked/baked_postfx.hpp"
#include "src/baked/baked_prefab.hpp"
#include "src/baked/baked_shader.hpp"
#include "src/baked/tileset_definition.hpp"
#include "src/toolchains/rebake.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace bdg::genie::test {

/// @brief The baked `.mat` bytes of `.material` JSON @p source.
inline std::string baked_material(const std::string& source) {
  const auto bytes = baked::encode_material(baked::material_from_json(source));
  return std::string(bytes.begin(), bytes.end());
}

/// @brief Write the baked `.mat` of JSON @p source to @p path.
inline void write_baked_material(const std::filesystem::path& path, const std::string& source) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary | std::ios::trunc) << baked_material(source);
}

/// @brief The baked `.atlas` bytes of a JSON atlas manifest @p manifest
///        (`baked::atlas_from_json()`).
inline std::string baked_atlas(const std::string& manifest) {
  const auto bytes = baked::encode_atlas(baked::atlas_from_json(manifest));
  return std::string(bytes.begin(), bytes.end());
}

/// @brief Write the baked `.atlas` of JSON manifest @p manifest to @p path.
inline void write_baked_atlas(const std::filesystem::path& path, const std::string& manifest) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary | std::ios::trunc) << baked_atlas(manifest);
}

/// @brief The baked `.shader` bytes of a JSON shader manifest @p manifest
///        (`baked::shader_from_json()`), not validated so tests can probe
///        the loader's own checks.
inline std::string baked_shader(const std::string& manifest) {
  const auto bytes = baked::encode_shader(baked::shader_from_json(manifest));
  return std::string(bytes.begin(), bytes.end());
}

/// @brief The baked `.inputmap` bytes of a JSON `{"action_maps": [...]}`
///        source @p source (validated, as the `input_map` toolchain does).
inline std::string baked_input_map(const std::string& source) {
  const auto bytes = baked::encode_input_maps(baked::input_maps_from_json(source));
  return std::string(bytes.begin(), bytes.end());
}

/// @brief The baked `.postfx` bytes of a JSON post-effect manifest
///        @p manifest (`baked::postfx_from_json()`; not validated, so tests
///        can probe the loader's own checks).
inline std::string baked_postfx(const std::string& manifest) {
  const auto bytes = baked::encode_postfx(baked::postfx_from_json(manifest));
  return std::string(bytes.begin(), bytes.end());
}

/// @brief The baked `.prefab` bytes of prefab JSON @p source (validated, as
///        the `prefab` toolchain does).
inline std::string baked_prefab(const std::string& source) {
  const auto bytes = baked::encode_prefab(baked::prefab_document_from_text(source));
  return std::string(bytes.begin(), bytes.end());
}

/// @brief The baked `.tileset` bytes of tileset definition JSON @p source
///        (parsed and validated as the `tileset_definition` toolchain
///        does); fails the test if @p source is invalid.
inline std::string baked_tileset(const std::string& source) {
  tileset_definition def;
  std::string error;
  EXPECT_TRUE(parse_tileset(source, def, error)) << error;
  const auto bytes = baked::encode_tileset(def);
  return std::string(bytes.begin(), bytes.end());
}

/// @brief Write the baked `.tileset` of definition JSON @p source to @p path.
inline void write_baked_tileset(const std::filesystem::path& path, const std::string& source) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary | std::ios::trunc) << baked_tileset(source);
}

/**
 * @brief Bake JSON (or other) source @p text with @p toolchain into
 *        @p output_dir as `<name>.<baked ext>` (see
 *        `toolchains::bake_source_text()`); fails the test on a bake error.
 */
inline void bake_fixture(
    const std::string& toolchain,
    const std::string& role,
    const std::string& source_ext,
    const std::string& text,
    const std::filesystem::path& output_dir,
    const std::string& name) {
  std::string error;
  EXPECT_TRUE(toolchains::bake_source_text(toolchain, role, source_ext, text, output_dir, name, error)) << error;
}

} // namespace bdg::genie::test
