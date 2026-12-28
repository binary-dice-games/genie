// MIT License © 2026 Binary Dice Games
/// @file video_manager.cpp
/// @brief Registers and implements the per-session video decode/playback
///        driver.
//
// Decoding itself is ogg_video_decoder's job (the only file that includes
// the Xiph codec headers); this file owns the decode threads, the frame
// hand-off and the AV-sync frame selection.

#include "src/video/video_manager.hpp"
#include "src/video/ogg_video_decoder.hpp"
#include "src/perf/perf_monitor.hpp"

#include "src/assets/video_asset.hpp"
#include "src/math/transform2d.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/video_component.hpp"

#include "src/bison/bison_sync.hpp"

#include <context/file_service.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

// Decode thread produces frames faster than they're consumed if playback is
// paused or briefly stalls -- cap the queue so a paused video doesn't decode
// (and hold in memory) its entire remaining length. The decode thread
// blocks (sleeps/retries) once the queue is full rather than dropping work,
// naturally throttling itself to roughly playback rate once steady-state.
constexpr std::size_t kMaxQueuedFrames = 4;

/// @brief One decoded, channel-composited video frame handed from the
///        decode thread to `tick()`'s AV-sync frame selection. `normal` is
///        only ever populated (and `has_normal` set) for `"Grid2x2"_key`'s
///        channel_layout -- every other layout leaves it empty.
struct decoded_frame {
  std::vector<std::uint8_t> rgba; // Albedo, with real alpha when a mask cell exists (else opaque).
  int width = 0;
  int height = 0;
  bool has_normal = false;
  std::vector<std::uint8_t> normal_rgba;
  // Monotonically increasing across loop restarts (spec/16_video/DESIGN.md's
  // "`video_manager` & the AV-sync algorithm" section) -- never resets to 0
  // after the first loop, so it stays directly comparable to the audio cursor's
  // own ever-increasing "frames delivered" count.
  double pts_seconds = 0.0;
};

// Copies the `cell_w` x `cell_h` block starting at pixel (@p x0, @p y0) out
// of @p native (@p native_w wide) into @p out (resized to fit) -- the
// building block composite_channels() uses to pull one grid cell out of a
// packed video frame, whichever channel that cell will end up feeding.
void extract_cell(const std::uint8_t* native, int native_w, int cell_w, int cell_h, int x0, int y0,
    std::vector<std::uint8_t>& out) {
  out.resize(static_cast<std::size_t>(cell_w) * static_cast<std::size_t>(cell_h) * 4);
  for (int y = 0; y < cell_h; ++y) {
    const std::uint8_t* src_row = native + (static_cast<std::size_t>(y0 + y) * native_w + x0) * 4;
    std::uint8_t* dst_row = out.data() + static_cast<std::size_t>(y) * cell_w * 4;
    std::memcpy(dst_row, src_row, static_cast<std::size_t>(cell_w) * 4);
  }
}

// Combines @p color's RGB with @p mask's luma (used as alpha -- mask is
// grayscale, so any channel works) into one real RGBA buffer.
void combine_color_and_mask(const std::vector<std::uint8_t>& color, const std::vector<std::uint8_t>& mask,
    int cell_w, int cell_h, std::vector<std::uint8_t>& out) {
  out.resize(static_cast<std::size_t>(cell_w) * static_cast<std::size_t>(cell_h) * 4);
  for (std::size_t i = 0, n = static_cast<std::size_t>(cell_w) * static_cast<std::size_t>(cell_h); i < n; ++i) {
    out[i * 4 + 0] = color[i * 4 + 0];
    out[i * 4 + 1] = color[i * 4 + 1];
    out[i * 4 + 2] = color[i * 4 + 2];
    out[i * 4 + 3] = mask[i * 4 + 0];
  }
}

