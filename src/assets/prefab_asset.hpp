// MIT License © 2026 Binary Dice Games
/**
 * @file prefab_asset.hpp
 * @brief genie::prefab_asset -- a `.prefab` file (a saved object subtree),
 *        registered as "PrefabAsset" (spec/24_prefabs/DESIGN.md section 3).
 */
#pragma once

#include "src/assets/asset.hpp"

#include <memory>
#include <mutex>
#include <string>

namespace bdg::genie {

class object;

/**
 * @brief A loaded `.prefab` file: the binary prefab document the `prefab`
 *        toolchain bakes (spec/40_binary_baked_assets).
 *
 * Fields: `"path"` (sandbox path), `"revision"` (read-only string: hex
 * content hash of the baked bytes, `""` until loaded). The parsed subtree
 * is a plain C++ member guarded by its own mutex, never a bison field, so a
 * synchronous load (`asset_manager::load_sync()`) and a background load can
 * never race on bison fields (DESIGN decision D7).
 */
class prefab_asset : public asset {
 public:
  explicit prefab_asset(bison::dynamic&& base) : asset(std::move(base)) {}

  /// @brief Read and decode the baked file. @return false if unreadable,
  ///        not a current baked prefab or invalid (the previous content, if
  ///        any, is kept).
  bool load_contents(const std::filesystem::path& resolved_path) override;

  /**
   * @brief Replace the content from baked `.prefab` bytes (no file
   *        involved). @return false if @p bytes are not a valid prefab.
   */
  bool set_baked(const std::string& bytes);

  /**
   * @brief Replace the content from prefab JSON source text, encoding it as
   *        the toolchain would. @return false if @p text is not a valid
   *        prefab.
   */
  bool set_text(const std::string& text);

  /// @brief A fresh deep copy of the parsed subtree (ids 0), or null if not
  ///        loaded.
  std::shared_ptr<object> root_copy() const;

  /// @brief The prefab as JSON source text (`to_prefab_text()`'s layout),
  ///        decoded from the baked content; empty if not loaded.
  std::string text() const;

  /// @brief The baked bytes last loaded or set.
  std::string baked() const;

  /// @brief The content revision (hex hash of baked()); empty if not loaded.
  std::string revision() const;

 private:
  mutable std::mutex content_mutex_;
  std::shared_ptr<const object> root_;
  std::string text_;
  std::string baked_;
  std::string revision_;
};

/// @brief Hex FNV-1a 64-bit hash of @p text (baked bytes), the prefab
///        revision format.
std::string prefab_content_hash(const std::string& text);

void register_prefab_asset();

} // namespace bdg::genie
