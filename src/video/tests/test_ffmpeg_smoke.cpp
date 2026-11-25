// MIT License © 2026 Binary Dice Games
// Smoke test for the vendored FFmpeg dependency itself
// (spec/16_video/DESIGN.md) -- not genie::video_manager, which doesn't exist
// yet at this step. Proves this environment's FFmpeg build can encode+mux a
// tiny synthetic clip and then demux+decode it back, mirroring
// src/audio/tests/test_miniaudio_smoke.cpp's "exercise the raw library
// directly" role.
#include <gtest/gtest.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
}

#include <cstdint>
#include <filesystem>
#include <string>

namespace {

// Encodes @p frame_count solid-but-changing-per-frame frames into an MP4
// file at @p path via the always-available "mjpeg" encoder -- content
// doesn't matter beyond "not identical across frames" and "a known, finite
// length", the same minimal-fixture philosophy test_miniaudio_smoke.cpp's
// make_sine_wav() uses. MJPEG (intra-only, every frame independently
// decodable) is deliberately chosen over an inter-frame codec like mpeg4:
// an earlier version of this fixture used mpeg4 and hit a real,
// reproducible one-frame-short decode on every run in this environment
// (confirmed with the standalone `ffmpeg`/`ffprobe` CLIs against the exact
// same installed libavcodec, so not a bug in this file's own decode loop)
// -- MJPEG's lack of any inter-frame prediction/reordering sidesteps
// whatever that was entirely.
bool make_test_clip(const std::filesystem::path& path, int width, int height, int frame_count, int fps) {
  AVFormatContext* fmt_ctx = nullptr;
  if (avformat_alloc_output_context2(&fmt_ctx, nullptr, nullptr, path.string().c_str()) < 0 || !fmt_ctx)
    return false;

  const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_MJPEG);
  if (!codec) {
    avformat_free_context(fmt_ctx);
    return false;
  }

  AVStream* stream = avformat_new_stream(fmt_ctx, nullptr);
  AVCodecContext* enc_ctx = avcodec_alloc_context3(codec);
  if (!stream || !enc_ctx) {
    avformat_free_context(fmt_ctx);
    return false;
  }

  enc_ctx->width = width;
  enc_ctx->height = height;
  enc_ctx->time_base = AVRational{1, fps};
  enc_ctx->framerate = AVRational{fps, 1};
  enc_ctx->pix_fmt = AV_PIX_FMT_YUVJ420P;
  if (fmt_ctx->oformat->flags & AVFMT_GLOBALHEADER)
    enc_ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

  if (avcodec_open2(enc_ctx, codec, nullptr) < 0) {
    avcodec_free_context(&enc_ctx);
    avformat_free_context(fmt_ctx);
    return false;
  }
  avcodec_parameters_from_context(stream->codecpar, enc_ctx);
  stream->time_base = enc_ctx->time_base;

  if (avio_open(&fmt_ctx->pb, path.string().c_str(), AVIO_FLAG_WRITE) < 0) {
    avcodec_free_context(&enc_ctx);
    avformat_free_context(fmt_ctx);
    return false;
  }
  if (avformat_write_header(fmt_ctx, nullptr) < 0) {
    avio_closep(&fmt_ctx->pb);
    avcodec_free_context(&enc_ctx);
    avformat_free_context(fmt_ctx);
    return false;
  }

  AVFrame* frame = av_frame_alloc();
  frame->format = enc_ctx->pix_fmt;
  frame->width = width;
  frame->height = height;
  av_frame_get_buffer(frame, 32);

  AVPacket* pkt = av_packet_alloc();
  auto encode_and_write = [&](AVFrame* f) {
    avcodec_send_frame(enc_ctx, f);
    while (avcodec_receive_packet(enc_ctx, pkt) == 0) {
      av_packet_rescale_ts(pkt, enc_ctx->time_base, stream->time_base);
      pkt->stream_index = stream->index;
      // av_write_frame(), not av_interleaved_write_frame(): with only one
      // stream there's nothing to interleave, and the interleaving queue
      // was observed to hold the final packet back indefinitely with an
      // inter-frame codec (av_write_trailer() never flushed it, silently
      // truncating the muxed file by exactly one frame).
      av_write_frame(fmt_ctx, pkt);
      av_packet_unref(pkt);
    }
  };

