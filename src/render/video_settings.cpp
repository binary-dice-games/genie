// MIT License © 2026 Binary Dice Games
/// @file video_settings.cpp
/// @brief Video setting parsing and the per-session request hand-off.
#include "src/render/video_settings.hpp"

#include <cmath>
#include <cstdio>

namespace bdg::genie {

std::string format_resolution(const display_mode& mode) {
  return std::to_string(mode.width) + "x" + std::to_string(mode.height);
}

std::string format_display_mode(const display_mode& mode) {
  std::string out = format_resolution(mode);
  if (mode.refresh_rate > 0.0f) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.2f", static_cast<double>(mode.refresh_rate));
    std::string r = buf;
    while (!r.empty() && r.back() == '0')
      r.pop_back();
    if (!r.empty() && r.back() == '.')
      r.pop_back();
    out += "@" + r;
  }
  return out;
}

std::optional<display_mode> parse_display_mode(const std::string& text) {
  display_mode m;
  double rate = 0.0;
  char x = 0, at = 0;
  int consumed = 0;
  if (std::sscanf(text.c_str(), "%d%c%d%n", &m.width, &x, &m.height, &consumed) != 3 || (x != 'x' && x != 'X'))
    return std::nullopt;
  const std::string rest = text.substr(static_cast<std::size_t>(consumed));
  if (!rest.empty()) {
    int used = 0;
    if (std::sscanf(rest.c_str(), "%c%lf%n", &at, &rate, &used) != 2 || at != '@' ||
        static_cast<std::size_t>(used) != rest.size() || rate <= 0.0)
      return std::nullopt;
    m.refresh_rate = static_cast<float>(rate);
  }
  if (m.width <= 0 || m.height <= 0)
    return std::nullopt;
  return m;
}

bool video_settings_state::set_flag(const std::string& key, bool flag) {
  std::lock_guard lock(mtx_);
  if (key == "video.fullscreen")
    pending_.fullscreen = flag;
  else if (key == "video.vsync")
    pending_.vsync = flag;
  else
    return false;
  return true;
}

bool video_settings_state::set_mode(const std::string& key, const std::string& text) {
  const auto mode = parse_display_mode(text);
  if (!mode)
    return false;
  std::lock_guard lock(mtx_);
  if (key == "video.resolution")
    pending_.window_size = display_mode{mode->width, mode->height, 0.0f};
  else if (key == "video.display_mode")
    pending_.fullscreen_mode = *mode;
  else
    return false;
  return true;
}

std::optional<video_request> video_settings_state::take() {
  std::lock_guard lock(mtx_);
  if (pending_.empty())
    return std::nullopt;
  video_request out = pending_;
  pending_ = {};
  return out;
}

void video_settings_state::set_display_modes(std::vector<display_mode> modes) {
  std::lock_guard lock(mtx_);
  modes_ = std::move(modes);
  has_modes_ = true;
}

std::vector<display_mode> video_settings_state::display_modes() const {
  std::lock_guard lock(mtx_);
  return modes_;
}

bool video_settings_state::has_display_modes() const {
  std::lock_guard lock(mtx_);
  return has_modes_;
}

} // namespace bdg::genie