/// @brief Splits a decoded native-resolution RGBA frame into @p out's
///        albedo(+alpha)/normal channel buffers per
///        @p channel_layout (spec/16_video/DESIGN.md's "Packed-channel
///        compositing" section, video_component::"channel_layout"'s doc comment
///        for the exact grid each layout describes): a 1x1 pass-through for
///        `"None"_key`, a 1x2 color+mask split for the two `"...IsMask"_key`
///        layouts, or a 2x2 color/mask/normal split for `"Grid2x2"_key`
///        (its bottom-right cell, once a depth map, is ignored:
///        spec/28_unified_deferred_rendering).
void composite_channels(const std::uint8_t* native_rgba, int native_w, int native_h, key_t channel_layout,
    decoded_frame& out) {
  out.has_normal = false;

  if (channel_layout.id == "SideBySideRightIsMask"_key.id && native_w >= 2) {
    int w = native_w / 2;
    int h = native_h;
    std::vector<std::uint8_t> color, mask;
    extract_cell(native_rgba, native_w, w, h, 0, 0, color);
    extract_cell(native_rgba, native_w, w, h, w, 0, mask);
    combine_color_and_mask(color, mask, w, h, out.rgba);
    out.width = w;
    out.height = h;
  } else if (channel_layout.id == "StackedBottomIsMask"_key.id && native_h >= 2) {
    int w = native_w;
    int h = native_h / 2;
    std::vector<std::uint8_t> color, mask;
    extract_cell(native_rgba, native_w, w, h, 0, 0, color);
    extract_cell(native_rgba, native_w, w, h, 0, h, mask);
    combine_color_and_mask(color, mask, w, h, out.rgba);
    out.width = w;
    out.height = h;
  } else if (channel_layout.id == "Grid2x2"_key.id && native_w >= 2 && native_h >= 2) {
    int w = native_w / 2;
    int h = native_h / 2;
    std::vector<std::uint8_t> color, mask;
    extract_cell(native_rgba, native_w, w, h, 0, 0, color);            // Top-left.
    extract_cell(native_rgba, native_w, w, h, w, 0, mask);              // Top-right.
    extract_cell(native_rgba, native_w, w, h, 0, h, out.normal_rgba);   // Bottom-left.
    combine_color_and_mask(color, mask, w, h, out.rgba);
    out.width = w;
    out.height = h;
    out.has_normal = true;
  } else {
    out.rgba.assign(native_rgba, native_rgba + static_cast<std::size_t>(native_w) * native_h * 4);
    out.width = native_w;
    out.height = native_h;
  }
}

} // namespace

// ── video_track: one object's live decode/playback state ────────────────────
//
// Holds zero bison state of its own -- everything here is plain C++,
// mirroring video_component's "component holds zero engine state" doc
// comment. Never relocated after its decode thread starts (stored as
// std::unique_ptr<video_track> in video_manager::impl::tracks, not by
// value), since the decode thread and render thread both hold a stable
// pointer to it for its entire lifetime.
struct video_track {
  std::thread decode_thread;
  std::atomic<bool> stop_requested{false};
  std::atomic<bool> paused{false};
  std::atomic<bool> loop{false};

  // Set by the decode thread once it has decoded everything it's going to
  // (stop requested, non-looping end-of-stream, or a decode error) and is
  // about to return.
  std::atomic<bool> decode_thread_done{false};
  bool decode_thread_join_requested = false;

  // Decode thread -> render thread frame hand-off.
  bison::synchronized<std::deque<decoded_frame>> pending_frames;

  // Audio format handshake (spec/16_video/DESIGN.md's "`audio_manager`'s
  // push-PCM extension" section): the decode thread discovers the audio
  // stream's format and publishes it here; tick() (the only thread allowed to
  // call into audio_manager, other than the lock-free PCM push) creates the
  // push-PCM track and publishes the resulting handle back for the decode
  // thread to start feeding.
  std::atomic<bool> audio_format_ready{false};
  std::atomic<std::uint32_t> audio_channels{0};
  std::atomic<std::uint32_t> audio_sample_rate{0};
  std::atomic<void*> audio_handle{nullptr};
  bool has_audio = false; // Render-thread-only: mirrors audio_handle != nullptr once observed.

