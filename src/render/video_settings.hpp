// MIT License © 2026 Binary Dice Games
/**
 * @file video_settings.hpp
 * @brief Player video settings (`video.fullscreen`, `video.vsync`,
 *        `video.resolution`, `video.display_mode`; spec/44_game_ui/DESIGN.md
 *        section 8.2) handed from the settings applier to the renderer.
 *
 * The settings applier records requests on a `video_settings_state`; the
 * renderer takes them once per frame and applies them to its window
 * (`deferred_capable_renderer::apply_video_request()`), and publishes the
 * display's modes back for the selector's `Resolutions`/`DisplayModes`
 * option sources. Thread-safe.
 */
#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief A window size or fullscreen display mode.
struct display_mode {
  int width = 0;
  int height = 0;
  float refresh_rate = 0.0f; ///< Hz; 0 = unspecified.

  bool operator==(const display_mode&) const = default;
};

/// @brief `"1920x1080"`.
std::string format_resolution(const display_mode& mode);
/// @brief `"1920x1080@60"` (the refresh rate rounded to 0.01 Hz, without
///        trailing zeros); `"1920x1080"` when it is 0.
std::string format_display_mode(const display_mode& mode);
/// @brief Parses `"WxH"` or `"WxH@R"`.
/// @return The mode, or nullopt for anything else or non-positive sizes.
std::optional<display_mode> parse_display_mode(const std::string& text);

/// @brief Requested changes; an empty member is left as it is.
struct video_request {
  std::optional<bool> fullscreen;
  std::optional<bool> vsync;
  std::optional<display_mode> window_size;     ///< Windowed size.
  std::optional<display_mode> fullscreen_mode; ///< Exclusive fullscreen mode.

  bool empty() const { return !fullscreen && !vsync && !window_size && !fullscreen_mode; }
};

/// @brief The pending video request of a session and its display's modes.
class video_settings_state {
 public:
  /// @brief Record one well-known setting (see the file comment).
  /// @return False if @p key is not a video key or @p text/@p flag does not
  ///         fit it.
  bool set_flag(const std::string& key, bool flag);
  bool set_mode(const std::string& key, const std::string& text);

  /// @brief The changes recorded since the last call, then cleared.
  std::optional<video_request> take();

  /// @brief Publish the display's modes (largest first; the renderer).
  void set_display_modes(std::vector<display_mode> modes);
  std::vector<display_mode> display_modes() const;
  /// @brief Whether set_display_modes() was called.
  bool has_display_modes() const;

 private:
  mutable std::mutex mtx_;
  video_request pending_;
  std::vector<display_mode> modes_;
  bool has_modes_ = false;
};

} // namespace bdg::genie
