// MIT License © 2026 Binary Dice Games
/**
 * @file asset_preview_scene.hpp
 * @brief The scene that thumbnails and the Inspector's preview show a post
 *        effect or sprite shader on, and the frames both render
 *        (spec/63_shader_thumbnails/DESIGN.md sections 4 and 5).
 */
#pragma once

#ifdef WISH_IMGUI_ENABLED

#include "src/editor/asset_preview_settings.hpp"
#include "src/imgui/genie_ui_renderer.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace bdg::genie {

class asset;
class camera_component;
class context;
class deferred_capable_renderer;
class object;
class pose_component;
class scene;
class sprite_component;

/// @brief Raise when the scene, its art or the rendering rules change: files
///        of another version are neither reused nor overwritten.
inline constexpr int kAssetPreviewVersion = 1;

/// @brief Whether @p path is a post effect or sprite shader (`.postfx` or
///        `.shader`).
bool is_previewable_asset(const std::string& path);

/// @brief Writes the scene's art to `genie/preview_v<N>/` in @p resource_dir,
///        where it is missing.
void install_preview_art(const std::filesystem::path& resource_dir);

/// @brief Parameter values by name.
using preview_values = std::map<std::string, std::vector<float>>;

/**
 * @brief A private scene with something for every input an effect can have:
 *        three depths, a normal-mapped hero that moves, three post masks, an
 *        emissive lamp with a point light, and remembered and unseen areas.
 *
 * Never saved or ticked, and registered with the `scene_manager` only during
 * each render. Render thread, session lock held, inside a frame.
 */
class asset_preview_scene {
 public:
  enum class status { loading, ready, failed };

  /// @param name  Name it is registered under; one per user, so that two do
  ///              not disturb each other.
  /// @param slot  `offscreen_view::slot`, for the same reason.
  asset_preview_scene(std::string name, int slot);

  /// @brief Puts the asset @p path in the scene and starts loading it.
  void show(context& gs, const std::string& path);
  const std::string& path() const { return path_; }

  /**
   * @brief Whether the asset (and a preset's base) is loaded.
   * @param error  Set when `failed`.
   */
  status poll(context& gs, std::string& error);

  /// @brief The asset's settings; defaults until `poll()` returned `ready`.
  const asset_preview_settings& settings() const { return settings_; }

  /// @brief Changes when `poll()` finds another version of the asset.
  uint64_t revision() const { return revision_; }

  /// @brief The declared parameter values (a preset's included).
  const preview_values& defaults() const { return defaults_; }

  /// @brief Frames a still picture takes: the settings', else 8 with history
  ///        or feedback, 2 with motion, 1.
  int frames() const;

  /**
   * @brief Sets the parameters: the defaults, the settings' values when
   *        @p use_settings, then @p over.
   */
  void set_values(context& gs, bool use_settings, const preview_values& over = {});

  /// @brief Shows the scene without the asset. A shader loses its values
  ///        then: call `set_values()` afterwards.
  void set_bare(bool bare);

  /// @brief Moves the hero and the camera by world units from where a still
  ///        picture has them.
  void set_offsets(vec2 hero, vec2 camera);

  /// @brief How @p render() shows the scene.
  struct target {
    int size = 128;
    offscreen_inputs inputs;
    uint64_t output_id = 0;              ///< `offscreen_view::output_id`.
    std::vector<uint8_t>* rgba = nullptr; ///< Read back into, when set.
  };

  /// @brief Renders one frame into @p out, whose report is in `report()`.
  /// @return `false` when the renderer cannot.
  bool render(bdg::wish::imgui_renderer& r, context& gs, const target& out);

  /**
   * @brief Renders frame @p index of the still picture (see `frames()`):
   *        poses and inputs depend on it alone, and the last one is always
   *        in the same pose. Index 0 forgets the frames before it.
   *
   * @p out's outputs are written with the last frame only, and its inputs are
   * replaced.
   */
  bool render_still(bdg::wish::imgui_renderer& r, context& gs, int index, target out);

  /**
   * @brief One render that is thrown away, so that images load.
   * @return Whether nothing is missing any more: an earlier warm-up render
   *         found everything loaded.
   */
  bool warm_up(bdg::wish::imgui_renderer& r, context& gs, int size);

  /// @brief Whether the asset itself ran in the last render, not passed
  ///        through or replaced by the built-in shader.
  bool took_part() const;
  const offscreen_report& report() const { return report_; }

  /// @brief Forgets earlier frames (history, feedback, motion).
  void reset(deferred_capable_renderer& gpu);
  /// @brief Frees what rendering has kept on @p gpu.
  void release(deferred_capable_renderer& gpu);

  /// @brief The scene (tests).
  scene& content() { return *scene_; }

 private:
  void build();
  bool is_shader() const;

  std::string name_;
  int slot_ = 0;
  uint64_t state_key_ = 0;
  std::shared_ptr<scene> scene_;
  std::shared_ptr<object> hero_, camera_object_;
  camera_component* camera_ = nullptr; ///< Of camera_object_.
  sprite_component* hero_sprite_ = nullptr;
  std::string path_;
  std::shared_ptr<asset> asset_;
  asset_preview_settings settings_;
  preview_values defaults_;
  int default_frames_ = 1;
  std::shared_ptr<const void> definition_; ///< Of an effect, to see it change.
  std::vector<uint8_t> code_;              ///< Of a shader, likewise.
  uint64_t revision_ = 0;
  bool ready_ = false;
  int idle_renders_ = 0; ///< Warm-up renders with nothing loading.
  offscreen_report report_;
};

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