  // Where playback began (set_start_time()); set before the thread starts.
  double start_seconds = 0.0;

  // Wall-clock master clock, used only until (or unless) has_audio becomes
  // true. Monotonic across loop restarts, matching decoded_frame::pts_seconds
  // -- see composite_alpha()'s neighboring pts comment.
  double wall_clock_elapsed = 0.0;
  std::chrono::steady_clock::time_point wall_clock_resume_time;
  bool wall_clock_running = false;

  // Render-thread-owned "currently displayed" frame -- current_frame()
  // reads this; only tick()'s frame-selection step ever writes it.
  // front_normal_rgba shares front_width/front_height with front_rgba
  // (every layout's grid cells are equal-sized) and is only ever populated
  // when front_has_normal is true (i.e. this track's channel_layout is
  // "Grid2x2"_key).
  std::vector<std::uint8_t> front_rgba;
  int front_width = 0;
  int front_height = 0;
  std::uint64_t front_version = 0;
  bool front_has_normal = false;
  std::vector<std::uint8_t> front_normal_rgba;
  double front_pts = 0.0;

  bool finished = false; // True once a non-looping video has held its last frame.
  key_t last_play_state{0U};
  std::int32_t last_request_id = 0;

  // One GPU texture handle per atlas channel this track feeds -- opaque
  // to this class, see video_manager.hpp's cached_gpu_texture() doc comment.
  void* cached_gpu_texture_albedo = nullptr;
  void* cached_gpu_texture_normal = nullptr;
};

// ── decode thread ─────────────────────────────────────────────────────────────

