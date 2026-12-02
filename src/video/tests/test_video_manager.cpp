// MIT License © 2026 Binary Dice Games
// Tests for genie::video_manager (spec/16_video/DESIGN.md). Exercises the real
// decode-thread pipeline against a tiny synthetic clip generated with
// FFmpeg's own encoder -- mirrors test_audio_manager.cpp's "run the real
// engine against a real fixture" approach, just with video's inherently
// asynchronous (decode-thread-driven) timing instead of audio's
// synchronous-enough-to-tick miniaudio calls.
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/audio/audio_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/video_component.hpp"
#include "src/server/genie_registry.hpp"
#include "src/video/video_manager.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

#include <context/context.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <thread>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;

namespace {

// Duplicated from test_ffmpeg_smoke.cpp rather than shared -- separate
// translation units, and the helper is only a few dozen lines, matching
// test_audio_manager.cpp's identical duplication of make_sine_wav(). MJPEG
// (intra-only) rather than an inter-frame codec, for the same reason
// documented on test_ffmpeg_smoke.cpp's copy of this function.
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
      // held the final packet back indefinitely, never flushed by
      // av_write_trailer() -- see test_ffmpeg_smoke.cpp's identical fix.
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
  encode_and_write(nullptr);

  av_write_trailer(fmt_ctx);

  av_packet_free(&pkt);
  av_frame_free(&frame);
  avcodec_free_context(&enc_ctx);
  avio_closep(&fmt_ctx->pb);
  avformat_free_context(fmt_ctx);
  return true;
}

// One session's worth of state: a real sandboxed resource_dir, an
// asset_manager and audio_manager pointed at it, and a video_manager taking
// both as constructor dependencies -- mirrors test_audio_manager.cpp's
// AudioManagerTest fixture.
struct VideoManagerTest : public ::testing::Test {
  wish::sync_context_ptr sync_sess;
  genie::asset_manager_ptr assets;
  genie::audio_manager_ptr audio;
  genie::video_manager_ptr video;
  std::filesystem::path resource_dir;

  void SetUp() override {
    genie::register_engine_classes();
    static std::atomic<uint32_t> next_id{1};
    sync_sess = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bison::key_t{next_id.fetch_add(1)}));
    resource_dir = wish::context_wlock{*sync_sess}->resource_dir;
    assets = genie::asset_manager::instantiate(resource_dir, sync_sess);
    audio = genie::audio_manager::instantiate(assets, resource_dir);
    video = genie::video_manager::instantiate(assets, audio, resource_dir);
  }

  // width/height kept tiny and frame_count/fps chosen so the whole clip's
  // natural duration is well under a second -- tests need to tick well past
  // end-of-stream without taking long to run.
  std::string write_sandboxed_clip(const std::string& rel_path, int frame_count = 6, int fps = 10) {
    auto full = resource_dir / rel_path;
    std::filesystem::create_directories(full.parent_path());
    EXPECT_TRUE(make_test_clip(full, 32, 32, frame_count, fps));
    return rel_path;
  }

  static std::shared_ptr<genie::object> make_object_with_pose(const std::string& name, float x, float y) {
    auto obj = genie::object::create(name);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(x, y);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    return obj;
  }

  static genie::video_component& add_video_component(genie::object& obj) {
    auto comp = dynamic::instantiate<genie::video_component>("genie"_key, "VideoComponent"_key);
    auto* raw = comp.get();
    obj.set_component("VideoComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(comp)});
    return *raw;
  }

  // Ticks up to @p max_ticks times, sleeping briefly between each so the
  // decode thread has a chance to actually produce frames, stopping early
  // once @p done returns true -- mirrors test_audio_manager.cpp's
  // tick_until() for the same reason (real asynchronous work, not an
  // instantaneous state machine).
  void tick_until(genie::scene& sc, int max_ticks, const std::function<bool()>& done) {
    for (int i = 0; i < max_ticks && !done(); ++i) {
      video->tick(sc);
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
  }
};

} // namespace

TEST_F(VideoManagerTest, ConstructionDoesNotThrow) {
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  EXPECT_NO_THROW(video->tick(*sc));
}

