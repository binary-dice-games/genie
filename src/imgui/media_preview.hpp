// MIT License © 2026 Binary Dice Games
/**
 * @file media_preview.hpp
 * @brief The Inspector's previews of a selected font, sound or video: the
 *        `FontPreview`, `AudioPreview` and `VideoPreview` UI elements
 *        (spec/09_editor/DESIGN.md "Asset previews").
 */
#pragma once

#ifdef WISH_IMGUI_ENABLED

#include "src/audio/audio_manager.hpp"

#include <context/context.hpp>
#include <imgui.h>
#include <imgui/imgui_renderer.hpp>
#include <ui/ui_element.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <string>

namespace bdg::genie {

class context;

/// @brief Shown by a `FontPreview` while nothing is typed.
extern const char* const kDefaultFontSample;

/// @brief Register "FontPreview", "AudioPreview" and "VideoPreview" in the
///        "wish" bison namespace. Fields: `"asset"` (resource path) and
///        `"height"` (of the picture or wave in pixels). Safe to call more
///        than once.
void register_media_preview_elements();

/// @brief Draws a `FontPreview`: a text box, a size and the text in the font.
///        @p s must be a `genie::context`, as for the others.
void render_font_preview(
    bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

/// @brief Draws an `AudioPreview`: the wave of the whole file, which plays
///        from where it is clicked, and its controls.
void render_audio_preview(
    bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

/// @brief Draws a `VideoPreview`: the video, still on its first frame until
///        played, and its controls.
void render_video_preview(
    bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

/**
 * @brief The session's media previews (`context::media_preview`). They outlive
 *        the elements, which the Inspector rebuilds often.
 *
 * One sound and one video at a time. Either ends as soon as a frame passes
 * without its element being drawn: another selection, a closed section or a
 * hidden Inspector.
 */
class media_preview {
 public:
  media_preview();
  ~media_preview();
  media_preview(const media_preview&) = delete;
  media_preview& operator=(const media_preview&) = delete;

  // ── Font ──
  std::array<char, 1024> font_text{}; ///< Typed text, kept for the next font.
  float font_size = 32.0f;
  /// @brief The typed text, or `kDefaultFontSample`.
  const char* font_sample() const { return font_text[0] ? font_text.data() : kDefaultFontSample; }

  // ── Sound ──
  enum class wave_state { loading, ready, failed };
  /// @brief Shows the sound @p path; decodes its wave in the background.
  void show_audio(context& gs, const std::string& path);
  wave_state audio_state() const { return wave_state_; }
  /// @brief The wave, when `audio_state()` is `ready`.
  const std::optional<waveform>& wave() const { return wave_; }
  /// @brief Plays or pauses; at the end, plays again.
  void toggle_audio(context& gs);
  /// @brief Goes to @p seconds, playing unless it is paused.
  void seek_audio(context& gs, double seconds);

  // ── Video ──
  /// @brief Shows the video @p path and advances it. Call once per frame.
  void show_video(bdg::wish::imgui_renderer& r, context& gs, const std::string& path);
  void toggle_video();
  void restart_video();
  void set_video_muted(bool muted) { video_muted_ = muted; }
  bool video_muted() const { return video_muted_; }
  bool video_playing() const;
  /// @brief The current frame; null until there is one.
  ImTextureID video_picture() const { return video_picture_; }
  /// @brief Size of the current frame in pixels; 0 until there is one.
  ImVec2 video_size() const { return video_size_; }
  /// @brief Whether the file turned out not to be a playable video.
  bool video_failed() const { return video_failed_; }

  /// @brief Ends what is no longer drawn. Called once per frame, before the
  ///        UI.
  void collect(bdg::wish::imgui_renderer& r, context& gs);

 private:
  struct video_player;

  void end_audio(context& gs);
  void end_video(bdg::wish::imgui_renderer& r);

  std::string audio_path_;
  std::filesystem::file_time_type audio_time_{};
  int audio_frame_ = -1; ///< ImGui frame the sound was last drawn in.
  wave_state wave_state_ = wave_state::loading;
  std::optional<waveform> wave_;
  std::shared_ptr<std::atomic<bool>> wave_cancel_;
  std::future<std::optional<waveform>> wave_job_;

  std::string video_path_;
  int video_frame_ = -1;
  std::unique_ptr<video_player> video_;
  bool video_muted_ = false;
  bool video_failed_ = false;
  void* video_texture_ = nullptr; ///< `gpu_dynamic_texture`.
  std::uint64_t video_version_ = 0; ///< Of the frame in it.
  ImTextureID video_picture_{};
  ImVec2 video_size_{0.0f, 0.0f};
};

/// @brief The session's previews, created on first use.
media_preview& media_preview_of(context& gs);

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
