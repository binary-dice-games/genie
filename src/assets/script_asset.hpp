// MIT License © 2026 Binary Dice Games
/**
 * @file script_asset.hpp
 * @brief genie::script_asset -- a game script (Python source), registered
 *        as "ScriptAsset" in the "genie" bison namespace
 *        (spec/23_scripting/DESIGN.md section 6.1).
 */
#pragma once

#include "src/assets/asset.hpp"

#include <cstdint>
#include <mutex>
#include <string>

namespace bdg::genie {

/**
 * @brief A script asset: UTF-8 Python source run by `script_manager`.
 *
 * Fields (registered by `register_script_asset()`):
 *  - `"path"` (`std::string`) -- resource-relative `.py` file, sandboxed like
 *    every other asset path.
 *  - `"language"` (`key_t`, `"python"`) -- the interpreter; only Python today
 *    (DESIGN 3.3).
 *  - `"revision"` (`int32_t`, read-only) -- bumped every time the source
 *    changes (a reload or `set_source()`); `script_manager` hot-reloads on
 *    change (DESIGN 8.5).
 *
 * `load_contents()` only reads and validates the text (size limit, UTF-8);
 * compiling needs the session's VM, which lives on the render thread, so
 * `script_manager` compiles on first use.
 */
class script_asset : public asset {
 public:
  /// @brief Largest accepted source, in bytes (DESIGN 5.5).
  static constexpr std::size_t kMaxSourceBytes = 1u << 20;

  explicit script_asset(bison::dynamic&& base) : asset(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<script_asset>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /**
   * @brief Read @p resolved_path as the script source.
   * @return false if the file is missing, larger than kMaxSourceBytes, or
   *         not valid UTF-8.
   */
  bool load_contents(const std::filesystem::path& resolved_path) override;

  /// @brief Copy of the current source text (thread-safe).
  std::string source() const;

  /**
   * @brief Replace the source in memory (editor, MCP, tests) and bump
   *        `"revision"`. Also a bison method (`set_source`).
   * @return false if @p text is too large or not valid UTF-8.
   */
  bool set_source(std::string text);

  /// @brief Current `"revision"` value.
  std::int32_t revision() const;

  /// @brief Whether @p text is valid UTF-8.
  static bool valid_utf8(const std::string& text);

 private:
  mutable std::mutex source_mutex_;
  std::string source_;
};

/// @brief Register `script_asset` as `"ScriptAsset"` (parent `"Asset"`).
void register_script_asset();

} // namespace bdg::genie
