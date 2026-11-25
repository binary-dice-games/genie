// MIT License © 2026 Binary Dice Games
/**
 * @file toolchain.hpp
 * @brief genie::toolchains::toolchain -- the interface a build-time asset
 *        baking step implements, plus the input bundle `asset_processor`
 *        (spec/13_asset_toolchains/DESIGN.md) builds for each stale asset it
 *        dispatches.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie::toolchains {

/**
 * @brief Everything one `toolchain::process()` call needs to bake a single
 *        asset, resolved and validated by `asset_processor` ahead of time.
 */
struct toolchain_input {
  /// Base filename (no extension) baked outputs should be named after --
  /// already defaulted to the owning `.meta` file's stem by
  /// `parse_asset_meta()` if the `.meta` didn't set `"output_name"` itself.
  std::string output_name;

  /// The full parsed `.meta` document, for toolchain-specific fields beyond
  /// the generic `"toolchain"`/`"sources"`/`"output_name"` ones (e.g. the
  /// shader toolchain's `"shader_params"`/`"shader_textures"`).
  bison::dynamic_ptr meta;

  /// Role (from the `.meta`'s `"sources"` array) -> resolved, existing,
  /// sandbox-checked absolute path. A toolchain looks up the roles it
  /// understands (e.g. `"fragment"`) directly; an unrecognized or missing
  /// role is the toolchain's own error to report.
  std::unordered_map<std::string, std::filesystem::path> sources;

  /// Absolute directory to write baked output files into. Already exists
  /// (created by `asset_processor` before dispatch) -- `process()` does not
  /// need to create it itself.
  std::filesystem::path output_dir;
};

/**
 * @brief A named build-time asset baking step (e.g. `"shader"`).
 *
 * Registered by name into a `toolchain_registry` and looked up by the
 * `"toolchain"` field of a `.meta` file. `asset_processor` dispatches
 * `process()` calls onto its own thread pool, so a `toolchain` instance
 * must be safe to call concurrently from multiple threads at once --
 * `process()` is `const` and must not touch any mutable shared state beyond
 * @p input and its own locals.
 */
class toolchain {
 public:
  virtual ~toolchain() = default;

  /// @brief The name a `.meta` file's `"toolchain"` field must match to
  ///        select this toolchain (e.g. `"shader"`).
  virtual std::string name() const = 0;

  /**
   * @brief Bake the asset described by @p input.
   *
   * @param input    Resolved sources/output directory/parsed meta (see
   *                 `toolchain_input`'s doc comment).
   * @param outputs  On success, every file this call wrote (absolute
   *                 paths) is appended here -- `asset_processor` persists
   *                 this list so a later run can detect one being deleted
   *                 out from under the cache and rebake it.
   * @param error    On failure, set to a human-readable message.
   * @return `true` on success, `false` on failure (with @p error set).
   */
  virtual bool process(
      const toolchain_input& input,
      std::vector<std::filesystem::path>& outputs,
      std::string& error) const = 0;
};

/// @brief Convenience alias, mirroring `asset_ptr`/`toolchain_ptr`-style
///        naming used elsewhere in genie.
using toolchain_ptr = std::shared_ptr<toolchain>;

} // namespace bdg::genie::toolchains
