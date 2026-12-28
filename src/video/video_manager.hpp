// MIT License © 2026 Binary Dice Games
/**
 * @file video_manager.hpp
 * @brief genie::video_manager -- per-session driver of every
 *        `video_component`'s decode/playback state, registered as
 *        "__GenieVideoManager" in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/asset_manager.hpp"
#include "src/audio/audio_manager.hpp"
#include "src/perf/memory_report.hpp"

#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace bdg::genie {

class scene;
class object;
class video_component;
class video_asset;

class video_manager;
using video_manager_ptr = std::shared_ptr<video_manager>;

/**
 * @brief Per-session singleton that decodes every `video_component`'s video
 * file and drives its playback state (spec/16_video/DESIGN.md), owning the live
 * decode thread, decoded-frame queue, and playback progress that component
 * deliberately holds none of -- mirrors `animation_manager`'s/
 * `audio_manager`'s own "component holds zero live engine state, this
 * manager owns the id-keyed map" convention.
 *
 * Registered as `"__GenieVideoManager"` in the `"genie"` bison namespace.
 * One instance is created per session and reachable as
 * `genie::context::video_manager`. Takes the session's `asset_manager` (to
 * resolve `video_component::"video_name"`) and `audio_manager` (to play a
 * video's audio track spatialized, in sync -- see `audio_manager`'s
 * `start_video_audio()`/`push_video_audio_frames()`/`sync_video_audio()`/
 * `stop_video_audio()`) as constructor dependencies.
 *
 * **Renderer-agnostic.** This class decodes video into plain CPU RGBA pixel
 * buffers only -- it never touches a GPU texture or any renderer type. The
 * renderer (`genie_ui_renderer.cpp`'s `resolve_video_image()`) is the only
 * code that calls `deferred_capable_renderer::create_dynamic_texture()`/
 * `update_dynamic_texture()`, using `current_frame()`'s pixel buffer and the
 * `cached_gpu_texture()`/`set_cached_gpu_texture()`/
 * `take_orphaned_gpu_textures()` trio below purely as an opaque, per-object
 * storage slot -- this class never dereferences the handle it stores.
 *
 * **Per-frame tick.** `tick()` is called once per loaded scene per frame,
 * from `update_session()` (`src/imgui/genie_ui_renderer.cpp`) -- before
 * `render_viewport_deferred()` draw anything
 * this frame, exactly like `animation_manager::tick()`, since a video's
 * current frame is read back the very same frame it's computed.
 *
 * **Threading.** `tick()` always runs on the single render thread every
 * session's rendering shares. Each active track additionally owns one
 * decode thread (`std::thread`) that demuxes/decodes continuously,
 * producing RGBA frames and PCM audio into thread-safe hand-off structures
 * `tick()` drains -- see spec/16_video/DESIGN.md's "`video_manager` & the
 * AV-sync algorithm" section for the full lifecycle and the hand-off's exact
 * synchronization.
 */
class video_manager : public bison::dynamic {
 public:
  /// @brief Construct a new instance (no RMI methods to register on the
  ///        prototype).
  static video_manager_ptr instantiate(
      asset_manager_ptr assets, audio_manager_ptr audio, std::filesystem::path resource_dir);

  /// @brief Construct from a bison base object, the session's asset
  ///        manager, its audio manager, and its sandboxed resource
  ///        directory.
  video_manager(
      bison::dynamic&& base, asset_manager_ptr assets, audio_manager_ptr audio, std::filesystem::path resource_dir);

  /// @brief Stops and joins every active track's decode thread.
  ~video_manager();

  video_manager(const video_manager&) = delete;
  video_manager& operator=(const video_manager&) = delete;

  /**
   * @brief Start/stop/update every `video_component` in @p sc's decode
   *        thread per its current `"play_state"`/`"play_request_id"`, apply
   *        this tick's AV-sync frame selection (spec/16_video/DESIGN.md's
   *        "`video_manager` & the AV-sync algorithm" section) into each active
   *        track's displayable frame, and reap any finished/removed tracks --
   *        called once per loaded scene per frame (see the class doc comment).
   * @param sc  The scene to advance.
   */
  void tick(scene& sc);

  /// @brief Stop every video track: the active scene changed
  ///        (spec/35_async_loading/DESIGN.md section 4).
  void release_scene_state();

  /// @brief Drop the runtime state of the objects with these ids (a save
  ///        restore replaces them, spec/43_persistence section 4.3); the next
  ///        tick rebuilds it from their fields.
  void forget_objects(const std::vector<bison::key_t>& ids);

