// MIT License © 2026 Binary Dice Games
/**
 * @file platform.hpp
 * @brief What the game runs on -- operating system, phone or desktop, touch
 *        screen, how powerful -- and the project settings that go with it
 *        (docs/platforms.md).
 *
 * A platform is described by tags. A project's `"platforms"` holds one group
 * of settings per tag; the groups whose tag applies are merged over the
 * project's `"settings"` before anything reads the configuration.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace bdg::genie::platform {

/// @brief A platform and its capabilities.
struct info {
  /// `windows`, `linux`, `macos`, `android`, `ios` or `browser`.
  std::string os = "linux";
  bool mobile = false; ///< A phone or tablet, in its browser too.
  bool touch = false;  ///< The main pointer is a finger, not a mouse.
  /// `low`, `medium` or `high`: a guess from the cores and the memory.
  std::string quality = "high";
  int32_t cpu_cores = 0; ///< Logical cores, 0 if unknown.
  int32_t memory_mb = 0; ///< System memory, 0 if unknown; browsers round it and stop at 8 GB.
  bool simulated = false; ///< Set by `--platform`, so not what the hardware says.

  /// @brief The tags that apply, from general to specific: `desktop` or
  ///        `mobile`, the os, `touch`, the quality.
  std::vector<std::string> tags() const;
  /// @brief Is @p tag one of tags()?
  bool has(const std::string& tag) const;

  bool operator==(const info&) const = default;
};

/// @brief Every tag there is.
const std::vector<std::string>& all_tags();
bool is_tag(const std::string& tag);

/// @brief Look at the machine. Needs neither a window nor SDL's video.
info detect();

/// @brief The quality for @p machine's cores, memory and kind.
std::string estimate_quality(const info& machine);

/**
 * @brief @p base with the comma-separated @p tags of `--platform` applied.
 *
 * An os also sets what is usual for it (`android` and `ios`: a phone with a
 * touch screen; `windows`, `linux`, `macos`: neither), as do `mobile` (with
 * touch) and `desktop` (without), whatever the order. Nothing given for the
 * quality: @p base's, or `medium` where a phone is simulated on a desktop.
 * @throws std::runtime_error naming an unknown tag, or two that exclude each
 *         other.
 */
info with_tags(info base, const std::string& tags);

/// @brief The platform of this process: detect()'s until set_current().
const info& current();
/// @brief Replace current(). Call before other threads start, as with
///        `config::load_layers()`.
void set_current(info platform);

/**
 * @brief The groups of a project's @p platforms that apply to @p platform, in
 *        the order of its tags: config layers, later ones win.
 */
std::vector<bison::dynamic_ptr> settings_layers(const bison::dynamic_ptr& platforms, const info& platform);

} // namespace bdg::genie::platform
