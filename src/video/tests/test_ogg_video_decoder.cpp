// MIT License © 2026 Binary Dice Games
// Tests for genie::ogg_video_decoder (spec/16_video/DESIGN.md): decodes
// clips encoded on the fly by ogv_test_clip.hpp.
#include <gtest/gtest.h>

#include "src/video/ogg_video_decoder.hpp"
#include "src/video/tests/ogv_test_clip.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace genie = bdg::genie;

namespace {

using decoder = genie::ogg_video_decoder;

std::filesystem::path temp_clip(const std::string& name, const genie_test::ogv_clip_options& opt = {}) {
  auto path = std::filesystem::temp_directory_path() / name;
  EXPECT_TRUE(genie_test::write_test_ogv(path, opt));
  return path;
}

// Reads every packet; returns the video frames and the total audio samples.
std::vector<decoder::video_frame> read_all(decoder& dec, std::size_t* audio_values = nullptr) {
  std::vector<decoder::video_frame> frames;
  decoder::video_frame frame;
  std::vector<float> pcm;
  for (;;) {
    const auto r = dec.read(frame, pcm);
    if (r == decoder::result::video)
      frames.push_back(frame);
    else if (r == decoder::result::audio && audio_values)
      *audio_values += pcm.size();
    else if (r != decoder::result::audio)
      break;
  }
  return frames;
}

void expect_color_near(const decoder::video_frame& f, int x, int y, const std::uint8_t rgb[3]) {
  const std::uint8_t* p = &f.rgba[(static_cast<std::size_t>(y) * f.width + x) * 4];
  for (int c = 0; c < 3; ++c)
    EXPECT_NEAR(p[c], rgb[c], 40) << "channel " << c << " at (" << x << ", " << y << ")";
  EXPECT_EQ(p[3], 255);
}

} // namespace

// ── ycbcr_to_rgba ────────────────────────────────────────────────────────────

TEST(YCbCrToRgbaTest, ConvertsBt601LimitedRangeExtremes) {
  // 2x2 picture, 4:2:0: one chroma sample for all four pixels.
  const std::uint8_t y_plane[4] = {235, 16, 235, 16};
  const std::uint8_t cb_plane[1] = {128};
  const std::uint8_t cr_plane[1] = {128};
  const std::uint8_t* planes[3] = {y_plane, cb_plane, cr_plane};
  const int strides[3] = {2, 1, 1};
  std::vector<std::uint8_t> rgba;
  genie::ycbcr_to_rgba(planes, strides, 1, 1, 0, 0, 2, 2, rgba);
  ASSERT_EQ(rgba.size(), 16u);
  EXPECT_EQ(rgba[0], 255); // white
  EXPECT_EQ(rgba[1], 255);
  EXPECT_EQ(rgba[2], 255);
  EXPECT_EQ(rgba[4], 0); // black
  EXPECT_EQ(rgba[5], 0);
  EXPECT_EQ(rgba[6], 0);
  EXPECT_EQ(rgba[7], 255);
}

TEST(YCbCrToRgbaTest, CropsToThePictureRectangle) {
  // 4x2 luma plane; the 2x1 picture starts at (2, 1).
  const std::uint8_t y_plane[8] = {16, 16, 16, 16, 16, 16, 235, 235};
  const std::uint8_t chroma[2] = {128, 128};
  const std::uint8_t* planes[3] = {y_plane, chroma, chroma};
  const int strides[3] = {4, 2, 2};
  std::vector<std::uint8_t> rgba;
  genie::ycbcr_to_rgba(planes, strides, 1, 1, 2, 1, 2, 1, rgba);
  ASSERT_EQ(rgba.size(), 8u);
  EXPECT_EQ(rgba[0], 255);
  EXPECT_EQ(rgba[4], 255);
}

// ── ogg_video_decoder ────────────────────────────────────────────────────────

TEST(OggVideoDecoderTest, MeasuresAndSeeksAcrossKeyframes) {
  genie_test::ogv_clip_options opt;
  opt.frame_count = 150; // a keyframe at least every 64
  opt.audio_channels = 1;
  const auto path = temp_clip("genie_decoder_seek.ogv", opt);
  decoder dec;
  ASSERT_TRUE(dec.open(path));
  EXPECT_NEAR(dec.scan_duration(), 15.0, 1e-9);

  ASSERT_TRUE(dec.open(path));
  std::vector<decoder::video_frame> all = read_all(dec);
  ASSERT_EQ(all.size(), 150u);

  ASSERT_TRUE(dec.open(path));
  decoder::video_frame frame;
  std::vector<float> pcm;
  for (const int target : {100, 3, 149}) { // forwards, back, the last one
    ASSERT_TRUE(dec.seek(0.1 * target + 0.05));
    ASSERT_EQ(dec.read_video(frame), decoder::result::video) << target;
    EXPECT_NEAR(frame.pts_seconds, 0.1 * target, 1e-9);
    EXPECT_EQ(frame.rgba, all[static_cast<std::size_t>(target)].rgba) << target;
  }
  ASSERT_TRUE(dec.seek(5.0));
  ASSERT_EQ(dec.read_video(frame), decoder::result::video);
  ASSERT_EQ(dec.read_video(frame), decoder::result::video);
  EXPECT_NEAR(frame.pts_seconds, 5.1, 1e-9) << "timestamps go on from there";
  std::size_t samples = 0;
  while (dec.read_audio(pcm) == decoder::result::audio)
    samples += pcm.size();
  EXPECT_NEAR(static_cast<double>(samples) / opt.sample_rate, 10.0, 0.2) << "audio starts there too";

  ASSERT_TRUE(dec.seek(99.0));
  ASSERT_EQ(dec.read_video(frame), decoder::result::video);
  EXPECT_NEAR(frame.pts_seconds, 14.9, 1e-9) << "past the end: the last frame";
  dec.open({}); // Release the file: Windows cannot remove an open one.
  std::filesystem::remove(path);
}

