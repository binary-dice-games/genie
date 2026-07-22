// MIT License © 2026 Binary Dice Games
/**
 * @file audio_manager.hpp
 * @brief genie::audio_manager -- per-session audio playback engine,
 *        registered as "__GenieAudioManager" in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/asset_manager.hpp"
#include "src/math/vec2.hpp"

#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace bdg::genie {

class scene;
class object;
class audio_source;
class sound_asset;

class audio_manager;
using audio_manager_ptr = std::shared_ptr<audio_manager>;

/**
 * @brief Per-session singleton owning the session's miniaudio engine and
 * driving all audio playback (DESIGN.md §13.5).
 *
 * Registered as `"__GenieAudioManager"` in the `"genie"` bison namespace.
 * One instance is created per session (mirrors `asset_manager`/
 * `scene_manager`/`event_manager`) and reachable as
 * `genie::context::audio_manager`. Takes the session's `asset_manager` and
 * `resource_dir` as constructor dependencies (mirroring
 * `editor_manager::instantiate(scene_manager, event_manager)`'s
 * sibling-manager-dependency shape) -- resolving a sound by name
 * (`audio_source::"sound_name"`, or a `play_music()`/`crossfade_to()` call)
 * needs `asset_manager::find()`, and resolving that asset's `"path"` field
 * to a real filesystem path needs `resource_dir`, the same way
 * `resolve_texture()` re-resolves `texture_asset::"path"`.
 *
 * **Pimpl.** No miniaudio type or macro is ever named in this header --
 * `engine_impl` is an opaque, forward-declared struct defined only in
 * `audio_manager.cpp`, the sole translation unit that includes
 * `<miniaudio.h>`. Nothing downstream of `genie_server` needs miniaudio
 * visible.
 *
 * **Device-less degradation.** If opening a real playback device fails (no
 * audio hardware, or a headless/CI machine), the engine is re-initialized
 * in miniaudio's `noDevice` mode instead of throwing -- mixing still runs
 * internally, it's simply never audible. This is both the mechanism that
 * makes a `--renderer web` session's `audio_manager` a safe no-op (DESIGN.md
 * §13.1) and the mechanism that makes this class's own tests runnable
 * without real audio hardware: `audio_manager` never inspects which
 * renderer is active, it just degrades automatically whenever no real
 * device is available.
 *
 * **Per-frame tick.** `tick()` is called once per `Viewport` render, from
 * both `render_viewport_forward()`/`render_viewport_deferred()`
 * (`src/imgui/genie_ui_renderer.cpp`) -- genie's only real per-frame hook
 * (DESIGN.md §13.5 explains why `event_manager`'s `"scene_will_render"`/
 * `"scene_rendered"` channels cannot substitute). It discovers the scene's
 * `audio_listener` (if any), pushes its position/direction/volume, walks
 * every `audio_source`, drives each one's play/pause/stop/restart state
 * machine against this manager's own id-keyed live-sound map, and evicts
 * any previously-tracked object no longer present in the scene.
 *
 * **Threading.** `tick()` always runs on the single render thread every
 * session's rendering shares. `play_music()`/`crossfade_to()`/
 * `stop_music()` may be called from the RMI dispatch thread instead (they
 * are registered as RMI methods, mirroring `asset_manager::load()`'s
 * `addMethod` pattern) -- this is safe without any additional locking of
 * genie's own, because every miniaudio call this class makes (attaching/
 * detaching/starting/stopping a sound, setting its volume/fade/position) is
 * one of the property-set operations miniaudio's own node graph protects
 * with an internal spinlock (see "7.2. Thread Safety and Locking" in
 * `extern/miniaudio/miniaudio.h`) -- concurrent calls from the render
 * thread and the RMI dispatch thread are already safe at the library level.
 */
class audio_manager : public bison::dynamic {
 public:
  /// @brief Construct a new instance (RMI methods are registered once on
  ///        the prototype by `register_audio_manager()`, not here).
  static audio_manager_ptr instantiate(asset_manager_ptr assets, std::filesystem::path resource_dir);

  /// @brief Construct from a bison base object, the session's asset
  ///        manager, and its sandboxed resource directory.
  audio_manager(bison::dynamic&& base, asset_manager_ptr assets, std::filesystem::path resource_dir);

  ~audio_manager();

  audio_manager(const audio_manager&) = delete;
  audio_manager& operator=(const audio_manager&) = delete;

  /**
   * @brief Discover the active listener, update every `audio_source`'s
   *        playback state, and reap any finished/removed sounds -- called
   *        once per `Viewport` render (see the class doc comment).
   * @param sc  The scene the calling `Viewport` is rendering.
   */
  void tick(scene& sc);

  /**
   * @brief Start a non-spatialized background music track on the
   *        independent music bus, stopping whatever was previously
   *        playing on it immediately (no fade). Use `crossfade_to()`
   *        instead to fade between two tracks.
   * @param sound_name  Lookup name resolved via the same `asset_manager`/
   *                    `"SoundAsset"_key` cache `audio_source` uses.
   * @param volume      Playback volume (post fade-in, if any).
   * @param fade_in_ms  Fade-in duration; `0` starts at full volume
   *                    immediately.
   */
  void play_music(const std::string& sound_name, float volume, std::uint32_t fade_in_ms);

  /**
   * @brief Fade out whatever is currently playing on the music bus (if
   *        anything) while fading in @p sound_name over the same duration.
   *        Equivalent to `play_music()` if nothing is currently playing.
   *        If a previous crossfade's fade-out was still in progress, it is
   *        torn down immediately rather than queued (a deliberate
   *        simplification -- see DESIGN.md §13.5).
   * @param sound_name   Lookup name, same convention as `play_music()`.
   * @param volume       The new track's target volume once faded in.
   * @param duration_ms  Crossfade duration.
   */
  void crossfade_to(const std::string& sound_name, float volume, std::uint32_t duration_ms);

  /// @brief Fade out and stop the music bus. A no-op if nothing is playing.
  /// @param fade_out_ms  Fade-out duration; `0` stops immediately.
  void stop_music(std::uint32_t fade_out_ms);

  /// @brief Whether the underlying engine opened a real playback device
  ///        (`false` means it degraded to `noDevice` mode -- see the class
  ///        doc comment). Test-only introspection hook, mirroring
  ///        `asset_manager::debug_decode_count()`'s precedent.
  bool debug_has_real_device() const;

  /// @brief Number of `audio_source`s this manager currently has a live
  ///        sound for. Test-only introspection hook.
  std::size_t debug_live_source_count() const;

  /// @brief Whether the music bus currently has an active (non-fading-out)
  ///        track playing. Test-only introspection hook.
  bool debug_music_playing() const;

  /// @brief The engine-reported world position of the live sound tracked
  ///        for @p id, or `{0, 0}` if none exists. Test-only introspection
  ///        hook proving `tick()` actually pushes `pose_component` position
  ///        changes into the underlying engine.
  vec2 debug_source_position(bison::key_t id) const;

 private:
  asset_manager_ptr assets_;
  std::filesystem::path resource_dir_;

  struct engine_impl;
  std::unique_ptr<engine_impl> impl_;

  void start_or_update_source(bison::key_t id, object& obj, audio_source& src);
  std::filesystem::path resolve_sound_path(sound_asset& sa);
  void start_music(const std::string& sound_name, float volume, std::uint32_t fade_in_ms);
};

/**
 * @brief Register `"__GenieAudioManager"` in the `"genie"` bison namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_audio_manager();

} // namespace bdg::genie
