// MIT License © 2026 Binary Dice Games
/**
 * @file audio_manager.hpp
 * @brief genie::audio_manager -- per-session audio playback engine,
 *        registered as "__GenieAudioManager" in the "genie" bison namespace.
 */
#pragma once

#include <vector>

#include "src/assets/asset_manager.hpp"
#include "src/math/vec2.hpp"
#include "src/math/vec3.hpp"
#include "src/perf/memory_report.hpp"

#include "src/bison/bison_object.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace bdg::genie {

class scene;
class object;
class audio_source;
class sound_asset;

class audio_manager;
class save_participant;
using audio_manager_ptr = std::shared_ptr<audio_manager>;

/**
 * @brief Per-session singleton owning the session's miniaudio engine and
 * driving all audio playback (spec/10_audio/DESIGN.md's "`audio_manager`"
 * section).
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
 * makes a `--renderer web` session's `audio_manager` a safe no-op
 * (spec/10_audio/DESIGN.md's "Library: miniaudio" section) and the mechanism
 * that makes this class's own tests runnable without real audio hardware:
 * `audio_manager` never inspects which renderer is active, it just degrades
 * automatically whenever no real device is available.
 *
 * **Per-frame tick.** `tick()` is called once per loaded scene per frame,
 * from `update_session()` (`src/imgui/genie_ui_renderer.cpp`) -- genie's
 * only real per-frame hook (spec/10_audio/DESIGN.md's "`audio_manager`" section
 * explains why `event_manager`'s `"scene_will_render"`/`"scene_rendered"`
 * channels cannot substitute). It discovers the scene's `audio_listener` (if
 * any), pushes its position/direction/volume, walks every `audio_source`,
 * drives each one's play/pause/stop/restart state machine against this
 * manager's own id-keyed live-sound map, and evicts any previously-tracked
 * object no longer present in the scene.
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
/// @brief The audio buses (spec/44_game_ui section 9.5): `master` scales
///        everything; `music` (play_music(), audio sources on the Music
///        bus) and `sfx` (other audio sources, video audio, UI sounds) feed
///        it.
enum class audio_bus { master = 0, music = 1, sfx = 2 };

/// @brief `"master"`/`"music"`/`"sfx"` (either case of the first letter)
///        to a bus; nullopt for anything else.
std::optional<audio_bus> parse_audio_bus(std::string_view name);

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
   *        once per loaded scene per frame (see the class doc comment).
   * @param sc  The scene to advance.
   */
  void tick(scene& sc);

  /// @brief Stop every audio_source sound (music keeps playing): the active scene changed
  ///        (spec/35_async_loading/DESIGN.md section 4).
  void release_scene_state();

  /// @brief Drop the runtime state of the objects with these ids (a save
  ///        restore replaces them, spec/43_persistence section 4.3); the next
  ///        tick rebuilds it from their fields.
  void forget_objects(const std::vector<bison::key_t>& ids);

  /**
   * @brief Start a non-spatialized background music track on the
   *        independent music bus, stopping whatever was previously
   *        playing on it immediately (no fade). Use `crossfade_to()`
   *        instead to fade between two tracks.
   * @param sound_name  Resource path of the sound, loaded if nothing did
   *                    yet. A missing file is reported in the log.
   * @param volume      Playback volume (post fade-in, if any).
   * @param fade_in_ms  Fade-in duration; `0` starts at full volume
   *                    immediately.
   * @param loop        Repeat the track until another one or `stop_music()`;
   *                    `false` plays it once, then the bus is silent.
   */
  void play_music(const std::string& sound_name, float volume, std::uint32_t fade_in_ms, bool loop = true);

  /**
   * @brief Fade out whatever is currently playing on the music bus (if
   *        anything) while fading in @p sound_name over the same duration.
   *        Equivalent to `play_music()` if nothing is currently playing.
   *        If a previous crossfade's fade-out was still in progress, it is
   *        torn down immediately rather than queued (a deliberate
   *        simplification -- see spec/10_audio/DESIGN.md's "`audio_manager`"
   *        section).
   * @param sound_name   Lookup name, same convention as `play_music()`.
   * @param volume       The new track's target volume once faded in.
   * @param duration_ms  Crossfade duration.
   * @param loop         As for `play_music()`.
   */
  void crossfade_to(const std::string& sound_name, float volume, std::uint32_t duration_ms, bool loop = true);

  /**
   * @brief Play @p sound_name once, not spatialized, on the music group's
   *        sibling (UI clicks, spec/44_game_ui section 6.1, and scripts'
   *        `genie.audio.play_sound()`). Several may
   *        overlap; finished ones are released by tick(). The sound is loaded
   *        if nothing did yet; one that cannot be played is reported in the
   *        log.
   * @param sound_name  Lookup name, same convention as `play_music()`.
   * @param volume      Gain, 1 for the file's own.
   * @param pitch       Speed and pitch, 1 for the file's own; above 0.
   */
  void play_ui_sound(const std::string& sound_name, float volume, float pitch = 1.0f);

  /**
   * @brief Like play_ui_sound(), but heard from @p at, like a source that
   *        needs no object: full up to @p min_distance from the listener,
   *        then fading evenly to silence at @p max_distance. Ends with the
   *        scene.
   * @param at  World position; a vertical-plane scene hears (x, z), as for
   *            its objects.
   */
  void play_sound_at(
      const std::string& sound_name,
      const vec3& at,
      float volume = 1.0f,
      float pitch = 1.0f,
      float min_distance = 1.0f,
      float max_distance = 1000.0f);

  // ── Asset preview (the editor's Inspector) ────────────────────────────────

  /// @brief Where the previewed sound is.
  struct preview_position {
    double seconds = 0.0;
    bool playing = false; ///< False when paused or at the end.
    bool ended = false;   ///< Played to the end.
  };

  /**
   * @brief Play the sound file @p file from @p seconds on, not spatialized
   *        and outside the music and sfx buses. One preview exists at a
   *        time: another one is stopped. Render thread only, like the rest of
   *        the preview functions.
   * @return `false` if the file cannot be opened.
   */
  bool start_preview(const std::filesystem::path& file, double seconds = 0.0);

  /// @brief Pause or resume the preview; a no-op without one.
  void pause_preview(bool paused);

  /// @brief Move the preview to @p seconds; a no-op without one.
  void seek_preview(double seconds);

  /// @brief Stop and forget the preview.
  void stop_preview();

  /// @brief The preview's position, or nullopt without one.
  std::optional<preview_position> preview() const;

  /// @brief Set a bus volume (clamped to 0..4); applied at once on the
  ///        mixing thread. Thread-safe. The `audio.*_volume` settings call
  ///        this (spec/44_game_ui section 8.2).
  void set_bus_volume(audio_bus bus, float volume);

  /// @brief The volume last set by set_bus_volume() (1 by default).
  float bus_volume(audio_bus bus) const;

  /// @brief The gain miniaudio applies to @p bus's group (tests).
  float debug_bus_gain(audio_bus bus) const;

  /// @brief Fade out and stop the music bus. A no-op if nothing is playing.
  /// @param fade_out_ms  Fade-out duration; `0` stops immediately.
  void stop_music(std::uint32_t fade_out_ms);

  /// @brief The music track last requested by `play_music()`/`crossfade_to()`
  ///        and its volume; empty name after `stop_music()`. Saved with the
  ///        game by `music_save_participant()` (spec/43_persistence 6.5).
  std::pair<std::string, float> current_music() const;

  /// @brief Whether the track of `current_music()` was asked to repeat.
  bool current_music_loops() const { return music_loop_; }

  /**
   * @brief A save participant for the music track: captures
   *        `current_music()`, restores by `play_music()` (or `stop_music()`
   *        for none). The caller keeps it alive.
   */
  static std::shared_ptr<save_participant> music_save_participant(
      const std::shared_ptr<audio_manager>& audio);

  /// @brief Whether the underlying engine opened a real playback device
  ///        (`false` means it degraded to `noDevice` mode -- see the class
  ///        doc comment). Test-only introspection hook, mirroring
  ///        `asset_manager::debug_decode_count()`'s precedent.
  /// @brief Appends the estimated stream and video audio buffers this
  ///        manager holds, for the performance panel's memory report.
  void memory_usage(std::vector<perf::memory_item>& out) const;

  bool debug_has_real_device() const;

  /// @brief Number of `audio_source`s this manager currently has a live
  ///        sound for. Test-only introspection hook.
  std::size_t debug_live_source_count() const;

  /// @brief Whether the music bus currently has an active (non-fading-out)
  ///        track playing. Test-only introspection hook.
  bool debug_music_playing() const;

  /// @brief Whether the current music track played to its end; never true for
  ///        one that repeats (tests).
  bool debug_music_ended() const;

  /// @brief The engine-reported world position of the live sound tracked
  ///        for @p id, or `{0, 0}` if none exists. Test-only introspection
  ///        hook proving `tick()` actually pushes `pose_component` position
  ///        changes into the underlying engine.
  vec2 debug_source_position(bison::key_t id) const;

  /// @brief Where the engine hears each play_sound_at() that still sounds
  ///        (tests).
  std::vector<vec2> debug_placed_sounds() const;

  // ── Video playback support (spec/16_video/DESIGN.md) ──────────────────────
  //
  // video_manager decodes a video's audio track on its own decode thread
  // and needs it played back spatialized, in sync with the video's decoded
  // frames -- audio_source's file-based ma_sound_init_from_file() has
  // nothing to load from here, so this is a second, push-PCM-based sound
  // lifecycle living alongside AudioSourceComponent's. video_manager -- not
  // this class -- reads VideoComponent's fields and owns the decision of
  // when a track starts/stops/loops; audio_manager only owns the resulting
  // ma_sound/miniaudio state, exactly as it already owns AudioSourceComponent's.

  /// @brief Sample format for a push-PCM audio track, decoupled from any
  ///        miniaudio type per this header's pimpl rule (see the class doc
  ///        comment).
  enum class pcm_sample_format { s16, f32 };

  /// @brief Opaque handle to a live push-PCM audio track created by
  ///        `start_video_audio()`. Never dereferenced by callers -- passed
  ///        back into `push_video_audio_frames()`/`video_audio_cursor_pcm_frames()`.
  using video_audio_handle = void*;

  /**
   * @brief Create (or replace, if one already exists for @p id) a
   * spatialized audio track sourced from a live PCM push stream rather than
   * a file -- used by `video_manager` to play a video's audio track in
   * sync with its decoded frames.
   *
   * Position/volume/attenuation/play-state are *not* set here --
   * `sync_video_audio()` applies those every tick from `video_manager`,
   * which reads `VideoComponent`'s fields and the owning object's
   * `world_transform()` itself (this class deliberately stays unaware of
   * `VideoComponent`, mirroring the existing separation of concerns: this
   * class owns miniaudio state, `video_manager` owns video playback
   * decisions).
   *
   * @param id           The owning object's stable `"id"` field.
   * @param format       Sample format of the frames that will be pushed.
   * @param channels     Channel count (e.g. 1 or 2).
   * @param sample_rate  Sample rate in Hz.
   * @return A handle for `push_video_audio_frames()`/
   *         `video_audio_cursor_pcm_frames()`, or `nullptr` on failure
   *         (engine/ring-buffer init error).
   */
  video_audio_handle start_video_audio(bison::key_t id, pcm_sample_format format, std::uint32_t channels,
      std::uint32_t sample_rate);

  /**
   * @brief Push @p frame_count interleaved PCM frames (in the format passed
   * to `start_video_audio()`) into @p handle's ring buffer.
   *
   * Safe to call from the decode thread that owns @p handle: the
   * underlying ring buffer is miniaudio's own `ma_pcm_rb`, lock-free for
   * single-producer/single-consumer use (one decode thread writing, the
   * engine's mixer thread reading) -- no additional locking is needed on
   * genie's side. **Caller contract**: do not call this after
   * `stop_video_audio()` has been called for the same id -- join/stop the
   * decode thread first (see `stop_video_audio()`'s doc comment).
   *
   * @return The number of frames actually written; less than
   *         @p frame_count if the ring buffer doesn't have room (the
   *         decode thread should back off/retry rather than block, since
   *         it must keep decoding video frames too).
   */
  std::size_t push_video_audio_frames(video_audio_handle handle, const void* interleaved_frames,
      std::size_t frame_count);

  /**
   * @brief The number of PCM frames the mixer has consumed so far from
   *        @p handle's stream -- the master clock `video_manager`'s AV-sync
   *        algorithm reads.
   * @return `std::nullopt` if @p handle is `nullptr`.
   */
  std::optional<std::uint64_t> video_audio_cursor_pcm_frames(video_audio_handle handle) const;

  /**
   * @brief Apply this tick's position/volume/attenuation/play-state to the
   *        push-PCM track for @p id created by `start_video_audio()`. A
   *        no-op if no track exists for @p id (e.g. the video has no audio
   *        stream, or hasn't started playing yet). Looping is intentionally
   *        never applied here -- `video_manager` loops by re-seeking its
   *        decoder and continuing to push PCM into the same track, not
   *        through miniaudio's own data-source loop range.
   * @param playing  Whether the track should currently be audible/advancing
   *                 (`false` freezes its cursor in place, mirroring
   *                 `audio_source`'s own paused handling).
   */
  void sync_video_audio(bison::key_t id, bool playing, float world_x, float world_y, float volume, bool muted,
      bison::key_t attenuation_model, float min_distance, float max_distance);

  /// @brief Turn panning and attenuation of the track of @p id off (a video
  ///        heard outside a scene) or on again (the default). A no-op if no
  ///        track exists.
  void set_video_audio_spatialized(bison::key_t id, bool spatialized);

  /**
   * @brief Tear down the push-PCM track created by `start_video_audio()`
   *        for @p id, if one exists. A no-op if none exists.
   *
   * **Caller contract**: `video_manager` must join/stop the decode thread
   * that owns this track's handle *before* calling this -- once this
   * returns, the handle returned by the original `start_video_audio()` call
   * is dangling.
   */
  void stop_video_audio(bison::key_t id);

 private:
  std::string music_name_;
  float music_volume_ = 1.0f;
  bool music_loop_ = true;
  asset_manager_ptr assets_;
  std::filesystem::path resource_dir_;

  struct engine_impl;
  std::unique_ptr<engine_impl> impl_;

  void start_or_update_source(bison::key_t id, object& obj, audio_source& src);
  std::filesystem::path resolve_sound_path(sound_asset& sa);
  /// The file of @p sound_name, loading its asset if nothing did yet. Empty,
  /// with a message in the log, when it cannot be played.
  std::filesystem::path load_sound_file(const std::string& sound_name);
  /// Plays @p sound_name on the music bus, repeating it if `music_loop_`.
  void start_music(const std::string& sound_name, float volume, std::uint32_t fade_in_ms);
};

/// @brief The shape of a whole sound file, for drawing.
struct waveform {
  /// @brief The lowest and highest sample of a stretch of the file.
  struct peak {
    float low = 0.0f;
    float high = 0.0f;
  };
  std::vector<peak> peaks; ///< Equally long stretches, all channels together.
  double seconds = 0.0;
  std::uint32_t sample_rate = 0;
  std::uint32_t channels = 0;
};

/**
 * @brief Decode all of @p file to its waveform. No session state: safe on a
 *        worker thread.
 * @param max_peaks  Upper bound of `peaks`; a file with enough samples gets
 *                   more than half of it.
 * @param cancel     Optional; decoding stops soon after it becomes true.
 * @return nullopt if the file cannot be decoded, is empty, or was cancelled.
 */
std::optional<waveform> read_waveform(
    const std::filesystem::path& file, std::size_t max_peaks = 4096, const std::atomic<bool>* cancel = nullptr);

/**
 * @brief Register `"__GenieAudioManager"` in the `"genie"` bison namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_audio_manager();

} // namespace bdg::genie
