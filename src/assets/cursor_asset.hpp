// MIT License © 2026 Binary Dice Games
/**
 * @file cursor_asset.hpp
 * @brief genie::cursor_asset -- a mouse cursor: an image or an animation and
 *        its hotspot, registered as "CursorAsset" in the "genie" bison
 *        namespace (spec/12_input/DESIGN.md "Mouse cursors").
 */
#pragma once

#include "src/assets/asset.hpp"
#include "src/baked/baked_cursor.hpp"

#include <memory>
#include <mutex>

namespace bdg::genie {

/**
 * @brief A baked `.cursor` file. `cursor_manager` shows it as the mouse
 *        cursor.
 *
 * Fields: `"path"`, and for tools the read-only `"size"`, `"hotspot"`,
 * `"frame_count"`, `"frame_rate"` and `"loop"`. The engine reads data().
 */
class cursor_asset : public asset {
 public:
  explicit cursor_asset(bison::dynamic&& base) : asset(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<cursor_asset>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Read a baked `.cursor`. @return false (keeping any previous
  ///        content) if unreadable or malformed.
  bool load_contents(const std::filesystem::path& resolved_path) override;

  /// @brief The content, never changed once returned; null until loaded.
  std::shared_ptr<const baked::cursor_data> data() const;

 private:
  mutable std::mutex data_mutex_;
  std::shared_ptr<const baked::cursor_data> data_;
};

/// @brief Register `cursor_asset` as `"CursorAsset"`. Safe to call more than
///        once.
void register_cursor_asset();

} // namespace bdg::genie