namespace {

// Runs entirely on its own thread. @p audio is a non-owning pointer, safe
// for the thread's lifetime because video_manager's destructor joins every
// track's decode thread before its own members (including audio_) are torn
// down.
void decode_thread_main(video_track* track, std::filesystem::path path, key_t channel_layout, audio_manager* audio) {
  ogg_video_decoder decoder;
  if (!decoder.open(path)) {
    // Missing file, not Ogg, or no Theora stream: this track never shows a
    // frame (spec/16_video/DESIGN.md, error handling).
    track->decode_thread_done.store(true, std::memory_order_release);
    return;
  }

  // Audio format handshake: publish the stream's format for tick() to create
  // the push-PCM track, then wait (briefly) for its handle so the first
  // decoded audio is not dropped. Give up after ~2s and play video-only
  // (has_audio stays false; AV-sync falls back to the wall clock) -- e.g.
  // audio_manager has no playback device.
  const std::uint32_t audio_channels = decoder.audio_channels();
  void* audio_handle = nullptr;
  if (decoder.has_audio()) {
    track->audio_channels.store(audio_channels, std::memory_order_relaxed);
    track->audio_sample_rate.store(decoder.audio_sample_rate(), std::memory_order_relaxed);
    track->audio_format_ready.store(true, std::memory_order_release);
    for (int waited_ms = 0; waited_ms < 2000 && !track->stop_requested.load(); waited_ms += 10) {
      audio_handle = track->audio_handle.load(std::memory_order_acquire);
      if (audio_handle)
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }

  if (track->start_seconds > 0.0 && !decoder.seek(track->start_seconds, &track->stop_requested) &&
      track->stop_requested.load()) {
    track->decode_thread_done.store(true, std::memory_order_release);
    return;
  }

  // Timestamps restart at 0 after every rewind(); loop_pts_offset keeps
  // decoded_frame::pts_seconds monotonic across loops.
  double loop_pts_offset = 0.0;
  double pass_end_seconds = 0.0; // End time of the last frame of this pass.
  int frames_this_pass = 0;

  ogg_video_decoder::video_frame frame;
  std::vector<float> pcm; // Decoded audio the track has not taken yet.
  std::size_t pcm_pushed = 0; // Frames of `pcm` already pushed.
  bool audio_ended = false;
  bool video_ended = false;

  // Audio and video are pulled independently: the file interleaves them
  // coarsely (a second of audio can follow a second of video), so decoding in
  // file order while holding back video would starve the audio clock and make
  // playback stutter. Neither side ever blocks the other.
  while (!track->stop_requested.load(std::memory_order_relaxed)) {
    if (track->paused.load(std::memory_order_relaxed)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      continue;
    }
    bool progressed = false;
    audio_handle = track->audio_handle.load(std::memory_order_acquire);
    const bool playing_audio = audio_handle != nullptr && audio_channels != 0;
    if (playing_audio && !audio_ended) {
      if (pcm_pushed * audio_channels >= pcm.size()) {
        pcm_pushed = 0;
        perf::background_scope perf_scope(perf::background_id::video_decode);
        if (decoder.read_audio(pcm) != ogg_video_decoder::result::audio) {
          audio_ended = true;
          pcm.clear();
        }
      }
      const std::size_t total = pcm.size() / audio_channels;
      if (pcm_pushed < total) {
        const std::size_t written = audio->push_video_audio_frames(
            audio_handle, pcm.data() + pcm_pushed * audio_channels, total - pcm_pushed);
        pcm_pushed += written;
        progressed = written > 0;
      }
    }

    const bool queue_full = track->pending_frames.withRLock(
        [](const std::deque<decoded_frame>& q) { return q.size() >= kMaxQueuedFrames; });
    if (!queue_full && !video_ended) {
      ogg_video_decoder::result result;
      {
        perf::background_scope perf_scope(perf::background_id::video_decode);
        result = decoder.read_video(frame);
      }
      if (result == ogg_video_decoder::result::video) {
        decoded_frame out;
        out.pts_seconds = frame.pts_seconds + loop_pts_offset;
        pass_end_seconds = std::max(pass_end_seconds, frame.pts_seconds + decoder.frame_duration());
        ++frames_this_pass;
        composite_channels(frame.rgba.data(), frame.width, frame.height, channel_layout, out);
        track->pending_frames.withWLock([&](std::deque<decoded_frame>& q) { q.push_back(std::move(out)); });
        if (!playing_audio)
          decoder.discard_audio();
        progressed = true;
      } else {
        video_ended = true;
      }
    }

    const bool audio_drained =
        !playing_audio || (audio_ended && pcm_pushed * audio_channels >= pcm.size());
    if (video_ended && audio_drained) {
      if (!track->loop.load(std::memory_order_relaxed) || frames_this_pass == 0 || !decoder.rewind())
        break; // Non-looping end of stream, or a decode error.
      loop_pts_offset += pass_end_seconds;
      pass_end_seconds = 0.0;
      frames_this_pass = 0;
      video_ended = false;
      audio_ended = false;
      continue;
    }
    if (!progressed)
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }

  track->decode_thread_done.store(true, std::memory_order_release);
}
} // namespace

// ── video_manager::impl ───────────────────────────────────────────────────────

struct video_manager::impl {
  std::unordered_map<key_t, std::unique_ptr<video_track>, key_t, key_t> tracks;
  std::vector<void*> orphaned_textures;
  std::unordered_map<key_t, double, key_t, key_t> start_times;
};

// ── construction ──────────────────────────────────────────────────────────────

video_manager_ptr video_manager::instantiate(
    asset_manager_ptr assets, audio_manager_ptr audio, std::filesystem::path resource_dir) {
  return std::make_shared<video_manager>(
      dynamic::instantiate("genie"_key, "__GenieVideoManager"_key), std::move(assets), std::move(audio),
      std::move(resource_dir));
}

video_manager::video_manager(
    dynamic&& base, asset_manager_ptr assets, audio_manager_ptr audio, std::filesystem::path resource_dir)
    : dynamic(std::move(base)),
      assets_(std::move(assets)),
      audio_(std::move(audio)),
      resource_dir_(std::move(resource_dir)),
      impl_(std::make_unique<impl>()) {}

video_manager::~video_manager() {
  for (auto& [id, track] : impl_->tracks) {
    track->stop_requested.store(true, std::memory_order_relaxed);
    if (track->decode_thread.joinable())
      track->decode_thread.join();
    if (track->has_audio)
      audio_->stop_video_audio(id);
  }
}

// ── path resolution ───────────────────────────────────────────────────────────

std::filesystem::path video_manager::resolve_video_path(video_asset& va) {
  auto path = va.get_as<std::string>("path"_key, "");
  if (path.empty())
    return {};
  return wish::file_service::resolve_path(path, resource_dir_, /*allow_absolute=*/false);
}

namespace {

// Queues every non-null cached GPU texture handle this track currently
// holds (one per atlas channel it fed) onto @p orphaned, for the
// renderer to destroy_dynamic_texture() each one -- called wherever a
// track is torn down (request_id-bumped restart, scene eviction).
void orphan_cached_textures(video_track& track, std::vector<void*>& orphaned) {
  if (track.cached_gpu_texture_albedo)
    orphaned.push_back(track.cached_gpu_texture_albedo);
  if (track.cached_gpu_texture_normal)
    orphaned.push_back(track.cached_gpu_texture_normal);
}

void stop_decode_and_audio(key_t id, video_track& track, audio_manager& audio) {
  if (!track.decode_thread_join_requested) {
    track.stop_requested.store(true, std::memory_order_relaxed);
    track.decode_thread_join_requested = true;
  }
  if (track.decode_thread.joinable())
    track.decode_thread.join();
  if (track.has_audio) {
    audio.stop_video_audio(id);
    track.has_audio = false;
    track.audio_handle.store(nullptr, std::memory_order_relaxed);
  }
}

double master_clock_seconds(video_track& track, audio_manager& audio) {
  if (track.has_audio) {
    auto frames = audio.video_audio_cursor_pcm_frames(track.audio_handle.load(std::memory_order_acquire));
    std::uint32_t sample_rate = track.audio_sample_rate.load(std::memory_order_relaxed);
    if (frames && sample_rate > 0)
      return track.start_seconds + static_cast<double>(*frames) / static_cast<double>(sample_rate);
  }
  if (!track.wall_clock_running)
    return track.wall_clock_elapsed;
  auto now = std::chrono::steady_clock::now();
  return track.wall_clock_elapsed + std::chrono::duration<double>(now - track.wall_clock_resume_time).count();
}

void select_display_frame(video_track& track, double t) {
  decoded_frame best;
  bool have_best = false;
  track.pending_frames.withWLock([&](std::deque<decoded_frame>& q) {
    while (!q.empty() && q.front().pts_seconds <= t) {
      best = std::move(q.front());
      q.pop_front();
      have_best = true;
    }
  });
  if (have_best) {
    track.front_rgba = std::move(best.rgba);
    track.front_width = best.width;
    track.front_height = best.height;
    track.front_has_normal = best.has_normal;
    track.front_normal_rgba = std::move(best.normal_rgba);
    track.front_pts = best.pts_seconds;
    ++track.front_version;
  }
}

bool pending_frames_empty(video_track& track) {
  return track.pending_frames.withRLock([](const std::deque<decoded_frame>& q) { return q.empty(); });
}

} // namespace

// ── tick() ────────────────────────────────────────────────────────────────────

void video_manager::start_or_update_track(key_t id, object& obj, video_component& comp) {
  key_t play_state = comp.play_state();
  auto request_id = comp.play_request_id();
  bool autoplay = comp.autoplay();
  bool loop = comp.loop();
  float volume = comp.volume();
  bool muted = comp.muted();
  key_t attenuation_model = comp.attenuation_model();
  float min_distance = comp.min_distance();
  float max_distance = comp.max_distance();
  key_t channel_layout = comp.channel_layout();

  auto it = impl_->tracks.find(id);

  if (it == impl_->tracks.end()) {
    bool never_seen_autoplay = autoplay && play_state.id == "stopped"_key.id && request_id == 0;
    if (play_state.id != "playing"_key.id && !never_seen_autoplay)
      return;

    video_asset* va = comp.resolved_video(*assets_);
    if (!va)
      return;
    auto path = resolve_video_path(*va);
    if (path.empty())
      return;

    auto track = std::make_unique<video_track>();
    track->loop.store(loop, std::memory_order_relaxed);
    track->last_play_state = "playing"_key;
    track->last_request_id = request_id;
    track->wall_clock_running = true;
    track->wall_clock_resume_time = std::chrono::steady_clock::now();
    if (auto start = impl_->start_times.find(id); start != impl_->start_times.end()) {
      track->start_seconds = std::max(start->second, 0.0);
      track->wall_clock_elapsed = track->start_seconds;
      impl_->start_times.erase(start);
    }

    video_track* raw = track.get();
    audio_manager* audio_raw = audio_.get();
    track->decode_thread = std::thread([raw, path, channel_layout, audio_raw]() {
      decode_thread_main(raw, path, channel_layout, audio_raw);
    });
    impl_->tracks.emplace(id, std::move(track));

    if (never_seen_autoplay)
      comp.set_play_state("playing"_key);
    return;
  }

  video_track& track = *it->second;

  if (play_state.id == "stopped"_key.id) {
    stop_decode_and_audio(id, track, *audio_);
    track.last_play_state = play_state;
    track.last_request_id = request_id;
    return;
  }

  bool request_changed = request_id != track.last_request_id;
  if (request_changed) {
    stop_decode_and_audio(id, track, *audio_);
    orphan_cached_textures(track, impl_->orphaned_textures);
    impl_->tracks.erase(it);
    start_or_update_track(id, obj, comp);
    return;
  }

  track.loop.store(loop, std::memory_order_relaxed);
  bool now_paused = play_state.id == "paused"_key.id;
  if (now_paused != track.paused.load(std::memory_order_relaxed)) {
    if (now_paused) {
      track.wall_clock_elapsed = master_clock_seconds(track, *audio_);
      track.wall_clock_running = false;
    } else {
      track.wall_clock_resume_time = std::chrono::steady_clock::now();
      track.wall_clock_running = true;
    }
    track.paused.store(now_paused, std::memory_order_relaxed);
  }

  // Audio format handshake: create the push-PCM track once the decode
  // thread has determined the audio stream's format (see video_track's doc
  // comment).
  if (track.audio_format_ready.load(std::memory_order_acquire) &&
      track.audio_handle.load(std::memory_order_relaxed) == nullptr) {
    auto handle = audio_->start_video_audio(id, audio_manager::pcm_sample_format::f32,
        track.audio_channels.load(std::memory_order_relaxed), track.audio_sample_rate.load(std::memory_order_relaxed));
    track.audio_handle.store(handle, std::memory_order_release);
    track.has_audio = handle != nullptr;
  }

  transform2d world = obj.world_transform();
  if (track.has_audio) {
    audio_->sync_video_audio(
        id, !now_paused, world.tx, world.ty, volume, muted, attenuation_model, min_distance, max_distance);
  }

  // A seek takes a while: the clock waits for its first frame.
  if (track.start_seconds > 0.0 && track.front_width == 0)
    track.wall_clock_resume_time = std::chrono::steady_clock::now();
  double t = master_clock_seconds(track, *audio_);
  select_display_frame(track, t);

  if (!loop && track.decode_thread_done.load(std::memory_order_acquire) && pending_frames_empty(track) &&
      !track.finished) {
    track.finished = true;
    stop_decode_and_audio(id, track, *audio_);
    comp.set_play_state("stopped"_key);
  }

  track.last_play_state = play_state;
  track.last_request_id = request_id;
}

void video_manager::release_scene_state() {
  for (auto& [id, track] : impl_->tracks) {
    stop_decode_and_audio(id, *track, *audio_);
    orphan_cached_textures(*track, impl_->orphaned_textures);
  }
  impl_->tracks.clear();
}

void video_manager::forget_objects(const std::vector<key_t>& ids) {
  for (key_t id : ids) {
    auto it = impl_->tracks.find(id);
    if (it == impl_->tracks.end())
      continue;
    stop_decode_and_audio(id, *it->second, *audio_);
    orphan_cached_textures(*it->second, impl_->orphaned_textures);
    impl_->tracks.erase(it);
  }
}

void video_manager::tick(scene& sc) {
  std::unordered_set<key_t, key_t, key_t> seen_ids;
  sc.for_each_component<video_component>("VideoComponent"_key, [&](layer&, object& obj, video_component& comp) {
    key_t id = obj.id();
    seen_ids.insert(id);
    start_or_update_track(id, obj, comp);
  });

  // Evict anything tracked from a previous tick that this tick's fresh walk
  // didn't visit (object removed from the scene, or its VideoComponent
  // detached) -- mirrors audio_manager::tick()'s/animation_manager's
  // identical self-healing eviction.
  for (auto it = impl_->tracks.begin(); it != impl_->tracks.end();) {
    if (!seen_ids.count(it->first)) {
      stop_decode_and_audio(it->first, *it->second, *audio_);
      orphan_cached_textures(*it->second, impl_->orphaned_textures);
      it = impl_->tracks.erase(it);
    } else {
      ++it;
    }
  }
}

// ── frame / texture-handle access ────────────────────────────────────────────

video_manager::frame_view video_manager::current_frame(key_t object_id) const {
  auto it = impl_->tracks.find(object_id);
  if (it == impl_->tracks.end() || it->second->front_width == 0)
    return {};
  video_track& track = *it->second;
  frame_view view{track.front_rgba.data(), track.front_width, track.front_height, track.front_version};
  if (track.front_has_normal)
    view.normal_pixels = track.front_normal_rgba.data();
  view.pts_seconds = track.front_pts;
  return view;
}

void video_manager::set_start_time(key_t object_id, double seconds) {
  impl_->start_times[object_id] = seconds;
}

namespace {
void*& cached_texture_slot(video_track& track, video_manager::texture_channel channel) {
  switch (channel) {
    case video_manager::texture_channel::Normal:
      return track.cached_gpu_texture_normal;
    case video_manager::texture_channel::Albedo:
    default:
      return track.cached_gpu_texture_albedo;
  }
}
} // namespace

void* video_manager::cached_gpu_texture(key_t object_id, texture_channel channel) const {
  auto it = impl_->tracks.find(object_id);
  return it == impl_->tracks.end() ? nullptr : cached_texture_slot(*it->second, channel);
}

void video_manager::set_cached_gpu_texture(key_t object_id, texture_channel channel, void* handle) {
  auto it = impl_->tracks.find(object_id);
  if (it != impl_->tracks.end())
    cached_texture_slot(*it->second, channel) = handle;
}

std::vector<void*> video_manager::take_orphaned_gpu_textures() {
  std::vector<void*> result = std::move(impl_->orphaned_textures);
  impl_->orphaned_textures.clear();
  return result;
}

// ── test-only introspection ──────────────────────────────────────────────────

bool video_manager::debug_is_playing(key_t object_id) const {
  auto it = impl_->tracks.find(object_id);
  if (it == impl_->tracks.end())
    return false;
  return it->second->last_play_state.id == "playing"_key.id;
}

bool video_manager::debug_is_finished(key_t object_id) const {
  auto it = impl_->tracks.find(object_id);
  return it == impl_->tracks.end() ? false : it->second->finished;
}

bool video_manager::debug_has_audio(key_t object_id) const {
  auto it = impl_->tracks.find(object_id);
  return it != impl_->tracks.end() && it->second->has_audio;
}

void video_manager::memory_usage(std::vector<perf::memory_item>& out) const {
  for (const auto& [id, track] : impl_->tracks) {
    size_t frames = 0;
    uint64_t bytes = track->front_rgba.capacity() + track->front_normal_rgba.capacity();
    track->pending_frames.withRLock([&](const std::deque<decoded_frame>& queue) {
      frames = queue.size();
      for (const decoded_frame& frame : queue)
        bytes += frame.rgba.capacity() + frame.normal_rgba.capacity();
    });
    out.push_back({perf::memory_domain::system, perf::memory_category::video,
        "Video " + std::to_string(track->front_width) + " x " + std::to_string(track->front_height),
        std::to_string(frames) + " frames queued", bytes});
  }
}

std::size_t video_manager::debug_live_track_count() const {
  return impl_->tracks.size();
}

// ── registration ──────────────────────────────────────────────────────────────

void register_video_manager() {
  auto proto = dynamic_ptr{"__GenieVideoManager"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Video Manager"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-session driver of every video_component's decode/playback state: opens "
                        "each video's decode thread, selects the current frame via its AV-sync "
                        "algorithm, and plays its audio track spatialized through audio_manager."));
  dynamic::addClass("genie"_key, std::move(proto));
}