TEST(OggVideoDecoderTest, DecodesEveryFrameWithItsSizeAndTimestamp) {
  const auto path = temp_clip("genie_decoder_frames.ogv");
  decoder dec;
  ASSERT_TRUE(dec.open(path));
  EXPECT_EQ(dec.width(), 32);
  EXPECT_EQ(dec.height(), 32);
  EXPECT_DOUBLE_EQ(dec.frame_duration(), 0.1);
  EXPECT_FALSE(dec.has_audio());

  const auto frames = read_all(dec);
  ASSERT_EQ(frames.size(), 6u);
  for (std::size_t i = 0; i < frames.size(); ++i) {
    EXPECT_EQ(frames[i].width, 32);
    EXPECT_EQ(frames[i].height, 32);
    EXPECT_EQ(frames[i].rgba.size(), 32u * 32u * 4u);
    EXPECT_NEAR(frames[i].pts_seconds, 0.1 * static_cast<double>(i), 1e-9);
  }
  dec.open({}); // Release the file: Windows cannot remove an open one.
  std::filesystem::remove(path);
}

TEST(OggVideoDecoderTest, FramesAreTopRowFirstWithTheEncodedColors) {
  const auto path = temp_clip("genie_decoder_colors.ogv");
  decoder dec;
  ASSERT_TRUE(dec.open(path));
  const auto frames = read_all(dec);
  ASSERT_FALSE(frames.empty());
  expect_color_near(frames[0], 28, 4, genie_test::kTopRgb);
  expect_color_near(frames[0], 28, 28, genie_test::kBottomRgb);
  dec.open({}); // Release the file: Windows cannot remove an open one.
  std::filesystem::remove(path);
}

TEST(OggVideoDecoderTest, DecodesTheVorbisTrack) {
  genie_test::ogv_clip_options opt;
  opt.audio_channels = 2;
  opt.sample_rate = 22050;
  const auto path = temp_clip("genie_decoder_audio.ogv", opt);
  decoder dec;
  ASSERT_TRUE(dec.open(path));
  ASSERT_TRUE(dec.has_audio());
  EXPECT_EQ(dec.audio_channels(), 2u);
  EXPECT_EQ(dec.audio_sample_rate(), 22050u);

  std::size_t values = 0;
  const auto frames = read_all(dec, &values);
  EXPECT_EQ(frames.size(), 6u);
  // 0.6 s of stereo audio; the decoder does not trim the final block.
  const double expected = 0.6 * 22050 * 2;
  EXPECT_GT(static_cast<double>(values), expected * 0.9);
  EXPECT_LT(static_cast<double>(values), expected * 1.2);
  dec.open({}); // Release the file: Windows cannot remove an open one.
  std::filesystem::remove(path);
}

TEST(OggVideoDecoderTest, RewindRestartsFromTheFirstFrame) {
  genie_test::ogv_clip_options opt;
  opt.audio_channels = 1;
  const auto path = temp_clip("genie_decoder_rewind.ogv", opt);
  decoder dec;
  ASSERT_TRUE(dec.open(path));
  const auto first_pass = read_all(dec);
  ASSERT_TRUE(dec.rewind());
  const auto second_pass = read_all(dec);
  ASSERT_EQ(second_pass.size(), first_pass.size());
  EXPECT_DOUBLE_EQ(second_pass[0].pts_seconds, 0.0);
  EXPECT_EQ(second_pass[0].rgba, first_pass[0].rgba);
  dec.open({}); // Release the file: Windows cannot remove an open one.
  std::filesystem::remove(path);
}

TEST(OggVideoDecoderTest, RejectsMissingAndNonOggFiles) {
  decoder dec;
  EXPECT_FALSE(dec.open(std::filesystem::temp_directory_path() / "genie_no_such_clip.ogv"));

  const auto text = std::filesystem::temp_directory_path() / "genie_not_ogg.ogv";
  std::ofstream(text) << "plain text, not an Ogg file";
  EXPECT_FALSE(dec.open(text));
  EXPECT_EQ(dec.width(), 0);
  decoder::video_frame frame;
  std::vector<float> pcm;
  EXPECT_EQ(dec.read(frame, pcm), decoder::result::error);
  std::filesystem::remove(text);
}

// ── Separate audio and video pulls ───────────────────────────────────────────

// A player keeps its audio fed while it holds back video, so audio must be
// readable to the end without consuming (or losing) a single video frame.
TEST(OggVideoDecoderTest, ReadingAudioAheadKeepsEveryVideoFrame) {
  genie_test::ogv_clip_options options;
  options.audio_channels = 1;
  options.frame_count = 30;
  const auto path = temp_clip("genie_ogg_read_ahead.ogv", options);
  decoder dec;
  ASSERT_TRUE(dec.open(path));
  std::vector<float> pcm;
  std::size_t samples = 0;
  while (dec.read_audio(pcm) == decoder::result::audio)
    samples += pcm.size();
  EXPECT_GT(samples, 0u);
  decoder::video_frame frame;
  int frames = 0;
  while (dec.read_video(frame) == decoder::result::video)
    ++frames;
  EXPECT_EQ(frames, options.frame_count);

  ASSERT_TRUE(dec.rewind());
  EXPECT_EQ(dec.read_video(frame), decoder::result::video);
  EXPECT_EQ(dec.read_audio(pcm), decoder::result::audio);
}
