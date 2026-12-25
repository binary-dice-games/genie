// MIT License © 2026 Binary Dice Games
/**
 * @file asset_preview.hpp
 * @brief The `AssetPreview` UI element: the Inspector's live picture of a
 *        selected post effect or sprite shader
 *        (spec/63_shader_thumbnails/DESIGN.md section 8).
 */
#pragma once

#ifdef WISH_IMGUI_ENABLED

#include "src/editor/asset_preview_scene.hpp"

#include <context/context.hpp>
#include <imgui/imgui_renderer.hpp>
#include <ui/ui_element.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

class context;

/// @brief Register the "AssetPreview" element in the "wish" bison namespace.
///        Fields: `"asset"` (path of a `.postfx` or `.shader`), `"height"`
///        (largest height in pixels, default 240). Safe to call more than
///        once.
void register_asset_preview_element();

/// @brief Draws an `AssetPreview`: the picture and its controls. @p s must
///        be a `genie::context`.
void render_asset_preview(bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node,
    const bdg::wish::context& s);

/**
 * @brief The session's one live preview (`context::asset_preview`). It
 *        outlives the element, which the Inspector rebuilds often.
 *
 * Playing, it renders every frame the picture is visible in and asks for the
 * next one. Paused, it shows the still picture of a thumbnail, rendered again
 * only when something in it changed.
 */
class asset_preview {
 public:
  /// @brief An Inspector row that edits a parameter: the widget's `"value"`
  ///        follows a drag, the asset only its end.
  struct parameter_row {
    std::string name;
    std::weak_ptr<bison::dynamic> widget;
  };

  /// @brief Shows @p path, with @p rows as its parameters. The same path
  ///        again only replaces the rows.
  void set_asset(const std::string& path, std::vector<parameter_row> rows);
  const std::string& path() const { return path_; }
  const std::vector<parameter_row>& rows() const { return rows_; }

  bool playing() const { return playing_; }
  void set_playing(bool playing) { playing_ = playing; }
  /// @brief Whether the `"preview"` values of the `.meta` apply.
  void set_use_settings(bool use) { use_settings_ = use; }
  /// @brief Time zero, without history.
  void restart() { restart_ = true; }

  /// @brief What the element has to know of this frame.
  struct view {
    int size = 240;                           ///< Pixels, square.
    float seconds = 0.0f;                     ///< Since the last frame.
    std::array<float, 4> pointer{0, 0, 0, 0}; ///< `offscreen_inputs::pointer`.
    bool bare = false;                        ///< Without the asset (held).
  };

  /**
   * @brief Renders what this frame needs.
   * @return The picture, or null: see `message()`.
   */
  ImTextureID update(bdg::wish::imgui_renderer& r, context& gs, const view& v);

  /// @brief Why there is no picture.
  const std::string& message() const { return message_; }
  /// @brief Whether the picture will change without anyone touching it.
  bool wants_frames() const { return wants_frames_; }
  /// @brief Whether the asset's `.meta` has `"preview"` parameters.
  bool has_settings() const { return scene_ && !scene_->settings().params.empty(); }
  bool use_settings() const { return use_settings_; }

  /// @brief Frees the GPU memory of a preview not drawn for a while. Called
  ///        once per frame.
  void collect(bdg::wish::imgui_renderer& r);
  static constexpr uint64_t kIdleFrames = 60;

  /// @brief Renders issued so far (tests).
  int renders() const { return renders_; }
  bool has_picture() const { return texture_ != ImTextureID{}; }

 private:
  preview_values row_values();
  ImTextureID fail(const std::string& message);

  std::string path_;
  std::vector<parameter_row> rows_;
  preview_values first_rows_; ///< Their values when the asset was selected.
  std::unique_ptr<asset_preview_scene> scene_;
  std::filesystem::file_time_type meta_time_{};
  uint64_t revision_ = 0; ///< `asset_preview_scene::revision()` shown.
  bool playing_ = true;
  bool use_settings_ = true;
  bool restart_ = true;
  bool warm_ = false;
  bool shown_ = false; ///< scene_ has path_.
  double time_ = 0.0;
  uint64_t frame_ = 0;
  uint64_t drawn_frame_ = 0; ///< `frames_presented()` of the last update.
  std::optional<size_t> still_key_; ///< What texture_ shows while paused.
  ImTextureID texture_{};
  std::string message_;
  bool wants_frames_ = false;
  int renders_ = 0;
};

/// @brief The session's preview, created on first use.
asset_preview& asset_preview_of(context& gs);

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