bool decode_video_thumbnail(const std::filesystem::path& path, int size, std::vector<std::uint8_t>& rgba) {
  rgba.clear();
  ogg_video_decoder decoder;
  if (size <= 0 || !decoder.open(path))
    return false;
  ogg_video_decoder::video_frame frame;
  std::vector<float> pcm;
  for (;;) { // Skip audio until the first picture.
    const auto r = decoder.read(frame, pcm);
    if (r == ogg_video_decoder::result::video)
      break;
    if (r != ogg_video_decoder::result::audio)
      return false;
  }
  const int src_w = frame.width, src_h = frame.height;
  if (src_w <= 0 || src_h <= 0)
    return false;
  const double fit = std::min(double(size) / src_w, double(size) / src_h);
  const int dst_w = std::max(1, int(src_w * fit)), dst_h = std::max(1, int(src_h * fit));
  rgba.assign(static_cast<std::size_t>(size) * size * 4, 0);
  const int ox = (size - dst_w) / 2, oy = (size - dst_h) / 2;
  // Bilinear resample of the frame into the centered rectangle.
  for (int y = 0; y < dst_h; ++y) {
    const double sy = std::clamp((y + 0.5) * src_h / dst_h - 0.5, 0.0, double(src_h - 1));
    const int y0 = int(sy), y1 = std::min(y0 + 1, src_h - 1);
    const double fy = sy - y0;
    for (int x = 0; x < dst_w; ++x) {
      const double sx = std::clamp((x + 0.5) * src_w / dst_w - 0.5, 0.0, double(src_w - 1));
      const int x0 = int(sx), x1 = std::min(x0 + 1, src_w - 1);
      const double fx = sx - x0;
      std::uint8_t* out = &rgba[(static_cast<std::size_t>(oy + y) * size + ox + x) * 4];
      for (int c = 0; c < 4; ++c) {
        auto at = [&](int px, int py) {
          return double(frame.rgba[(static_cast<std::size_t>(py) * src_w + px) * 4 + c]);
        };
        const double top = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * fx;
        const double bottom = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * fx;
        out[c] = static_cast<std::uint8_t>(top + (bottom - top) * fy + 0.5);
      }
    }
  }
  return true;
}

} // namespace bdg::genie
