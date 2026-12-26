// MIT License © 2026 Binary Dice Games
/**
 * @file asset_meta.hpp
 * @brief genie::toolchains::asset_meta -- parsed contents of a source
 *        asset's `.meta` file (spec/13_asset_toolchains/DESIGN.md).
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie::toolchains {

/// @brief One entry of a `.meta` file's `"sources"` array: a role name (the
///        toolchain-specific key a `toolchain` looks the resolved path up
///        by, e.g. `"fragment"`) and a path relative to the `.meta` file's
///        own directory.
struct asset_meta_source {
  std::string role;
  std::string relative_path;
};

/// @brief A `.meta` file's `"import"` section: the sources of this and maybe
///        other assets are generated from files of another tool, before baking
///        (spec/65_import_pipeline/DESIGN.md section 3).
struct asset_import {
  std::string importer;             ///< A name in the importer registry.
  std::vector<std::string> sources; ///< At least one, relative to the `.meta`.
  std::string options = "{}";       ///< The `"options"` object as JSON text.
};

/**
 * @brief Parsed contents of a `.meta` file.
 *
 * `.meta` files are plain JSON, parsed via `bison::extensions::from_json`
 * (the same helper `shader_asset.cpp` already uses):
 * @code
 * {
 *   "toolchain": "shader",
 *   "sources": [ { "role": "fragment", "path": "demo_tint.frag.glsl" } ],
 *   "output_name": "demo_tint",
 *   ... toolchain-specific fields ...
 * }
 * @endcode
 *
 * `"sources"` is deliberately an array of `{role, path}` objects rather
 * than a JSON object keyed by role name: `bison::key_t` is a one-way hash
 * (`bison_common.hpp`), so a JSON *object key* read at runtime can't be
 * recovered as a string afterward without registering it via the `_rkey`
 * literal -- but a JSON *string value* (`"role": "fragment"`) round-trips
 * through a bison field exactly. This mirrors `shader_asset.cpp`'s own
 * `"params"`/`"textures"` arrays-of-descriptor-objects.
 */
struct asset_meta {
  /// The registered `toolchain::name()` this asset bakes through. Empty, as
  /// is `sources`, for a `.meta` that only holds an `"import"`: it is no asset.
  std::string toolchain;

  /// At least one entry (`parse_asset_meta()` rejects an empty array).
  std::vector<asset_meta_source> sources;

  /// The `"import"` section, if any.
  std::optional<asset_import> import_section;

  /// Base filename baked outputs should be named after. Defaults to the
  /// `.meta` file's own stem when the file doesn't set `"output_name"`.
  std::string output_name;

  /// `"thumbnail"` (bool, default true): whether the toolchain should
  /// auto-generate a `<output>.thumbnail.png` preview for the asset panel.
  /// A hand-made `<meta stem>.thumbnail.png` next to the `.meta` is used
  /// regardless of this flag.
  bool thumbnail = true;

  /// The full parsed document, for toolchain-specific fields beyond the
  /// generic ones above (e.g. the shader toolchain's `"shader_params"`/
  /// `"shader_textures"`).
  bison::dynamic_ptr raw;
};

/**
 * @brief Parse the `.meta` file at @p meta_path.
 * @param meta_path Path to the `.meta` file.
 * @param error     Set to a human-readable message on failure.
 * @return The parsed `asset_meta`, or `std::nullopt` if @p meta_path
 *         couldn't be read, wasn't valid JSON, or was missing/malformed
 *         required fields (`"toolchain"`; a non-empty `"sources"` array
 *         whose entries all have non-empty `"role"`/`"path"` strings; both
 *         may be absent beside a valid `"import"`).
 */
std::optional<asset_meta> parse_asset_meta(
    const std::filesystem::path& meta_path,
    std::string& error);

} // namespace bdg::genie::toolchains