TEST_F(VideoManagerTest, AutoplayVideoStartsAndProducesADecodedFrame) {
  auto path = write_sandboxed_clip("clips/short.avi");
  assets->load(path, "VideoAsset"_key);

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_object_with_pose("Clip", 0.0f, 0.0f);
  auto& comp = add_video_component(*obj);
  comp.set_video_name(path);
  (*obj->find_component("VideoComponent"_key))["autoplay"_key] = true;
  lyr->add_object("Clip"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  video->tick(*sc);
  EXPECT_EQ(video->debug_live_track_count(), 1u);

  bison::key_t id = obj->get_as<bison::key_t>("id"_key, bison::key_t{0U});
  tick_until(*sc, /*max_ticks=*/250, [&] { return video->current_frame(id).rgba_pixels != nullptr; });

  auto frame = video->current_frame(id);
  ASSERT_NE(frame.rgba_pixels, nullptr);
  EXPECT_GT(frame.width, 0);
  EXPECT_GT(frame.height, 0);
  // Default channel_layout ("None") has no normal channel.
  EXPECT_EQ(frame.normal_pixels, nullptr);
}

TEST_F(VideoManagerTest, Grid2x2LayoutProducesNormalChannelAtHalfNativeResolution) {
  auto path = write_sandboxed_clip("clips/grid2x2.avi");
  assets->load(path, "VideoAsset"_key);

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_object_with_pose("Clip", 0.0f, 0.0f);
  auto& comp = add_video_component(*obj);
  comp.set_video_name(path);
  (*obj->find_component("VideoComponent"_key))["channel_layout"_key] = "Grid2x2"_key;
  comp.play();
  lyr->add_object("Clip"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  bison::key_t id = obj->get_as<bison::key_t>("id"_key, bison::key_t{0U});
  tick_until(*sc, /*max_ticks=*/250, [&] { return video->current_frame(id).rgba_pixels != nullptr; });

  auto frame = video->current_frame(id);
  ASSERT_NE(frame.rgba_pixels, nullptr);
  // write_sandboxed_clip() encodes a 32x32 native frame -- a 2x2 grid
  // layout's cells (color/mask/normal/unused) are each half that in both
  // dimensions.
  EXPECT_EQ(frame.width, 16);
  EXPECT_EQ(frame.height, 16);
  EXPECT_NE(frame.normal_pixels, nullptr);
}

TEST_F(VideoManagerTest, ExplicitPlayPauseStopDriveTransitionsAcrossTicks) {
  auto path = write_sandboxed_clip("clips/loopable.avi");
  assets->load(path, "VideoAsset"_key);

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_object_with_pose("Clip", 0.0f, 0.0f);
  auto& comp = add_video_component(*obj);
  comp.set_video_name(path);
  (*obj->find_component("VideoComponent"_key))["loop"_key] = true;
  lyr->add_object("Clip"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  // Not playing yet: no live track should be created.
  video->tick(*sc);
  EXPECT_EQ(video->debug_live_track_count(), 0u);

  comp.play();
  video->tick(*sc);
  EXPECT_EQ(video->debug_live_track_count(), 1u);

  comp.pause();
  video->tick(*sc);
  EXPECT_EQ(video->debug_live_track_count(), 1u); // paused, not torn down

  comp.play(); // restart (request_id bumped)
  video->tick(*sc);
  EXPECT_EQ(video->debug_live_track_count(), 1u);

  comp.stop();
  video->tick(*sc);
  // Stopped tracks stay tracked (holding their last frame, if any) rather
  // than being erased -- see video_manager.cpp's start_or_update_track()
  // doc comment on why "stopped" and "torn down" are different things for
  // video, unlike audio_source.
  EXPECT_EQ(video->debug_live_track_count(), 1u);
  EXPECT_FALSE(video->debug_is_playing(obj->get_as<bison::key_t>("id"_key, bison::key_t{0U})));
}

TEST_F(VideoManagerTest, RemovingTheObjectBetweenTicksEvictsTheLiveTrackWithNoExplicitCleanup) {
  auto path = write_sandboxed_clip("clips/loopable.avi");
  assets->load(path, "VideoAsset"_key);

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_object_with_pose("Clip", 0.0f, 0.0f);
  auto& comp = add_video_component(*obj);
  comp.set_video_name(path);
  (*obj->find_component("VideoComponent"_key))["loop"_key] = true;
  comp.play();
  lyr->add_object("Clip"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  video->tick(*sc);
  ASSERT_EQ(video->debug_live_track_count(), 1u);

  // Remove the object from the scene entirely -- no video-specific cleanup
  // call of any kind, matching audio_manager's/animation_manager's
  // identical self-healing eviction.
  auto empty_lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto sc2 = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc2->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(empty_lyr)});

  video->tick(*sc2);
  EXPECT_EQ(video->debug_live_track_count(), 0u);
}

TEST_F(VideoManagerTest, NonLoopingVideoHoldsLastFrameAndStopsAtNaturalEnd) {
  // A very short, fast clip so end-of-stream arrives quickly.
  auto path = write_sandboxed_clip("clips/tiny.avi", /*frame_count=*/3, /*fps=*/15);
  assets->load(path, "VideoAsset"_key);

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_object_with_pose("Clip", 0.0f, 0.0f);
  auto& comp = add_video_component(*obj);
  comp.set_video_name(path);
  comp.play(); // loop stays false (default)
  lyr->add_object("Clip"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  bison::key_t id = obj->get_as<bison::key_t>("id"_key, bison::key_t{0U});
  tick_until(*sc, /*max_ticks=*/300, [&] { return video->debug_is_finished(id); });

  EXPECT_TRUE(video->debug_is_finished(id));
  EXPECT_EQ((*obj->find_component("VideoComponent"_key))["play_state"_key].as<bison::key_t>().id, "stopped"_key.id);
  // The track still holds its last decoded frame rather than going blank.
  auto frame = video->current_frame(id);
  EXPECT_NE(frame.rgba_pixels, nullptr);
}

TEST_F(VideoManagerTest, LoopingVideoKeepsPlayingPastItsNaturalDuration) {
  auto path = write_sandboxed_clip("clips/tiny_loop.avi", /*frame_count=*/3, /*fps=*/15);
  assets->load(path, "VideoAsset"_key);

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_object_with_pose("Clip", 0.0f, 0.0f);
  auto& comp = add_video_component(*obj);
  comp.set_video_name(path);
  (*obj->find_component("VideoComponent"_key))["loop"_key] = true;
  comp.play();
  lyr->add_object("Clip"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  bison::key_t id = obj->get_as<bison::key_t>("id"_key, bison::key_t{0U});
  // Tick for well longer than the clip's ~200ms natural duration -- a
  // looping video must still be playing, not finished, long past that.
  for (int i = 0; i < 100; ++i) {
    video->tick(*sc);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }

  EXPECT_FALSE(video->debug_is_finished(id));
  EXPECT_TRUE(video->debug_is_playing(id));
}

TEST(VideoThumbnailTest, DecodesTheDemoVideosFirstFrameIntoACenteredSquare) {
  const std::filesystem::path demo = std::filesystem::path(GENIE_DEMO_PROJECT_DIR) / "resources/video/portal.mp4";
  if (!std::filesystem::exists(demo))
    GTEST_SKIP() << "demo project not baked";
  std::vector<std::uint8_t> rgba;
  ASSERT_TRUE(bdg::genie::decode_video_thumbnail(demo, 128, rgba));
  ASSERT_EQ(rgba.size(), 128u * 128u * 4u);
  bool opaque = false;
  for (size_t i = 3; i < rgba.size(); i += 4)
    opaque = opaque || rgba[i] != 0;
  EXPECT_TRUE(opaque);
}

TEST(VideoThumbnailTest, FailsOnANonVideoFile) {
  const auto p = std::filesystem::temp_directory_path() / "not_a_video.mp4";
  std::ofstream(p) << "plain text";
  std::vector<std::uint8_t> rgba{1};
  EXPECT_FALSE(bdg::genie::decode_video_thumbnail(p, 64, rgba));
  EXPECT_TRUE(rgba.empty());
  std::filesystem::remove(p);
}
