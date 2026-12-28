// MIT License © 2026 Binary Dice Games
/// @file test_media_preview.cpp
/// @brief The Inspector's previews of fonts, sounds and videos
///        (spec/09_editor/DESIGN.md "Asset previews").
#include <gtest/gtest.h>

#include "src/audio/audio_manager.hpp"
#include "src/imgui/media_preview.hpp"
#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"
#include "src/video/tests/ogv_test_clip.hpp"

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
namespace test = bdg::genie::test;
using genie::media_preview;

namespace {

/// @brief Writes a mono 16-bit WAV of @p frames samples at 8 kHz.
void write_wav(const std::filesystem::path& file, std::uint32_t frames) {
  std::ofstream out(file, std::ios::binary);
  const auto u32 = [&](std::uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
  const auto u16 = [&](std::uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
  out << "RIFF";
  u32(36 + frames * 2);
  out << "WAVEfmt ";
  u32(16);
  u16(1);
  u16(1);
  u32(8000);
  u32(16000);
  u16(2);
  u16(16);
  out << "data";
  u32(frames * 2);
  for (std::uint32_t i = 0; i < frames; ++i)
    u16(static_cast<std::uint16_t>(i % 16 < 8 ? 8000 : -8000));
}

class MediaPreviewTest : public test::GenieSessionTest {
 protected:
  using render_fn = void (*)(wish::imgui_renderer&, const wish::ui_element&, const wish::context&);

  void SetUp() override {
    test::GenieSessionTest::SetUp();
    imgui_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800.0f, 600.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.ConfigInputTrickleEventQueue = false;
    unsigned char* pixels;
    int w, h;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    io.Fonts->SetTexID(ImTextureID{1});
  }

  void TearDown() override {
    frame(nullptr, "", "");
    frame(nullptr, "", ""); // ends what was playing
    ImGui::DestroyContext(imgui_);
    test::GenieSessionTest::TearDown();
  }

  media_preview& preview() { return genie::media_preview_of(*ctx_); }

  /// @brief A frame of the app with one element in it, or none.
  void frame(render_fn render, const char* klass, const std::string& asset) {
    ImGui::NewFrame();
    preview().collect(renderer_, *ctx_);
    ImGui::SetNextWindowPos({0.0f, 0.0f});
    ImGui::SetNextWindowSize({400.0f, 400.0f});
    ImGui::Begin("TestWindow", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove);
    top_ = ImGui::GetCursorScreenPos();
    if (render) {
      auto node = dynamic::instantiate<wish::ui_element>("wish"_key, bdg::bison::key_t{std::string{klass}});
      (*node)["asset"_key] = asset;
      render(renderer_, *node, *ctx_);
    }
    ImGui::End();
    ImGui::EndFrame();
  }
  void font(const std::string& asset) { frame(genie::render_font_preview, "FontPreview", asset); }
  void audio(const std::string& asset) { frame(genie::render_audio_preview, "AudioPreview", asset); }
  void video(const std::string& asset) { frame(genie::render_video_preview, "VideoPreview", asset); }

  /// @brief Draws frames until @p done, at most about 10 s.
  bool until(const std::function<void()>& draw, const std::function<bool()>& done) {
    for (int i = 0; i < 2000; ++i) {
      draw();
      if (done())
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
  }

  ImGuiContext* imgui_ = nullptr;
  test::mock_deferred_renderer renderer_;
  ImVec2 top_{};
};

TEST_F(MediaPreviewTest, AFontShowsTheTypedTextOrADefaultOne) {
  EXPECT_STREQ(preview().font_sample(), genie::kDefaultFontSample);
  std::filesystem::copy_file(GENIE_TEST_FONT, ctx_->resource_dir / "face.ttf");
  const auto vertices = [] {
    ImGui::Render();
    return ImGui::GetDrawData()->TotalVtxCount;
  };
  ASSERT_TRUE(until([&] { font("face.ttf"); }, [&] { return vertices() > 400; })) << "the default text is drawn";
  const int sample = vertices();

  preview().font_text[0] = 'W';
  font("face.ttf");
  EXPECT_STREQ(preview().font_sample(), "W");
  EXPECT_LT(vertices(), sample - 200);

  font("other.ttf"); // no such file: a message, and the text is kept
  EXPECT_STREQ(preview().font_sample(), "W");
}

TEST_F(MediaPreviewTest, ASoundPlaysFromWhereItsWaveIsClicked) {
  write_wav(ctx_->resource_dir / "long.wav", 8000 * 20);
  ASSERT_TRUE(until([&] { audio("long.wav"); },
      [&] { return preview().audio_state() == media_preview::wave_state::ready; }));
  EXPECT_NEAR(preview().wave()->seconds, 20.0, 0.01);
  EXPECT_FALSE(ctx_->audio_manager->preview()) << "silent until asked";

  // Press the middle of the wave, which is as wide as the window's content.
  ImGuiIO& io = ImGui::GetIO();
  io.MousePos = {200.0f, top_.y + 20.0f};
  audio("long.wav");
  io.MouseDown[0] = true;
  audio("long.wav");
  io.MouseDown[0] = false;
  audio("long.wav");
  auto at = ctx_->audio_manager->preview();
  ASSERT_TRUE(at);
  EXPECT_TRUE(at->playing);
  EXPECT_NEAR(at->seconds, 10.0, 1.5);

  preview().toggle_audio(*ctx_);
  EXPECT_FALSE(ctx_->audio_manager->preview()->playing);
  preview().seek_audio(*ctx_, 2.0);
  EXPECT_FALSE(ctx_->audio_manager->preview()->playing) << "seeking keeps it paused";
  preview().toggle_audio(*ctx_);
  EXPECT_TRUE(ctx_->audio_manager->preview()->playing);
}

TEST_F(MediaPreviewTest, ASoundStopsWhenItIsNoLongerShown) {
  write_wav(ctx_->resource_dir / "a.wav", 8000 * 20);
  write_wav(ctx_->resource_dir / "b.wav", 8000 * 5);
  const auto ready = [&] { return preview().audio_state() == media_preview::wave_state::ready; };
  ASSERT_TRUE(until([&] { audio("a.wav"); }, ready));
  preview().toggle_audio(*ctx_);
  audio("a.wav");
  ASSERT_TRUE(ctx_->audio_manager->preview());
  frame(nullptr, "", "");
  frame(nullptr, "", "");
  EXPECT_FALSE(ctx_->audio_manager->preview()) << "another selection or a closed section";

  ASSERT_TRUE(until([&] { audio("a.wav"); }, ready));
  preview().toggle_audio(*ctx_);
  audio("b.wav");
  EXPECT_FALSE(ctx_->audio_manager->preview()) << "another sound";
  ASSERT_TRUE(until([&] { audio("b.wav"); }, ready));
  EXPECT_NEAR(preview().wave()->seconds, 5.0, 0.01);
}

TEST_F(MediaPreviewTest, AnUndecodableSoundHasNoWaveAndCannotPlay) {
  std::ofstream(ctx_->resource_dir / "bad.wav") << "not a sound";
  ASSERT_TRUE(until([&] { audio("bad.wav"); },
      [&] { return preview().audio_state() == media_preview::wave_state::failed; }));
  preview().toggle_audio(*ctx_);
  EXPECT_FALSE(ctx_->audio_manager->preview());
}

TEST_F(MediaPreviewTest, AVideoWaitsOnItsFirstFrameUntilPlayed) {
  genie_test::ogv_clip_options clip;
  clip.width = 64;
  clip.frame_count = 20;
  clip.audio_channels = 1;
  ASSERT_TRUE(genie_test::write_test_ogv(ctx_->resource_dir / "clip.ogv", clip));
  const auto draw = [&] { video("clip.ogv"); };
  ASSERT_TRUE(until(draw, [&] { return bool(preview().video_picture()); }));
  EXPECT_EQ(preview().video_size().x, 64.0f);
  EXPECT_EQ(preview().video_size().y, 32.0f);
  EXPECT_FALSE(preview().video_playing());
  const int first = renderer_.dynamic_texture_updates;
  for (int i = 0; i < 60; ++i) { // longer than a frame of the clip
    draw();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_LE(renderer_.dynamic_texture_updates, first + 1) << "it stands still";

  preview().toggle_video();
  EXPECT_TRUE(preview().video_playing());
  const int still = renderer_.dynamic_texture_updates;
  EXPECT_TRUE(until(draw, [&] { return renderer_.dynamic_texture_updates > still + 2; }));
  EXPECT_TRUE(until(draw, [&] { return !preview().video_playing(); })) << "it ends by itself";
  EXPECT_TRUE(preview().video_picture()) << "the last frame stays";
  preview().toggle_video();
  EXPECT_TRUE(preview().video_playing()) << "played again from the start";

  frame(nullptr, "", "");
  frame(nullptr, "", "");
  EXPECT_FALSE(preview().video_playing());
  EXPECT_TRUE(renderer_.live_dynamic_textures() == 0) << "its texture is freed";
}

TEST_F(MediaPreviewTest, AVideoGoesWhereItsPositionIsSet) {
  genie_test::ogv_clip_options clip;
  clip.frame_count = 100; // 10 s
  clip.audio_channels = 1; // the sound is then the clock
  ASSERT_TRUE(genie_test::write_test_ogv(ctx_->resource_dir / "long.ogv", clip));
  const auto draw = [&] { video("long.ogv"); };
  ASSERT_TRUE(until(draw, [&] { return preview().video_picture() && preview().video_duration() > 0.0; }));
  EXPECT_NEAR(preview().video_duration(), 10.0, 1e-9);
  const auto frames = [&](int n) {
    for (int i = 0; i < n; ++i) {
      draw();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  };
  frames(5);

  // Paused: the frame there is shown, and it stands still.
  const int before = renderer_.dynamic_texture_updates;
  preview().seek_video(7.0);
  EXPECT_DOUBLE_EQ(preview().video_position(), 7.0);
  ASSERT_TRUE(until(draw, [&] { return renderer_.dynamic_texture_updates > before; }));
  frames(40);
  EXPECT_NEAR(preview().video_position(), 7.0, 0.11);
  EXPECT_FALSE(preview().video_playing());

  // Playing: it goes on from there. A held position waits for the release.
  preview().toggle_video();
  ASSERT_TRUE(preview().video_playing());
  preview().seek_video(2.0, /*held=*/true);
  frames(40);
  EXPECT_FALSE(preview().video_playing());
  EXPECT_NEAR(preview().video_position(), 2.0, 0.11);
  preview().end_video_seek();
  EXPECT_TRUE(until(draw, [&] { return preview().video_playing(); }));
  EXPECT_TRUE(until(draw, [&] { return preview().video_position() > 2.5; }));
  EXPECT_LT(preview().video_position(), 6.0);
}

TEST_F(MediaPreviewTest, AnUndecodableVideoFails) {
  std::ofstream(ctx_->resource_dir / "bad.ogv") << "not a video";
  EXPECT_TRUE(until([&] { video("bad.ogv"); }, [&] { return preview().video_failed(); }));
  EXPECT_FALSE(preview().video_playing());
}

} // namespace
