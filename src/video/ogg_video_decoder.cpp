// MIT License © 2026 Binary Dice Games
/// @file ogg_video_decoder.cpp
/// @brief Ogg demuxing plus Theora/Vorbis decoding for video_manager.
//
// The only translation unit that includes the Xiph codec headers. The demux
// follows libtheora's examples/player_example.c: identify the streams from
// their beginning-of-stream pages, read the three header packets of each,
// then pull data packets in file order, reading another page whenever both
// streams have run dry.

#include "src/video/ogg_video_decoder.hpp"

#include "src/packaging/vfs.hpp"

#include <ogg/ogg.h>
#include <theora/theoradec.h>
#include <vorbis/codec.h>

#include <algorithm>
#include <cstring>

namespace bdg::genie {

namespace {

constexpr int kReadChunkBytes = 16 * 1024;
constexpr int kHeaderPackets = 3; // Both Theora and Vorbis have exactly three.

std::uint8_t clamp_byte(int v) {
  return static_cast<std::uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

} // namespace

// ── Y'CbCr -> RGBA ───────────────────────────────────────────────────────────

void ycbcr_to_rgba(const std::uint8_t* const planes[3], const int strides[3], int x_dec, int y_dec, int pic_x,
    int pic_y, int width, int height, std::vector<std::uint8_t>& rgba) {
  rgba.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
  std::uint8_t* out = rgba.data();
  for (int y = 0; y < height; ++y) {
    const int fy = pic_y + y;
    const std::uint8_t* y_row = planes[0] + static_cast<std::ptrdiff_t>(fy) * strides[0];
    const std::uint8_t* cb_row = planes[1] + static_cast<std::ptrdiff_t>(fy >> y_dec) * strides[1];
    const std::uint8_t* cr_row = planes[2] + static_cast<std::ptrdiff_t>(fy >> y_dec) * strides[2];
    for (int x = 0; x < width; ++x) {
      const int fx = pic_x + x;
      // BT.601, limited range, 8.8 fixed point.
      const int c = 298 * (y_row[fx] - 16);
      const int d = cb_row[fx >> x_dec] - 128;
      const int e = cr_row[fx >> x_dec] - 128;
      out[0] = clamp_byte((c + 409 * e + 128) >> 8);
      out[1] = clamp_byte((c - 100 * d - 208 * e + 128) >> 8);
      out[2] = clamp_byte((c + 516 * d + 128) >> 8);
      out[3] = 255;
      out += 4;
    }
  }
}

// ── impl ─────────────────────────────────────────────────────────────────────

struct ogg_video_decoder::impl {
  file_reader_ptr reader;
  ogg_sync_state sync{};
  ogg_page page{};

  bool video_active = false;
  ogg_stream_state video_stream{};
  th_info theora_info{};
  th_comment theora_comment{};
  th_setup_info* theora_setup = nullptr;
  th_dec_ctx* theora_dec = nullptr;

  bool audio_active = false;
  ogg_stream_state audio_stream{};
  vorbis_info vorbis_inf{};
  vorbis_comment vorbis_comm{};
  bool vorbis_ready = false; // vorbis_dsp_state/vorbis_block initialized.
  vorbis_dsp_state vorbis_dsp{};
  vorbis_block vorbis_blk{};

  // After rewind(), the header packets come round again and are skipped.
  int video_headers_to_skip = 0;
  int audio_headers_to_skip = 0;

  // Left by seek(): the picture the decoder holds is the next frame, and
  // `held_audio` the start of the next audio block.
  bool frame_held = false;
  double held_pts = 0.0;
  std::vector<float> held_audio;

  impl() {
    ogg_sync_init(&sync);
    th_info_init(&theora_info);
    th_comment_init(&theora_comment);
    vorbis_info_init(&vorbis_inf);
    vorbis_comment_init(&vorbis_comm);
  }