  /// @brief One track's currently displayable decoded frame, as a view onto
  ///        `video_manager`-owned storage valid until the next `tick()`
  ///        call -- callers must not retain the pointer across a `tick()`.
  struct frame_view {
    const std::uint8_t* rgba_pixels = nullptr; ///< Null if no frame decoded yet.
    int width = 0;
    int height = 0;
    /// Bumped every time `rgba_pixels`' content changes; unchanged (and
    /// `rgba_pixels` non-null) while a non-looping video holds its last
    /// frame after finishing. Callers compare against their own
    /// last-uploaded version to skip a redundant GPU upload.
    std::uint64_t version = 0;
    /// Non-null only when this track's `"channel_layout"` is
    /// `"Grid2x2"_key` (video_component.hpp's doc comment) -- the decoded
    /// normal-map channel, sharing `width`/`height` with `rgba_pixels`
    /// (every channel_layout's grid cells are equal-sized).
    const std::uint8_t* normal_pixels = nullptr;
    double pts_seconds = 0.0; ///< Where in the video `rgba_pixels` is.
  };

  /// @brief The frame most recently selected by `tick()`'s AV-sync
  ///        algorithm for @p object_id's track.
  /// @return A view with `rgba_pixels == nullptr` if @p object_id isn't
  ///         currently tracked, or its decode thread hasn't produced a
  ///         first frame yet.
  frame_view current_frame(bison::key_t object_id) const;

  /// @brief Makes the next start or restart of @p object_id's track (a
  ///        `play()` of its component) begin at @p seconds instead of 0. Used
  ///        once.
  void set_start_time(bison::key_t object_id, double seconds);

  /// @brief Appends each playing video's decoded frames (queued and shown),
  ///        for the performance panel's memory report.
  void memory_usage(std::vector<perf::memory_item>& out) const;

  /// @brief Which texture channel (spec/03_assets/DESIGN.md's
  ///        "Texture atlases" section's `atlas_channel`) a cached GPU texture
  ///        handle feeds -- `cached_gpu_texture()`/`set_cached_gpu_texture()`'s
  ///        selector.
  enum class texture_channel { Albedo, Normal };

  /// @brief The renderer-created GPU texture handle previously cached for
  ///        @p object_id's track's @p channel via `set_cached_gpu_texture()`
  ///        -- this class never creates, dereferences, or destroys it; it
  ///        is purely a stable per-object, per-channel storage slot so the
  ///        renderer can call
  ///        `deferred_capable_renderer::update_dynamic_texture()` on an
  ///        existing texture instead of recreating one every frame,
  ///        mirroring `texture_asset::texture_id()`'s own cached-handle
  ///        pattern.
  /// @return `nullptr` if no texture has been cached yet for @p object_id's
  ///         @p channel.
  void* cached_gpu_texture(bison::key_t object_id, texture_channel channel) const;

  /// @brief Cache the renderer-created GPU texture handle for @p object_id's
  ///        track's @p channel. Call once, immediately after
  ///        `deferred_capable_renderer::create_dynamic_texture()` returns.
  ///        A no-op if @p object_id isn't currently tracked.
  void set_cached_gpu_texture(bison::key_t object_id, texture_channel channel, void* handle);

  /// @brief GPU texture handles (previously cached via
  ///        `set_cached_gpu_texture()`, any channel) whose owning track was
  ///        torn down since the last call to this method -- the caller
  ///        must `deferred_capable_renderer::destroy_dynamic_texture()`
  ///        each one. Draining this list clears it; a handle that was never
  ///        cached (`set_cached_gpu_texture()` was never called for that
  ///        track/channel) is never included.
  std::vector<void*> take_orphaned_gpu_textures();

  /// @brief Whether @p object_id's track is currently decoding/advancing.
  ///        Test-only introspection hook.
  bool debug_is_playing(bison::key_t object_id) const;

  /// @brief Whether @p object_id's track reached a non-looping end-of-stream
  ///        and is holding its last frame. Test-only introspection hook.
  bool debug_is_finished(bison::key_t object_id) const;

  /// @brief Whether @p object_id's track currently plays an audio track
  ///        through `audio_manager`. Test-only introspection hook.
  bool debug_has_audio(bison::key_t object_id) const;

  /// @brief Number of tracks this manager currently has live decode state
  ///        for. Test-only introspection hook.
  std::size_t debug_live_track_count() const;

 private:
  asset_manager_ptr assets_;
  audio_manager_ptr audio_;
  std::filesystem::path resource_dir_;

  struct impl;
  std::unique_ptr<impl> impl_;

  void start_or_update_track(bison::key_t id, object& obj, video_component& comp);
  std::filesystem::path resolve_video_path(video_asset& va);
};

/**
 * @brief Decodes the first video frame of @p path into a @p size x @p size
 *        RGBA square (aspect preserved, centered, transparent bars). Runs on
 *        the calling thread, no audio, no session state: safe on a worker.
 * @param[out] rgba  `size * size * 4` bytes, top row first.
 * @return `false` if the file cannot be opened/decoded.
 */
bool decode_video_thumbnail(const std::filesystem::path& path, int size, std::vector<std::uint8_t>& rgba);

/**
 * @brief Register `"__GenieVideoManager"` in the `"genie"` bison namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_video_manager();

} // namespace bdg::genie
