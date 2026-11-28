// MIT License © 2026 Binary Dice Games
/**
 * @file genie_log.hpp
 * @brief Process-wide, thread-safe engine log with severity levels and
 *        component tags, read by the editor's Log panel.
 *
 * Any subsystem calls `genie::log_info("physics", "...")` (or `log_write()`);
 * entries land in a bounded ring buffer that the editor's `log_window`
 * polls. Warnings and errors are also mirrored to `stderr`. Writing never
 * throws and never takes a session lock, so it is safe from any thread,
 * including render and asset-decode threads.
 */
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bdg::genie {

/// @brief Severity, ordered from least to most severe.
enum class log_level { debug = 0, info, warning, error };

/// @brief Display name of @p level ("debug", "info", "warning", "error").
const char* log_level_name(log_level level);

/// @brief The level named @p name ("debug", "info", "warning", "error"),
///        or `std::nullopt` for anything else.
std::optional<log_level> parse_log_level(std::string_view name);

/// @brief Entries at @p level or above are also printed to stderr
///        (default `warning`). Every entry is recorded regardless. Any thread.
void set_log_echo_level(log_level level);

/// @name Well-known component tags
/// Free-form strings are accepted too; these keep spellings consistent.
/// @{
inline constexpr const char* kLogAssets = "assets";
inline constexpr const char* kLogAudio = "audio";
inline constexpr const char* kLogEditor = "editor";
inline constexpr const char* kLogInput = "input";
inline constexpr const char* kLogPhysics = "physics";
inline constexpr const char* kLogRendering = "rendering";
inline constexpr const char* kLogScene = "scene";
inline constexpr const char* kLogScripting = "scripting";
/// @}

/// @brief One recorded message.
struct log_entry {
  std::uint64_t seq = 0;      ///< Monotonic, starts at 1.
  std::int64_t time_ms = 0;   ///< Wall clock, ms since the Unix epoch.
  log_level level = log_level::info;
  std::string component;
  std::string message;
};

/// @brief Which entries `log_snapshot()` returns. Empty fields match all.
struct log_filter {
  log_level min_level = log_level::debug;
  std::string component;   ///< Exact component, empty = any.
  std::string text;        ///< Case-insensitive substring of the message.
};

/// @brief Records a message. Thread-safe, never throws.
void log_write(log_level level, std::string_view component,
               std::string_view message);

inline void log_debug(std::string_view component, std::string_view message) {
  log_write(log_level::debug, component, message);
}
inline void log_info(std::string_view component, std::string_view message) {
  log_write(log_level::info, component, message);
}
inline void log_warning(std::string_view component, std::string_view message) {
  log_write(log_level::warning, component, message);
}
inline void log_error(std::string_view component, std::string_view message) {
  log_write(log_level::error, component, message);
}

/// @brief Sequence number of the newest entry (0 if none ever written).
///        Cheap; lets a reader poll for changes.
std::uint64_t log_sequence();

/// @brief The newest entries matching @p filter, oldest first.
/// @param limit Maximum number of entries returned (the newest @p limit).
std::vector<log_entry> log_snapshot(const log_filter& filter,
                                    std::size_t limit = 1000);

/// @brief Every distinct component written so far, sorted.
std::vector<std::string> log_components();

/// @brief Drops all entries. The sequence keeps counting, so pollers notice.
void log_clear();

/// @brief Max entries kept; the oldest are dropped first.
inline constexpr std::size_t kLogCapacity = 5000;

} // namespace bdg::genie
