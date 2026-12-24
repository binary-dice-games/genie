// MIT License © 2026 Binary Dice Games
/**
 * @file thumbnail_generator.hpp
 * @brief genie::thumbnail_generator -- renders `.scene`/`.prefab` (offscreen render) and font/video (CPU) previews
 *        offscreen, lazily, for the asset panel (spec/13_asset_toolchains/
 *        DESIGN.md "Thumbnails").
 */
#pragma once

#ifdef WISH_IMGUI_ENABLED

#include <context/context.hpp>
#include <imgui/imgui_renderer.hpp>

#include "src/bison/bison_object.hpp"
#include "src/editor/scene_preview.hpp"

#include <deque>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace bdg::genie {

class context;
class scene;

/**
 * @brief Session-scoped queue that renders scene/prefab thumbnails one frame
 *        step at a time without blocking the editor.
 *
 * `request()` queues a resource path; `pump()` (called once per frame from
 * `update_session()`, render thread, session lock held) advances the one job
 * in flight: it loads the scene (or expands the prefab) into a private
 * `scene` that is registered with the `scene_manager` only for the instant of
 * each offscreen render -- so no manager ever ticks it (no scripts, physics or
 * audio run) -- renders it once to start the texture loads, again once they
 * finish, then hands PNG encoding and the file write to a worker thread. At
 * most one 128x128 render and readback happens per frame.
 *
 * The result is `<path>.thumbnail.png` in the resource directory, the
 * sidecar the asset panel already shows. Failures (no deferred renderer,
 * unloadable file, nothing drawable) are logged once and not retried this
 * session.
 */
class thumbnail_generator {
 public:
  /// Queue @p path (a ".scene" or ".prefab" resource path). No-op when it is
  /// already queued, in flight, done or failed this session.
  void request(const std::string& path);

  /// Queue the preview of the ".scene" @p path (scene_preview.hpp): a
  /// screenshot of the whole scene, saved as `scene_preview_file()` and its
  /// smaller versions (`scene_preview_level_file()`). Unlike
  /// `request()`, a preview already made this session is rendered again: the
  /// scene has been saved since.
  /// @param heading  Which way to look; a diagonal is an isometric view.
  void request_preview(const std::string& path, view_heading heading = view_heading::north);

  /// Advance the in-flight job by at most one render. Render thread only.
  void pump(bdg::wish::imgui_renderer& r, context& gs);

  /// Paths whose sidecar was written since the last call. A preview is listed
  /// under its own path (`scene_preview_file()`).
  std::vector<std::string> take_finished();

  /// Whether anything is queued, in flight or being written.
  bool busy() const;

  /// Forget that @p path was done/failed so `request()` accepts it again
  /// (after the asset changed).
  void forget(const std::string& path);

 private:
  struct job {
    std::string path;
    std::shared_ptr<scene> scene_ptr;
    int frames = 0;   ///< pump() calls since the job started
    int renders = 0;  ///< offscreen renders done
    std::optional<scene_preview_info> preview; ///< what a preview job's last render shows
    int width = 0;    ///< of the last render
    int height = 0;
  };
  struct write_result {
    std::string path;
    bool ok = false;
  };

  /// Fonts and video: no GPU, produced on a worker thread.
  static bool is_direct(const std::string& path);
  void start_direct(context& gs, const std::string& path);
  static write_result write_png_atomically(
      const std::string& path, const std::filesystem::path& target, const std::vector<uint8_t>& rgba, int width,
      int height, const std::optional<scene_preview_info>& preview = std::nullopt);
  /// Writes a preview's smaller versions; the full-size @p target follows, so
  /// that its new write time means they are all there.
  static bool write_preview_levels(
      const std::filesystem::path& target, std::vector<uint8_t> rgba, int width, int height);
  void step(bdg::wish::imgui_renderer& r, context& gs);
  bool start(context& gs, const std::string& path);
  void finish(context& gs, bool ok, std::vector<uint8_t> rgba);

  std::deque<std::string> queue_;        ///< scenes and prefabs (offscreen render)
  std::deque<std::string> direct_queue_; ///< fonts, video
  std::unordered_set<std::string> known_;
  std::unique_ptr<job> current_;
  std::vector<std::future<write_result>> writers_;
  std::vector<std::string> finished_;
  std::string resource_dir_;
};

/// @brief The session's generator, created on first use, with the render loop
///        awake to pump it.
thumbnail_generator& thumbnails_of(context& gs);

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
