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
 * @brief A parsed `.prefab` file.
 *
 * Fields: `"path"` (sandbox path), `"revision"` (read-only string: hex
 * content hash of the file, `""` until loaded). The parsed subtree is a
 * plain C++ member guarded by its own mutex, never a bison field, so a
 * synchronous load (`asset_manager::load_sync()`) and a background load can
 * never race on bison fields (DESIGN decision D7).
 */
class prefab_asset : public asset {
 public:
  explicit prefab_asset(bison::dynamic&& base) : asset(std::move(base)) {}

  /// @brief Read and parse the file. @return false if unreadable or invalid
  ///        (the previous content, if any, is kept).
  bool load_contents(const std::filesystem::path& resolved_path) override;

  /**
   * @brief Replace the content from prefab JSON text (no file involved).
   * @return false if @p text is not a valid prefab.
   */
  bool set_text(const std::string& text);

  /// @brief A fresh deep copy of the parsed subtree (ids 0), or null if not
  ///        loaded.
  std::shared_ptr<object> root_copy() const;

  /// @brief The exact file text last loaded.
  std::string text() const;

  /// @brief The content revision (hex hash of text()); empty if not loaded.
  std::string revision() const;

 private:
  mutable std::mutex content_mutex_;
  std::shared_ptr<const object> root_;
  std::string text_;
  std::string revision_;
};

/// @brief Hex FNV-1a 64-bit hash of @p text, the prefab revision format.
std::string prefab_content_hash(const std::string& text);

void register_prefab_asset();

} // namespace bdg::genie
