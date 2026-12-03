// MIT License © 2026 Binary Dice Games
/// @file video_manager.cpp
/// @brief Registers and implements the per-session video decode/playback
///        driver.
//
// The sole translation unit that includes FFmpeg's libav* headers -- see
// video_manager.hpp's pimpl note. This file is only compiled when
// GENIE_ENABLE_VIDEO is on (see src/CMakeLists.txt); video_asset and
// video_component carry no FFmpeg dependency of their own.
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include "src/video/video_manager.hpp"
#include "src/packaging/vfs.hpp"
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

  bool finished = false; // True once a non-looping video has held its last frame.
  key_t last_play_state{0U};
  std::int32_t last_request_id = 0;

  // One GPU texture handle per material channel this track feeds -- opaque
  // to this class, see video_manager.hpp's cached_gpu_texture() doc comment.
  void* cached_gpu_texture_albedo = nullptr;
  void* cached_gpu_texture_normal = nullptr;
};

// ── decode thread ─────────────────────────────────────────────────────────────

namespace {

struct open_codec_result {
  int stream_index = -1;
  AVCodecContext* codec_ctx = nullptr;
};

open_codec_result open_best_stream(AVFormatContext* fmt_ctx, AVMediaType type) {
  open_codec_result result;
  const AVCodec* codec = nullptr;
  int stream_index = av_find_best_stream(fmt_ctx, type, -1, -1, &codec, 0);
  if (stream_index < 0 || !codec)
    return result;

  AVCodecContext* ctx = avcodec_alloc_context3(codec);
  if (!ctx)
    return result;
  if (avcodec_parameters_to_context(ctx, fmt_ctx->streams[stream_index]->codecpar) < 0 ||
      avcodec_open2(ctx, codec, nullptr) < 0) {
    avcodec_free_context(&ctx);
    return result;
  }

  result.stream_index = stream_index;
  result.codec_ctx = ctx;
  return result;
}

// ── FFmpeg custom I/O over genie's virtual file system ─────────────────────
//
// Videos are opened through genie::vfs (spec/36_asset_packages section 4.3)
// with an AVIOContext whose opaque is a heap genie::file_reader. Pair
// open_input() with close_input(), which frees the custom I/O too.

int vfs_avio_read(void* opaque, uint8_t* buf, int size) {
  auto* r = static_cast<file_reader*>(opaque);
  const auto n = r->read(buf, static_cast<std::size_t>(size));
  return n == 0 ? AVERROR_EOF : static_cast<int>(n);
}

int64_t vfs_avio_seek(void* opaque, int64_t offset, int whence) {
  auto* r = static_cast<file_reader*>(opaque);
  if (whence & AVSEEK_SIZE)
    return static_cast<int64_t>(r->size());
  int64_t base = 0;
  switch (whence & ~AVSEEK_FORCE) {
    case SEEK_CUR:
      base = static_cast<int64_t>(r->tell());
      break;
    case SEEK_END:
      base = static_cast<int64_t>(r->size());
      break;
    default:
      break;
  }
  const int64_t target = base + offset;
  if (target < 0 || !r->seek(static_cast<std::uint64_t>(target)))
    return -1;
  return target;
}

/// @brief avformat_open_input() over genie::vfs. @return 0 on success.
int open_input(AVFormatContext** ctx, const std::filesystem::path& path) {
  auto reader = vfs::open(path);
  if (!reader)
    return -1;
  constexpr int kBufferSize = 64 * 1024;
  auto* buffer = static_cast<unsigned char*>(av_malloc(kBufferSize));
  if (!buffer)
    return -1;
  AVIOContext* io = avio_alloc_context(buffer, kBufferSize, 0, reader.get(), vfs_avio_read, nullptr, vfs_avio_seek);
  if (!io) {
    av_free(buffer);
    return -1;
  }
  AVFormatContext* fmt = avformat_alloc_context();
  if (!fmt) {
    av_freep(&io->buffer);
    avio_context_free(&io);
    return -1;
  }
  fmt->pb = io;
  fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
  file_reader* raw = reader.release();
  const std::string name = path.filename().string();
  if (avformat_open_input(&fmt, name.c_str(), nullptr, nullptr) != 0) {
    // avformat_open_input() frees fmt on failure, but not the custom I/O.
    av_freep(&io->buffer);
    avio_context_free(&io);
    delete raw;
    return -1;
  }
  *ctx = fmt;
  return 0;
}

/// @brief avformat_close_input() plus the custom I/O from open_input().
void close_input(AVFormatContext** ctx) {
  if (!ctx || !*ctx)
    return;
  AVIOContext* io = (*ctx)->pb;
  avformat_close_input(ctx);
  if (io) {
    delete static_cast<file_reader*>(io->opaque);
    av_freep(&io->buffer);
    avio_context_free(&io);
  }
}

// Runs entirely on its own thread. @p audio is a non-owning pointer, safe
// for the thread's lifetime because video_manager's destructor joins every
// track's decode thread before its own members (including audio_) are torn
// down.
void decode_thread_main(video_track* track, std::filesystem::path path, key_t channel_layout, audio_manager* audio) {
  AVFormatContext* fmt_ctx = nullptr;
  if (open_input(&fmt_ctx, path) != 0) {
    track->decode_thread_done.store(true, std::memory_order_release);
    return;
  }
  if (avformat_find_stream_info(fmt_ctx, nullptr) < 0) {
    close_input(&fmt_ctx);
    track->decode_thread_done.store(true, std::memory_order_release);
    return;
  }

  open_codec_result video = open_best_stream(fmt_ctx, AVMEDIA_TYPE_VIDEO);
  if (video.stream_index < 0) {
    // No usable video stream -- nothing this track can ever display.
    close_input(&fmt_ctx);
    track->decode_thread_done.store(true, std::memory_order_release);
    return;
  }
  open_codec_result audio_stream = open_best_stream(fmt_ctx, AVMEDIA_TYPE_AUDIO);

  SwsContext* sws_ctx = sws_getContext(video.codec_ctx->width, video.codec_ctx->height, video.codec_ctx->pix_fmt,
      video.codec_ctx->width, video.codec_ctx->height, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
  if (!sws_ctx) {
    // Can't convert this video's pixel format to RGBA -- nothing this track
    // can ever display.
    if (audio_stream.codec_ctx)
      avcodec_free_context(&audio_stream.codec_ctx);
    avcodec_free_context(&video.codec_ctx);
    close_input(&fmt_ctx);
    track->decode_thread_done.store(true, std::memory_order_release);
    return;
  }

  SwrContext* swr_ctx = nullptr;
  std::uint32_t audio_channels = 0;
  std::uint32_t audio_sample_rate = 0;
  if (audio_stream.stream_index >= 0 && sws_ctx) {
    audio_channels = static_cast<std::uint32_t>(audio_stream.codec_ctx->ch_layout.nb_channels);
    audio_sample_rate = static_cast<std::uint32_t>(audio_stream.codec_ctx->sample_rate);
    int swr_result = swr_alloc_set_opts2(&swr_ctx, &audio_stream.codec_ctx->ch_layout, AV_SAMPLE_FMT_FLT,
        audio_stream.codec_ctx->sample_rate, &audio_stream.codec_ctx->ch_layout, audio_stream.codec_ctx->sample_fmt,
        audio_stream.codec_ctx->sample_rate, 0, nullptr);
    if (swr_result < 0 || !swr_ctx || swr_init(swr_ctx) < 0) {
      if (swr_ctx)
        swr_free(&swr_ctx);
      swr_ctx = nullptr;
    } else {
      track->audio_channels.store(audio_channels, std::memory_order_relaxed);
      track->audio_sample_rate.store(audio_sample_rate, std::memory_order_relaxed);
      track->audio_format_ready.store(true, std::memory_order_release);
    }
  }

  // Wait (briefly) for tick() to create the push-PCM audio track and
  // publish its handle, so the very first decoded audio doesn't get
  // dropped. Give up after ~2s and proceed video-only (has_audio stays
  // false; AV-sync falls back to wall-clock) if it never arrives -- e.g.
  // audio_manager has no real playback device, or ran out of tracks.
  void* audio_handle = nullptr;
  if (swr_ctx) {
    for (int waited_ms = 0; waited_ms < 2000 && !track->stop_requested.load(); waited_ms += 10) {
      audio_handle = track->audio_handle.load(std::memory_order_acquire);
      if (audio_handle)
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }

  const AVStream* video_time_base_stream = fmt_ctx->streams[video.stream_index];
  double stream_duration_seconds = fmt_ctx->duration != AV_NOPTS_VALUE
      ? static_cast<double>(fmt_ctx->duration) / AV_TIME_BASE
      : (video_time_base_stream->duration != AV_NOPTS_VALUE
                ? static_cast<double>(video_time_base_stream->duration) * av_q2d(video_time_base_stream->time_base)
                : 0.0);
  double loop_pts_offset = 0.0;
  double last_video_pts_seconds = 0.0;

  AVPacket* packet = av_packet_alloc();
  AVFrame* frame = av_frame_alloc();
  std::vector<std::uint8_t> native_rgba(
      static_cast<std::size_t>(video.codec_ctx->width) * static_cast<std::size_t>(video.codec_ctx->height) * 4);
  std::uint8_t* dst_planes[4] = {native_rgba.data(), nullptr, nullptr, nullptr};
  int dst_linesize[4] = {video.codec_ctx->width * 4, 0, 0, 0};

  // Drains every frame currently buffered inside video.codec_ctx (called
  // after a normal avcodec_send_packet(), and again after a flush
  // avcodec_send_packet(..., nullptr) at end-of-stream/before a loop-seek --
  // decoders reorder/buffer frames internally, so the tail frame(s) of any
  // segment only ever appear once a flush signal is sent, never from the
  // packet that logically produced them).
  auto drain_video_frames = [&]() {
    while (avcodec_receive_frame(video.codec_ctx, frame) == 0) {
      sws_scale(sws_ctx, frame->data, frame->linesize, 0, video.codec_ctx->height, dst_planes, dst_linesize);

      int64_t raw_pts = frame->best_effort_timestamp != AV_NOPTS_VALUE ? frame->best_effort_timestamp : frame->pts;
      double pts_seconds =
          raw_pts != AV_NOPTS_VALUE ? raw_pts * av_q2d(video_time_base_stream->time_base) : last_video_pts_seconds;
      last_video_pts_seconds = pts_seconds;

      decoded_frame out;
      out.pts_seconds = pts_seconds + loop_pts_offset;
      composite_channels(native_rgba.data(), video.codec_ctx->width, video.codec_ctx->height, channel_layout, out);

      track->pending_frames.withWLock([&](std::deque<decoded_frame>& q) { q.push_back(std::move(out)); });
      av_frame_unref(frame);
    }
  };

  // Same role as drain_video_frames(), for the audio codec context.
  auto drain_audio_frames = [&]() {
    while (avcodec_receive_frame(audio_stream.codec_ctx, frame) == 0) {
      int out_bytes =
          av_samples_get_buffer_size(nullptr, static_cast<int>(audio_channels), frame->nb_samples, AV_SAMPLE_FMT_FLT, 1);
      if (out_bytes > 0) {
        std::vector<std::uint8_t> out_buf(static_cast<std::size_t>(out_bytes));
        std::uint8_t* out_planes[1] = {out_buf.data()};
        int converted = swr_convert(
            swr_ctx, out_planes, frame->nb_samples, const_cast<const std::uint8_t**>(frame->data), frame->nb_samples);
        audio_handle = track->audio_handle.load(std::memory_order_acquire);
        if (converted > 0 && audio_handle) {
          std::size_t frames_to_push = static_cast<std::size_t>(converted);
          const std::uint8_t* push_cursor = out_buf.data();
          int bytes_per_frame = static_cast<int>(audio_channels) * static_cast<int>(sizeof(float));
          // Retry on backpressure (ring buffer full) rather than dropping
          // samples -- the ~500ms buffer plus this short sleep is enough
          // slack for ordinary decode jitter.
          while (frames_to_push > 0 && !track->stop_requested.load(std::memory_order_relaxed)) {
            std::size_t written = audio->push_video_audio_frames(audio_handle, push_cursor, frames_to_push);
            push_cursor += written * static_cast<std::size_t>(bytes_per_frame);
            frames_to_push -= written;
            if (frames_to_push > 0)
              std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
        }
      }
      av_frame_unref(frame);
    }
  };

  bool decode_error = false;
  while (!track->stop_requested.load(std::memory_order_relaxed)) {
    if (track->paused.load(std::memory_order_relaxed)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      continue;
    }

    bool queue_full = track->pending_frames.withRLock(
        [](const std::deque<decoded_frame>& q) { return q.size() >= kMaxQueuedFrames; });
    if (queue_full) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      continue;
    }

    int read_result = av_read_frame(fmt_ctx, packet);
    if (read_result < 0) {
      // Flush both decoders regardless of looping or not: a decoder holds
      // frames back internally for reordering, so the tail frame(s) of
      // *every* pass (including each loop iteration, not just the final
      // one) only surface once a null-packet flush is sent -- skipping
      // this would silently drop the last frame(s) of every loop, not just
      // the very end.
      avcodec_send_packet(video.codec_ctx, nullptr);
      drain_video_frames();
      if (audio_stream.codec_ctx && swr_ctx) {
        avcodec_send_packet(audio_stream.codec_ctx, nullptr);
        drain_audio_frames();
      }

      if (read_result == AVERROR_EOF && track->loop.load(std::memory_order_relaxed)) {
        av_seek_frame(fmt_ctx, -1, 0, AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(video.codec_ctx);
        if (audio_stream.codec_ctx)
          avcodec_flush_buffers(audio_stream.codec_ctx);
        loop_pts_offset += stream_duration_seconds > 0.0 ? stream_duration_seconds : last_video_pts_seconds;
        continue;
      }
      decode_error = read_result != AVERROR_EOF;
      break; // Non-looping end-of-stream, or a real read error either way stop decoding.
    }

    if (packet->stream_index == video.stream_index) {
      int sent;
      {
        perf::background_scope perf_scope(perf::background_id::video_decode);
        sent = avcodec_send_packet(video.codec_ctx, packet);
      }
      if (sent == 0)
        drain_video_frames();
    } else if (audio_stream.codec_ctx && packet->stream_index == audio_stream.stream_index && swr_ctx) {
      if (avcodec_send_packet(audio_stream.codec_ctx, packet) == 0)
        drain_audio_frames();
    }

    av_packet_unref(packet);
  }

  av_frame_free(&frame);
  av_packet_free(&packet);
  if (swr_ctx)
    swr_free(&swr_ctx);
  if (sws_ctx)
    sws_freeContext(sws_ctx);
  if (audio_stream.codec_ctx)
    avcodec_free_context(&audio_stream.codec_ctx);
  avcodec_free_context(&video.codec_ctx);
  close_input(&fmt_ctx);

  (void)decode_error; // No dedicated error surface yet -- see
                      // spec/16_video/DESIGN.md's "`video_manager` & the
                      // AV-sync algorithm" section.
  track->decode_thread_done.store(true, std::memory_order_release);
}

} // namespace

// ── video_manager::impl ───────────────────────────────────────────────────────

struct video_manager::impl {
  std::unordered_map<key_t, std::unique_ptr<video_track>, key_t, key_t> tracks;
  std::vector<void*> orphaned_textures;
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
// holds (one per material channel it fed) onto @p orphaned, for the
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
      return static_cast<double>(*frames) / static_cast<double>(sample_rate);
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
  return view;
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
  AVFormatContext* fmt_ctx = nullptr;
  if (open_input(&fmt_ctx, path) != 0)
    return false;
  if (avformat_find_stream_info(fmt_ctx, nullptr) < 0) {
    close_input(&fmt_ctx);
    return false;
  }
  open_codec_result video = open_best_stream(fmt_ctx, AVMEDIA_TYPE_VIDEO);
  if (video.stream_index < 0) {
    close_input(&fmt_ctx);
    return false;
  }

  const int src_w = video.codec_ctx->width, src_h = video.codec_ctx->height;
  const double fit = src_w > 0 && src_h > 0 ? std::min(double(size) / src_w, double(size) / src_h) : 0.0;
  const int dst_w = std::max(1, int(src_w * fit)), dst_h = std::max(1, int(src_h * fit));
  SwsContext* sws = fit > 0.0 ? sws_getContext(src_w, src_h, video.codec_ctx->pix_fmt, dst_w, dst_h, AV_PIX_FMT_RGBA,
                                    SWS_BILINEAR, nullptr, nullptr, nullptr)
                              : nullptr;
  AVPacket* packet = av_packet_alloc();
  AVFrame* frame = av_frame_alloc();
  bool ok = false;
  auto convert = [&] {
    std::vector<std::uint8_t> scaled(static_cast<std::size_t>(dst_w) * dst_h * 4);
    std::uint8_t* planes[4] = {scaled.data(), nullptr, nullptr, nullptr};
    int strides[4] = {dst_w * 4, 0, 0, 0};
    sws_scale(sws, frame->data, frame->linesize, 0, src_h, planes, strides);
    rgba.assign(static_cast<std::size_t>(size) * size * 4, 0);
    const int ox = (size - dst_w) / 2, oy = (size - dst_h) / 2;
    for (int y = 0; y < dst_h; ++y)
      std::memcpy(&rgba[(static_cast<std::size_t>(oy + y) * size + ox) * 4], &scaled[static_cast<std::size_t>(y) * dst_w * 4],
          static_cast<std::size_t>(dst_w) * 4);
    ok = true;
  };
  if (sws && packet && frame) {
    // A few packets at most: the first picture normally arrives immediately.
    for (int reads = 0; !ok && reads < 200 && av_read_frame(fmt_ctx, packet) >= 0; ++reads) {
      if (packet->stream_index == video.stream_index && avcodec_send_packet(video.codec_ctx, packet) == 0 &&
          avcodec_receive_frame(video.codec_ctx, frame) == 0)
        convert();
      av_packet_unref(packet);
    }
    if (!ok) { // decoders that buffer: flush
      avcodec_send_packet(video.codec_ctx, nullptr);
      if (avcodec_receive_frame(video.codec_ctx, frame) == 0)
        convert();
    }
  }
  if (sws)
    sws_freeContext(sws);
  av_frame_free(&frame);
  av_packet_free(&packet);
  avcodec_free_context(&video.codec_ctx);
  close_input(&fmt_ctx);
  if (!ok)
    rgba.clear();
  return ok;
}

} // namespace bdg::genie
