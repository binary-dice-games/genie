// MIT License © 2026 Binary Dice Games
/// @file scene_preview_cache.hpp
/// @brief The scene previews (docs/worlds.md) in texture memory: loaded in the
///        background at the resolution they are drawn at, within a budget.
#pragma once
#ifdef WISH_IMGUI_ENABLED

#include "src/editor/scene_preview.hpp"

#include <imgui.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <future>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace bdg::genie {

class deferred_capable_renderer;

/// @brief Texture memory for previews, in MB, unless
///        `editor.scene_preview_budget_mb` says otherwise.
inline constexpr double kDefaultPreviewBudgetMb = 128.0;

/**
 * @brief Textures of the scene previews on screen.
 *
 * `acquire()` returns what is loaded and notes what is wanted; the first call
 * of a frame does the work for what the last frame wanted. A preview is loaded
 * at the smallest of its resolutions (`scene_preview_level_file()`) that is
 * still sharp, and shown at another one meanwhile. Over the budget, the
 * pictures not on screen are dropped, least recently drawn first; if those on
 * screen are too much on their own, the largest are loaded smaller.
 *
 * Only pictures at their smallest resolution can exceed the budget (some 500
 * large scenes on screen at once), or a change of resolution, for the few
 * frames in which both pictures exist.
 *
 * Render thread only.
 */
class scene_preview_cache {
 public:
  /// @brief A loaded picture and the part of the scene it shows.
  struct picture {
    ImTextureID texture{};
    rect area{};
  };

  /**
   * @brief The picture of a preview, for drawing in this frame only.
   * @param file   The full-size preview file.
   * @param time   Its write time; a new one loads the picture again.
   * @param info   Its `read_scene_preview_info()`.
   * @param scale  Physical screen pixels per scene unit it is drawn at.
   * @return nullopt until a first resolution is loaded, or if none can be.
   */
  std::optional<picture> acquire(deferred_capable_renderer& gpu, const std::string& file,
      std::filesystem::file_time_type time, const scene_preview_info& info, float scale);

  void set_budget(uint64_t bytes) { budget_ = bytes; }

  /// @brief Texture memory in use.
  uint64_t resident_bytes() const { return resident_; }

  /// @brief Whether a wanted picture is still to come: keep drawing frames.
  bool busy() const { return busy_ || !loads_.empty(); }

 private:
  struct texture {
    void* handle = nullptr; ///< `gpu_dynamic_texture`; null: not loaded.
    rect area{};
    uint64_t bytes = 0;
    std::filesystem::file_time_type time{}; ///< Of the preview it was loaded from.
    int last_used = -1;                     ///< Frame.
    bool failed = false;                    ///< Could not be loaded from `time`.
  };
  struct entry {
    std::filesystem::file_time_type time{};
    scene_preview_info info;
    std::array<texture, kScenePreviewLevels> levels;
    int wanted_frame = -1;
    int wanted = 0; ///< Level that is sharp in `wanted_frame`.
    int considered = kScenePreviewLevels; ///< `wanted` when `target` was chosen.
    int target = 0; ///< Level to show: `wanted`, or smaller to fit the budget.
  };
  struct decoded {
    std::vector<uint8_t> rgba; ///< Empty: failed.
    int width = 0;
    int height = 0;
  };
  struct load {
    std::string file;
    int level = 0;
    std::filesystem::file_time_type time{};
    scene_preview_info info;
    uint64_t bytes = 0;
    std::future<decoded> result;
  };

  void begin_frame(deferred_capable_renderer& gpu, int frame);
  void finish_loads(deferred_capable_renderer& gpu, int frame);
  void choose_targets();
  void start_loads(deferred_capable_renderer& gpu);
  /// @brief Drop pictures the last frame did not draw until @p extra more
  ///        bytes fit in the budget, or none is left.
  void make_room(deferred_capable_renderer& gpu, uint64_t extra);
  void drop(deferred_capable_renderer& gpu, texture& t);

  static decoded decode(const std::string& file, int level, int width, int height);

  std::map<std::string, entry> entries_;
  std::vector<load> loads_;
  deferred_capable_renderer* gpu_ = nullptr; ///< Whose textures these are.
  uint64_t budget_ = static_cast<uint64_t>(kDefaultPreviewBudgetMb * 1024.0 * 1024.0);
  uint64_t resident_ = 0;
  int frame_ = -1; ///< The last frame anything was drawn in.
  bool busy_ = false;
};

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