  for (int i = 0; i < frame_count; ++i) {
    av_frame_make_writable(frame);
    for (int y = 0; y < height; ++y)
      for (int x = 0; x < width; ++x)
        frame->data[0][y * frame->linesize[0] + x] = static_cast<std::uint8_t>((x + y + i * 5) % 256);
    for (int y = 0; y < height / 2; ++y) {
      for (int x = 0; x < width / 2; ++x) {
        frame->data[1][y * frame->linesize[1] + x] = static_cast<std::uint8_t>(128);
        frame->data[2][y * frame->linesize[2] + x] = static_cast<std::uint8_t>(128);
      }
    }
    frame->pts = i;
    encode_and_write(frame);
  }
  encode_and_write(nullptr); // flush

  av_write_trailer(fmt_ctx);

  av_packet_free(&pkt);
  av_frame_free(&frame);
  avcodec_free_context(&enc_ctx);
  avio_closep(&fmt_ctx->pb);
  avformat_free_context(fmt_ctx);
  return true;
}

} // namespace

TEST(FfmpegSmokeTest, EncodesAndDecodesATinySyntheticClip) {
  constexpr int kWidth = 64;
  constexpr int kHeight = 48;
  constexpr int kFrameCount = 10;
  constexpr int kFps = 10;

  // .avi, not .mp4: FFmpeg's MP4 muxer was observed truncating the very
  // last video sample's declared size by a few bytes for a single-stream,
  // very-short (few-KB) MJPEG clip like this one -- every frame's raw JPEG
  // bytes (SOI...EOI) are genuinely, fully present and correct on disk
  // either way (confirmed by scanning the raw file), so this is an MP4-
  // muxer/demuxer sample-table quirk specific to tiny synthetic clips, not
  // a bug in this file's own encode/decode loops. AVI's simpler, linear
  // sample layout doesn't have the same issue.
  auto path = std::filesystem::temp_directory_path() / "genie_ffmpeg_smoke.avi";
  ASSERT_TRUE(make_test_clip(path, kWidth, kHeight, kFrameCount, kFps));

  AVFormatContext* fmt_ctx = nullptr;
  ASSERT_EQ(avformat_open_input(&fmt_ctx, path.string().c_str(), nullptr, nullptr), 0);
  ASSERT_GE(avformat_find_stream_info(fmt_ctx, nullptr), 0);

  const AVCodec* codec = nullptr;
  int stream_index = av_find_best_stream(fmt_ctx, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
  ASSERT_GE(stream_index, 0);
  ASSERT_NE(codec, nullptr);

  AVCodecContext* dec_ctx = avcodec_alloc_context3(codec);
  ASSERT_EQ(avcodec_parameters_to_context(dec_ctx, fmt_ctx->streams[stream_index]->codecpar), 0);
  ASSERT_EQ(avcodec_open2(dec_ctx, codec, nullptr), 0);
  EXPECT_EQ(dec_ctx->width, kWidth);
  EXPECT_EQ(dec_ctx->height, kHeight);

  AVPacket* pkt = av_packet_alloc();
  AVFrame* frame = av_frame_alloc();
  int decoded_frame_count = 0;
  auto drain_frames = [&]() {
    while (avcodec_receive_frame(dec_ctx, frame) == 0) {
      ++decoded_frame_count;
      av_frame_unref(frame);
    }
  };
  while (av_read_frame(fmt_ctx, pkt) >= 0) {
    if (pkt->stream_index == stream_index && avcodec_send_packet(dec_ctx, pkt) == 0)
      drain_frames();
    av_packet_unref(pkt);
  }
  // The decoder reorders/buffers frames internally -- the tail frame(s)
  // only surface once a null-packet flush is sent, never from the packet
  // that logically produced them (the same real bug this test caught in
  // video_manager.cpp's own decode loop, spec/16_video/DESIGN.md's
  // "`video_manager` & the AV-sync algorithm" section).
  avcodec_send_packet(dec_ctx, nullptr);
  drain_frames();

  EXPECT_EQ(decoded_frame_count, kFrameCount);

  av_frame_free(&frame);
  av_packet_free(&pkt);
  avcodec_free_context(&dec_ctx);
  avformat_close_input(&fmt_ctx);

  std::error_code ec;
  std::filesystem::remove(path, ec);
}