  ~impl() {
    if (theora_dec)
      th_decode_free(theora_dec);
    if (theora_setup)
      th_setup_free(theora_setup);
    th_comment_clear(&theora_comment);
    th_info_clear(&theora_info);
    if (video_active)
      ogg_stream_clear(&video_stream);
    if (vorbis_ready) {
      vorbis_block_clear(&vorbis_blk);
      vorbis_dsp_clear(&vorbis_dsp);
    }
    if (audio_active)
      ogg_stream_clear(&audio_stream);
    vorbis_comment_clear(&vorbis_comm);
    vorbis_info_clear(&vorbis_inf);
    ogg_sync_clear(&sync);
  }

  /// Feed the next chunk of the file to the page parser; false at EOF.
  bool fill() {
    char* buffer = ogg_sync_buffer(&sync, kReadChunkBytes);
    if (!buffer)
      return false;
    const std::size_t n = reader->read(buffer, kReadChunkBytes);
    ogg_sync_wrote(&sync, static_cast<long>(n));
    return n > 0;
  }

  /// Hand the current page to whichever stream owns it (pagein ignores a
  /// page whose serial number does not match).
  void queue_page() {
    if (video_active)
      ogg_stream_pagein(&video_stream, &page);
    if (audio_active)
      ogg_stream_pagein(&audio_stream, &page);
  }

  void drop_audio() {
    if (audio_active)
      ogg_stream_clear(&audio_stream);
    audio_active = false;
  }

  bool parse_headers() {
    int video_headers = 0;
    int audio_headers = 0;
    ogg_packet packet;

    // Beginning-of-stream pages come first; each opens one logical stream.
    for (bool bos_done = false; !bos_done;) {
      const int r = ogg_sync_pageout(&sync, &page);
      if (r == 0) {
        if (!fill())
          break;
        continue;
      }
      if (r < 0)
        continue; // Skipped garbage before a page.
      if (!ogg_page_bos(&page)) {
        queue_page();
        bos_done = true;
        break;
      }
      ogg_stream_state test;
      ogg_stream_init(&test, ogg_page_serialno(&page));
      ogg_stream_pagein(&test, &page);
      if (ogg_stream_packetpeek(&test, &packet) != 1) {
        ogg_stream_clear(&test);
        continue;
      }
      if (!video_active && th_decode_headerin(&theora_info, &theora_comment, &theora_setup, &packet) > 0) {
        std::memcpy(&video_stream, &test, sizeof(test));
        video_active = true;
        video_headers = 1;
        ogg_stream_packetout(&video_stream, nullptr);
      } else if (!audio_active && vorbis_synthesis_headerin(&vorbis_inf, &vorbis_comm, &packet) == 0) {
        std::memcpy(&audio_stream, &test, sizeof(test));
        audio_active = true;
        audio_headers = 1;
        ogg_stream_packetout(&audio_stream, nullptr);
      } else {
        ogg_stream_clear(&test);
      }
    }
    if (!video_active)
      return false;

    // The remaining header packets precede every data packet.
    while (video_headers < kHeaderPackets || (audio_active && audio_headers < kHeaderPackets)) {
      while (video_headers < kHeaderPackets) {
        const int r = ogg_stream_packetout(&video_stream, &packet);
        if (r == 0)
          break;
        if (r < 0 || th_decode_headerin(&theora_info, &theora_comment, &theora_setup, &packet) <= 0)
          return false;
        ++video_headers;
      }
      while (audio_active && audio_headers < kHeaderPackets) {
        const int r = ogg_stream_packetout(&audio_stream, &packet);
        if (r == 0)
          break;
        if (r < 0 || vorbis_synthesis_headerin(&vorbis_inf, &vorbis_comm, &packet) != 0) {
          drop_audio(); // Broken audio: play the video silently.
          break;
        }
        ++audio_headers;
      }
      if (video_headers >= kHeaderPackets && (!audio_active || audio_headers >= kHeaderPackets))
        break;
      const int r = ogg_sync_pageout(&sync, &page);
      if (r > 0)
        queue_page();
      else if (r == 0 && !fill())
        return false; // EOF inside the headers.
    }

    theora_dec = th_decode_alloc(&theora_info, theora_setup);
    if (!theora_dec)
      return false;
    if (audio_active) {
      if (vorbis_synthesis_init(&vorbis_dsp, &vorbis_inf) == 0 && vorbis_block_init(&vorbis_dsp, &vorbis_blk) == 0)
        vorbis_ready = true;
      else
        drop_audio();
    }
    return true;
  }

