// MIT License © 2026 Binary Dice Games
/**
 * @file ogv_test_clip.hpp
 * @brief Test helper: encodes a tiny synthetic Ogg Theora (+ Vorbis) clip
 *        with libtheoraenc/libvorbisenc, for the video tests.
 */
#pragma once

#include <ogg/ogg.h>
#include <theora/theoraenc.h>
#include <vorbis/vorbisenc.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

namespace genie_test {

/// @brief What `write_test_ogv()` encodes.
struct ogv_clip_options {
  int width = 32;
  int height = 32;
  int frame_count = 6;
  int fps = 10;
  int audio_channels = 0; ///< 0: no audio stream.
  int sample_rate = 22050;
};

/// Colors of the encoded picture: the top half is red, the bottom half
/// blue, and frame i has a white 4-pixel column at x = 4*i (keeps every
/// frame distinct, so the encoder never emits a dropped frame).
constexpr std::uint8_t kTopRgb[3] = {255, 0, 0};
constexpr std::uint8_t kBottomRgb[3] = {0, 0, 255};

inline void rgb_to_ycbcr(const std::uint8_t rgb[3], std::uint8_t& y, std::uint8_t& cb, std::uint8_t& cr) {
  const double r = rgb[0], g = rgb[1], b = rgb[2];
  y = static_cast<std::uint8_t>(std::lround(16 + (65.738 * r + 129.057 * g + 25.064 * b) / 256));
  cb = static_cast<std::uint8_t>(std::lround(128 + (-37.945 * r - 74.494 * g + 112.439 * b) / 256));
  cr = static_cast<std::uint8_t>(std::lround(128 + (112.439 * r - 94.154 * g - 18.285 * b) / 256));
}

/**
 * @brief Encode a clip described by @p opt into @p path.
 * @return `false` if an encoder could not be set up or the file not written.
 */
inline bool write_test_ogv(const std::filesystem::path& path, const ogv_clip_options& opt = {}) {
  std::vector<unsigned char> file;
  auto write_page = [&](const ogg_page& page) {
    file.insert(file.end(), page.header, page.header + page.header_len);
    file.insert(file.end(), page.body, page.body + page.body_len);
  };
  ogg_page page;
  ogg_packet packet;

  // ── Theora ──
  const int frame_w = (opt.width + 15) & ~15, frame_h = (opt.height + 15) & ~15;
  th_info info;
  th_info_init(&info);
  info.frame_width = static_cast<ogg_uint32_t>(frame_w);
  info.frame_height = static_cast<ogg_uint32_t>(frame_h);
  info.pic_width = static_cast<ogg_uint32_t>(opt.width);
  info.pic_height = static_cast<ogg_uint32_t>(opt.height);
  info.pic_x = 0;
  info.pic_y = 0;
  info.fps_numerator = static_cast<ogg_uint32_t>(opt.fps);
  info.fps_denominator = 1;
  info.colorspace = TH_CS_UNSPECIFIED;
  info.pixel_fmt = TH_PF_420;
  info.quality = 56;
  th_enc_ctx* enc = th_encode_alloc(&info);
  th_info_clear(&info);
  if (!enc)
    return false;
  ogg_stream_state video_stream;
  ogg_stream_init(&video_stream, 1);
  th_comment comment;
  th_comment_init(&comment);
  if (th_encode_flushheader(enc, &comment, &packet) <= 0)
    return false;
  ogg_stream_packetin(&video_stream, &packet);
  while (ogg_stream_flush(&video_stream, &page))
    write_page(page); // The BOS page carries the first header alone.

  // ── Vorbis ──
  const bool audio = opt.audio_channels > 0;
  vorbis_info vinfo;
  vorbis_comment vcomment;
  vorbis_dsp_state vdsp;
  vorbis_block vblock;
  ogg_stream_state audio_stream;
  if (audio) {
    vorbis_info_init(&vinfo);
    if (vorbis_encode_init_vbr(&vinfo, opt.audio_channels, opt.sample_rate, 0.2f) != 0)
      return false;
    vorbis_comment_init(&vcomment);
    vorbis_analysis_init(&vdsp, &vinfo);
    vorbis_block_init(&vdsp, &vblock);
    ogg_stream_init(&audio_stream, 2);
    ogg_packet id, comm, code;
    vorbis_analysis_headerout(&vdsp, &vcomment, &id, &comm, &code);
    ogg_stream_packetin(&audio_stream, &id);
    while (ogg_stream_flush(&audio_stream, &page))
      write_page(page);
    ogg_stream_packetin(&audio_stream, &comm);
    ogg_stream_packetin(&audio_stream, &code);
  }

  // Remaining headers, then every header page out before any data.
  while (th_encode_flushheader(enc, &comment, &packet) > 0)
    ogg_stream_packetin(&video_stream, &packet);
  while (ogg_stream_flush(&video_stream, &page))
    write_page(page);
  if (audio)
    while (ogg_stream_flush(&audio_stream, &page))
      write_page(page);

  // ── Data ──
  std::vector<std::uint8_t> y_plane(static_cast<std::size_t>(frame_w) * frame_h);
  std::vector<std::uint8_t> cb_plane(static_cast<std::size_t>(frame_w / 2) * (frame_h / 2));
  std::vector<std::uint8_t> cr_plane(cb_plane.size());
  std::uint8_t top_y, top_cb, top_cr, bottom_y, bottom_cb, bottom_cr, white_y, white_cb, white_cr;
  const std::uint8_t white[3] = {255, 255, 255};
  rgb_to_ycbcr(kTopRgb, top_y, top_cb, top_cr);
  rgb_to_ycbcr(kBottomRgb, bottom_y, bottom_cb, bottom_cr);
  rgb_to_ycbcr(white, white_y, white_cb, white_cr);

  long samples_written = 0;
  for (int i = 0; i < opt.frame_count; ++i) {
    const bool last = i == opt.frame_count - 1;
    const int stripe_x = (4 * i) % opt.width;
    for (int y = 0; y < frame_h; ++y)
      for (int x = 0; x < frame_w; ++x) {
        const bool stripe = x >= stripe_x && x < stripe_x + 4;
        y_plane[static_cast<std::size_t>(y) * frame_w + x] = stripe ? white_y : (y < opt.height / 2 ? top_y : bottom_y);
      }
    for (int y = 0; y < frame_h / 2; ++y)
      for (int x = 0; x < frame_w / 2; ++x) {
        const bool stripe = 2 * x >= stripe_x && 2 * x < stripe_x + 4;
        const bool top = 2 * y < opt.height / 2;
        const std::size_t at = static_cast<std::size_t>(y) * (frame_w / 2) + x;
        cb_plane[at] = stripe ? white_cb : (top ? top_cb : bottom_cb);
        cr_plane[at] = stripe ? white_cr : (top ? top_cr : bottom_cr);
      }
    th_ycbcr_buffer buffer;
    buffer[0] = {frame_w, frame_h, frame_w, y_plane.data()};
    buffer[1] = {frame_w / 2, frame_h / 2, frame_w / 2, cb_plane.data()};
    buffer[2] = {frame_w / 2, frame_h / 2, frame_w / 2, cr_plane.data()};
    if (th_encode_ycbcr_in(enc, buffer) != 0)
      return false;
    while (th_encode_packetout(enc, last ? 1 : 0, &packet) > 0)
      ogg_stream_packetin(&video_stream, &packet);

    if (audio) {
      // A 440 Hz tone up to the end of this frame.
      const long target = static_cast<long>(static_cast<long long>(i + 1) * opt.sample_rate / opt.fps);
      const int n = static_cast<int>(target - samples_written);
      float** channels = vorbis_analysis_buffer(&vdsp, n);
      for (int s = 0; s < n; ++s)
        for (int c = 0; c < opt.audio_channels; ++c)
          channels[c][s] = 0.25f * std::sin(6.2831853f * 440.0f * (samples_written + s) / opt.sample_rate);
      vorbis_analysis_wrote(&vdsp, n);
      samples_written = target;
      if (last)
        vorbis_analysis_wrote(&vdsp, 0);
      while (vorbis_analysis_blockout(&vdsp, &vblock) == 1) {
        vorbis_analysis(&vblock, nullptr);
        vorbis_bitrate_addblock(&vblock);
        while (vorbis_bitrate_flushpacket(&vdsp, &packet))
          ogg_stream_packetin(&audio_stream, &packet);
      }
      while (ogg_stream_flush(&audio_stream, &page))
        write_page(page);
    }
    while (ogg_stream_flush(&video_stream, &page))
      write_page(page);
  }

  th_encode_free(enc);
  th_comment_clear(&comment);
  ogg_stream_clear(&video_stream);
  if (audio) {
    ogg_stream_clear(&audio_stream);
    vorbis_block_clear(&vblock);
    vorbis_dsp_clear(&vdsp);
    vorbis_comment_clear(&vcomment);
    vorbis_info_clear(&vinfo);
  }

  std::ofstream out(path, std::ios::binary);
  out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
  return static_cast<bool>(out);
}

} // namespace genie_test
