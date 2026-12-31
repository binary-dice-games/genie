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

#include "src/source_tree/source_tree.hpp"
#include "src/bison/bison_object.hpp"
#include "src/editor/asset_preview_scene.hpp"
#include "src/editor/scene_preview.hpp"

#include <chrono>
#include <deque>
#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace bdg::genie {

class context;
class scene;

/**
 * @brief Session-scoped queue that renders thumbnails one frame
 *        step at a time without blocking the editor.
 *
 * `request()` queues a resource path; `pump()` (called once per frame from
 * `update_session()`, render thread, session lock held) advances the one job
 * in flight: it loads the scene (or expands the prefab) into a private
 * `scene` that is registered with the `scene_manager` only for the instant of
 * each offscreen render -- so no manager ever ticks it (no scripts, physics or
 * audio run) -- renders it once to start the texture loads, again once they
 * finish, then hands PNG encoding and the file write to a worker thread. At
 * most one render and readback happens per frame.
 *
 * The result is `<path>.thumbnail.png` in the resource directory, the
 * sidecar the asset panel and the Open Scene dialog show. A scene's is made
 * from its preview (scene_preview.hpp), so it shows the whole scene; one with
 * nothing in the world (only a HUD) is seen through its camera. A post
 * effect or sprite shader is shown on `asset_preview_scene`; several frames
 * if it needs them, one per pump(). Failures (no deferred renderer,
 * unloadable file, nothing drawable) are logged once and not retried this
 * session.
 */
class thumbnail_generator {
 public:
  /// Queue @p path (a ".scene", ".prefab", ".postfx", ".shader", font or
  /// video resource path). No-op when it is already queued, in flight, done
  /// or failed this session. A scene's is written along with its north
  /// preview.
  void request(const std::string& path);

  /// Queue @p path, a post effect or sprite shader that was just edited,
  /// again once `kEditSettleFrames` frames passed without another call.
  void request_after_edit(const std::string& path);
  static constexpr int kEditSettleFrames = 30;

  /// Queue the preview of the ".scene" @p path (scene_preview.hpp): a
  /// screenshot of the whole scene, saved as `scene_preview_file()` and its
  /// smaller versions (`scene_preview_level_file()`), and for the north one
  /// the scene's thumbnail if `thumbnail_wanted()`. Unlike
  /// `request()`, a preview already made this session is rendered again: the
  /// scene has been saved since.
  /// @param heading  Which way to look; a diagonal is an isometric view.
  void request_preview(const std::string& path, view_heading heading = view_heading::north);

  /// Advance the in-flight job by at most one render. Render thread only.
  void pump(bdg::wish::imgui_renderer& r, context& gs);

  /// Paths whose sidecar was written since the last call. A scene is listed
  /// under its preview's path (`scene_preview_file()`).
  std::vector<std::string> take_finished();

  /// Whether anything is queued, in flight or being written.
  bool busy() const;

  /// How long a job waits with no asset load finishing before giving up
  /// (default 10 s). For tests.
  void set_stall_limit(std::chrono::steady_clock::duration limit) {
    stall_limit_ = limit;
  }

  /// Whether request() would ignore @p path (tests).
  bool requested(const std::string& path) const { return known_.count(path) != 0; }

  /// Forget that @p path was done/failed so `request()` accepts it again
  /// (after the asset changed).
  void forget(const std::string& path);

 private:
  struct job {
    std::string path;
    std::shared_ptr<scene> scene_ptr;
    int frames = 0;   ///< pump() calls since the job started
    size_t loading = 0; ///< asset loads pending when last looked at
    std::chrono::steady_clock::time_point progressed = std::chrono::steady_clock::now(); ///< that last changed
    int renders = 0;  ///< offscreen renders done
    bool whole = false; ///< the last render shows the whole scene: a preview
    scene_preview_info info; ///< what that render shows
    int width = 0;    ///< of the last render
    int height = 0;
    bool asset = false; ///< an effect or shader, on `asset_scene_`
    int next_frame = -1; ///< of its still picture; -1: warming up
  };
  /// The files of a rendered image: its preview, its thumbnail or both.
  struct outputs {
    std::filesystem::path preview;   ///< empty: none
    std::filesystem::path thumbnail; ///< empty: none
    std::optional<scene_preview_info> info; ///< stored in the files of a scene
    bool asset = false; ///< twice the thumbnail's size, tagged by tag_asset_thumbnail()
    bool halve = false; ///< larger than a thumbnail: made smaller in steps, as a scene's preview is
  };
  /// Whether the job in flight has waited stall_limit_ with no asset load
  /// finishing: a time, not a frame count, as quick frames outrun the loads.
  bool stalled(const context& gs);
  std::chrono::steady_clock::duration stall_limit_ = std::chrono::seconds{10};

  struct write_result {
    std::string path;
    bool ok = false;
  };

  /// Fonts and video: no GPU, produced on a worker thread.
  static bool is_direct(const std::string& path);
  void start_direct(context& gs, const std::string& path);
  static write_result write_png_atomically(
      const std::string& path, const std::filesystem::path& target, const std::vector<uint8_t>& rgba, int width,
      int height, const std::optional<scene_preview_info>& info = std::nullopt);
  static write_result write_outputs(
      const std::string& path, const outputs& out, const std::vector<uint8_t>& rgba, int width, int height);
  void step(bdg::wish::imgui_renderer& r, context& gs);
  /// A step of the job for a post effect or sprite shader.
  void step_asset(bdg::wish::imgui_renderer& r, context& gs);
  bool start(context& gs, const std::string& path);
  void finish(context& gs, bool ok, std::vector<uint8_t> rgba);

  std::deque<std::string> queue_;        ///< scenes and prefabs (offscreen render)
  std::deque<std::string> direct_queue_; ///< fonts, video
  std::unordered_set<std::string> known_;
  std::map<std::string, std::filesystem::file_time_type> failed_; ///< effects and shaders: the file's time then
  std::unique_ptr<job> current_;
  std::vector<std::future<write_result>> writers_;
  std::vector<std::string> finished_;
  std::map<std::string, int> edited_; ///< frames left until each is queued
  std::unique_ptr<asset_preview_scene> asset_scene_; ///< while such jobs are queued
  std::string resource_dir_;
};

/// @brief Whether the editor may render the thumbnail of the resource
///        @p path: not when its `.meta` sets `"thumbnail": false`, nor when the
///        user made one by hand (`<meta stem>.thumbnail.png` beside the
///        `.meta`, which the asset processor installs).
bool thumbnail_wanted(const context& gs, const std::string& path);
/// @overload For any thread; @p sources is empty without source assets.
bool thumbnail_wanted(const source_tree& sources, const std::string& path);

/// @brief Whether the file @p thumbnail of a post effect or sprite shader was
///        made with the current `kAssetPreviewVersion`.
bool asset_thumbnail_current(const std::filesystem::path& thumbnail);

/// @brief The base effect's path if the baked `.postfx` @p file is a preset,
///        else empty.
std::string effect_base(const std::filesystem::path& file);

/// @brief Queues the thumbnail of the effect or shader @p path, whose baked
///        file was edited in place, and of the presets made from it.
void refresh_asset_thumbnail(context& gs, const std::string& path);

/// @brief The session's generator, created on first use, with the render loop
///        awake to pump it.
thumbnail_generator& thumbnails_of(context& gs);

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