  /// Read one more page into the streams; false at the end of the file.
  bool next_page() {
    for (;;) {
      const int r = ogg_sync_pageout(&sync, &page);
      if (r > 0) {
        queue_page();
        return true;
      }
      if (r == 0 && !fill())
        return false;
    }
  }

  /// The next audio block from the packets already buffered, if any.
  bool buffered_audio(std::vector<float>& pcm) {
    if (!vorbis_ready)
      return false;
    if (!held_audio.empty()) {
      pcm = std::move(held_audio);
      held_audio.clear();
      return true;
    }
    ogg_packet packet;
    for (;;) {
      float** planes = nullptr;
      const int samples = vorbis_synthesis_pcmout(&vorbis_dsp, &planes);
      if (samples > 0) {
        const int channels = vorbis_inf.channels;
        pcm.resize(static_cast<std::size_t>(samples) * static_cast<std::size_t>(channels));
        for (int s = 0; s < samples; ++s)
          for (int c = 0; c < channels; ++c)
            pcm[static_cast<std::size_t>(s) * channels + c] = planes[c][s];
        vorbis_synthesis_read(&vorbis_dsp, samples);
        return true;
      }
      const int r = ogg_stream_packetout(&audio_stream, &packet);
      if (r == 0)
        return false;
      if (r < 0)
        continue; // A gap in the audio: skip it.
      if (audio_headers_to_skip > 0)
        --audio_headers_to_skip;
      else if (vorbis_synthesis(&vorbis_blk, &packet) == 0)
        vorbis_synthesis_blockin(&vorbis_dsp, &vorbis_blk);
    }
  }

  /// The next video frame from the packets already buffered, if any.
  bool buffered_video(video_frame& frame) {
    if (frame_held) {
      frame_held = false;
      convert_frame(frame);
      frame.pts_seconds = held_pts;
      return true;
    }
    ogg_packet packet;
    for (;;) {
      const int r = ogg_stream_packetout(&video_stream, &packet);
      if (r == 0)
        return false;
      if (r < 0)
        continue;
      if (video_headers_to_skip > 0) {
        --video_headers_to_skip;
        continue;
      }
      ogg_int64_t granule = -1;
      // TH_DUPFRAME (an unchanged frame) and decode errors produce nothing:
      // the previous frame stays on screen.
      if (th_decode_packetin(theora_dec, &packet, &granule) != 0)
        continue;
      convert_frame(frame);
      const ogg_int64_t index = th_granule_frame(theora_dec, granule);
      frame.pts_seconds = index >= 0 ? static_cast<double>(index) * frame_duration() : 0.0;
      return true;
    }
  }

  /// The next video data packet, reading pages as needed; false at the end.
  bool next_video_packet(ogg_packet& packet) {
    for (;;) {
      const int r = ogg_stream_packetout(&video_stream, &packet);
      if (r == 0) {
        if (!next_page())
          return false;
      } else if (r > 0) {
        if (video_headers_to_skip == 0)
          return true;
        --video_headers_to_skip;
      }
    }
  }

  double frame_duration() const {
    if (theora_info.fps_numerator == 0 || theora_info.fps_denominator == 0)
      return 1.0 / 30.0;
    return static_cast<double>(theora_info.fps_denominator) / static_cast<double>(theora_info.fps_numerator);
  }

  void convert_frame(video_frame& frame) {
    th_ycbcr_buffer buffer;
    th_decode_ycbcr_out(theora_dec, buffer);
    const std::uint8_t* planes[3] = {buffer[0].data, buffer[1].data, buffer[2].data};
    const int strides[3] = {buffer[0].stride, buffer[1].stride, buffer[2].stride};
    // TH_PF_420 = 0, TH_PF_422 = 2, TH_PF_444 = 3.
    const int x_dec = theora_info.pixel_fmt == TH_PF_444 ? 0 : 1;
    const int y_dec = theora_info.pixel_fmt == TH_PF_420 ? 1 : 0;
    frame.width = static_cast<int>(theora_info.pic_width);
    frame.height = static_cast<int>(theora_info.pic_height);
    ycbcr_to_rgba(planes, strides, x_dec, y_dec, static_cast<int>(theora_info.pic_x),
        static_cast<int>(theora_info.pic_y), frame.width, frame.height, frame.rgba);
  }
};

// ── ogg_video_decoder ────────────────────────────────────────────────────────

ogg_video_decoder::ogg_video_decoder() : impl_(std::make_unique<impl>()) {}

ogg_video_decoder::~ogg_video_decoder() = default;

bool ogg_video_decoder::open(const std::filesystem::path& path) {
  impl_ = std::make_unique<impl>();
  impl_->reader = vfs::open(path);
  if (!impl_->reader || !impl_->parse_headers()) {
    impl_ = std::make_unique<impl>();
    return false;
  }
  return true;
}

int ogg_video_decoder::width() const {
  return impl_->theora_dec ? static_cast<int>(impl_->theora_info.pic_width) : 0;
}

int ogg_video_decoder::height() const {
  return impl_->theora_dec ? static_cast<int>(impl_->theora_info.pic_height) : 0;
}

double ogg_video_decoder::frame_duration() const {
  return impl_->frame_duration();
}

bool ogg_video_decoder::has_audio() const {
  return impl_->vorbis_ready;
}

std::uint32_t ogg_video_decoder::audio_channels() const {
  return impl_->vorbis_ready ? static_cast<std::uint32_t>(impl_->vorbis_inf.channels) : 0;
}

std::uint32_t ogg_video_decoder::audio_sample_rate() const {
  return impl_->vorbis_ready ? static_cast<std::uint32_t>(impl_->vorbis_inf.rate) : 0;
}

ogg_video_decoder::result ogg_video_decoder::read(video_frame& frame, std::vector<float>& pcm) {
  impl& d = *impl_;
  if (!d.theora_dec)
    return result::error;
  for (;;) {
    if (d.buffered_audio(pcm))
      return result::audio;
    if (d.buffered_video(frame))
      return result::video;
    if (!d.next_page())
      return result::end_of_stream;
  }
}

ogg_video_decoder::result ogg_video_decoder::read_audio(std::vector<float>& pcm) {
  impl& d = *impl_;
  if (!d.theora_dec)
    return result::error;
  for (;;) {
    if (d.buffered_audio(pcm))
      return result::audio;
    if (!d.vorbis_ready || !d.next_page())
      return result::end_of_stream;
  }
}

ogg_video_decoder::result ogg_video_decoder::read_video(video_frame& frame) {
  impl& d = *impl_;
  if (!d.theora_dec)
    return result::error;
  for (;;) {
    if (d.buffered_video(frame))
      return result::video;
    if (!d.next_page())
      return result::end_of_stream;
  }
}

void ogg_video_decoder::discard_audio() {
  impl& d = *impl_;
  ogg_packet packet;
  d.held_audio.clear();
  if (d.audio_active)
    while (ogg_stream_packetout(&d.audio_stream, &packet) != 0) {
      if (d.audio_headers_to_skip > 0)
        --d.audio_headers_to_skip;
    }
}

bool ogg_video_decoder::rewind() {
  impl& d = *impl_;
  if (!d.theora_dec || !d.reader->seek(0))
    return false;
  d.frame_held = false;
  d.held_audio.clear();
  ogg_sync_reset(&d.sync);
  ogg_stream_reset(&d.video_stream);
  d.video_headers_to_skip = kHeaderPackets;
  th_decode_free(d.theora_dec);
  d.theora_dec = th_decode_alloc(&d.theora_info, d.theora_setup);
  if (d.vorbis_ready) {
    ogg_stream_reset(&d.audio_stream);
    d.audio_headers_to_skip = kHeaderPackets;
    vorbis_synthesis_restart(&d.vorbis_dsp);
  }
  return d.theora_dec != nullptr;
}

bool ogg_video_decoder::seek(double seconds, const std::atomic<bool>* cancel) {
  if (!rewind())
    return false;
  impl& d = *impl_;
  const auto cancelled = [cancel] { return cancel && cancel->load(std::memory_order_relaxed); };
  seconds = std::max(seconds, 0.0);
  const auto target = static_cast<std::int64_t>(seconds / d.frame_duration() + 1e-6);

  // Audio before the target is decoded and thrown away as it is met, so it
  // does not pile up while the video packets are walked.
  const std::size_t channels = audio_channels();
  const auto audio_target = static_cast<std::int64_t>(seconds * audio_sample_rate());
  std::int64_t audio_at = 0;
  std::vector<float> pcm;
  const auto skip_audio = [&] {
    while (audio_at < audio_target && d.buffered_audio(pcm)) {
      const auto n = static_cast<std::int64_t>(pcm.size() / channels);
      if (audio_at + n > audio_target)
        d.held_audio.assign(pcm.begin() + static_cast<std::ptrdiff_t>((audio_target - audio_at) * channels), pcm.end());
      audio_at += n;
    }
  };

  // The packets from the last keyframe on: what the target is built from.
  std::vector<std::vector<unsigned char>> group;
  std::int64_t group_start = 0;
  std::int64_t index = 0;
  ogg_packet packet;
  for (; index <= target && d.next_video_packet(packet); ++index) {
    if (cancelled())
      return false;
    if (th_packet_iskeyframe(&packet) == 1) {
      group.clear();
      group_start = index;
    }
    group.emplace_back(packet.packet, packet.packet + packet.bytes);
    skip_audio();
  }
  while (d.vorbis_ready && audio_at < audio_target && !cancelled() && d.next_page())
    skip_audio();

  if (!group.empty()) {
    // Tell the decoder which frame comes next, so later timestamps are right.
    // Streams of 3.2.1 and later count frames from 1 in the granule position.
    const ogg_int64_t bias = -th_granule_frame(d.theora_dec, 0);
    ogg_int64_t granule = (group_start + bias) << d.theora_info.keyframe_granule_shift;
    th_decode_ctl(d.theora_dec, TH_DECCTL_SET_GRANPOS, &granule, sizeof(granule));
    for (auto& bytes : group) {
      if (cancelled())
        return false;
      ogg_packet copy{};
      copy.packet = bytes.data();
      copy.bytes = static_cast<long>(bytes.size());
      copy.granulepos = -1;
      th_decode_packetin(d.theora_dec, &copy, nullptr);
    }
    d.frame_held = true;
    d.held_pts = static_cast<double>(index - 1) * d.frame_duration();
  }
  return !cancelled();
}

double ogg_video_decoder::scan_duration(const std::atomic<bool>* cancel) {
  impl& d = *impl_;
  if (!d.theora_dec)
    return 0.0;
  std::int64_t frames = 0;
  ogg_packet packet;
  while (d.next_video_packet(packet)) {
    if (cancel && cancel->load(std::memory_order_relaxed))
      return 0.0;
    ++frames;
    discard_audio();
  }
  return static_cast<double>(frames) * d.frame_duration();
}

} // namespace bdg::genie
