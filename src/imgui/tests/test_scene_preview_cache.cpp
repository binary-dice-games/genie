// MIT License © 2026 Binary Dice Games
/// @file test_scene_preview_cache.cpp
/// @brief Scene previews in texture memory (docs/worlds.md, "Previews").
#include <gtest/gtest.h>

#include "src/imgui/scene_preview_cache.hpp"
#include "src/render/png_encode.hpp"

#include <imgui/imgui_renderer.hpp>

#include "src/imgui/tests/mock_deferred_renderer.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <thread>

namespace fs = std::filesystem;
namespace genie = bdg::genie;
using genie::test::mock_deferred_renderer;
using picture = genie::scene_preview_cache::picture;

namespace {

class ScenePreviewCacheTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() / ("genie_preview_cache_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) +
                                           ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::create_directories(dir_);
    imgui_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(100.0f, 100.0f);
    unsigned char* pixels;
    int w, h;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
  }

  void TearDown() override {
    ImGui::DestroyContext(imgui_);
    fs::remove_all(dir_);
  }

  /// A size x size preview of as many units, at every resolution if @p levels.
  std::string write(const std::string& name, int size, bool levels = true) {
    const std::string file = (dir_ / (name + ".scene.preview.png")).string();
    std::vector<uint8_t> rgba(static_cast<size_t>(size) * static_cast<size_t>(size) * 4u, 200);
    const float side = static_cast<float>(size);
    save(file, genie::tag_scene_preview(genie::encode_png_rgba(rgba.data(), size, size, size * 4), {{{}, {side, side}}}));
    int w = size, h = size;
    for (int level = 1; levels && level <= genie::scene_preview_max_level(size, size); ++level) {
      rgba = genie::halve_scene_preview(rgba, w, h);
      save(genie::scene_preview_level_file(file, level), genie::encode_png_rgba(rgba.data(), w, h, w * 4));
    }
    return file;
  }

  static void save(const std::string& file, const std::vector<uint8_t>& png) {
    std::ofstream(file, std::ios::binary).write(
        reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
  }

  std::optional<picture> draw(const std::string& file, float scale) {
    return cache_.acquire(gpu_, file, fs::last_write_time(file), *genie::read_scene_preview_info(file), scale);
  }

  void frame(const std::function<void()>& body) {
    ImGui::NewFrame();
    body();
    ImGui::EndFrame();
  }

  /// Draw frames until every picture wanted is there.
  void settle(const std::function<void()>& body) {
    for (int i = 0; i < 2000; ++i) {
      frame(body);
      if (!cache_.busy())
        return;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    FAIL() << "never settles";
  }

  static uint64_t bytes(int size) { return static_cast<uint64_t>(size) * static_cast<uint64_t>(size) * 4u; }

  fs::path dir_;
  ImGuiContext* imgui_ = nullptr;
  mock_deferred_renderer gpu_;
  genie::scene_preview_cache cache_;
};

TEST_F(ScenePreviewCacheTest, LoadsTheSmallestSizeThatIsSharp) {
  const auto file = write("a", 1024);
  frame([&] { EXPECT_FALSE(draw(file, 0.25f)) << "loaded in the background"; });
  settle([&] { draw(file, 0.25f); });
  EXPECT_EQ(cache_.resident_bytes(), bytes(256));

  std::optional<picture> now;
  frame([&] { now = draw(file, 1.0f); });
  EXPECT_TRUE(now) << "the small one until the large one is there";
  settle([&] { now = draw(file, 1.0f); });
  EXPECT_EQ(cache_.resident_bytes(), bytes(1024) + bytes(256));
  EXPECT_FLOAT_EQ(now->area.max.x, 1024.0f);

  const auto updates = gpu_.dynamic_texture_updates;
  settle([&] { draw(file, 0.25f); });
  EXPECT_EQ(gpu_.dynamic_texture_updates, updates) << "both are kept while they fit";
}

TEST_F(ScenePreviewCacheTest, DropsWhatIsOutOfViewOverTheBudget) {
  const auto a = write("a", 512), b = write("b", 512), c = write("c", 512);
  cache_.set_budget(2 * bytes(512));
  settle([&] { draw(a, 1.0f); });
  settle([&] { draw(b, 1.0f); });
  settle([&] { draw(c, 1.0f); });
  EXPECT_EQ(cache_.resident_bytes(), 2 * bytes(512));
  frame([&] {
    EXPECT_TRUE(draw(b, 1.0f));
    EXPECT_FALSE(draw(a, 1.0f)) << "drawn longest ago";
  });
}

TEST_F(ScenePreviewCacheTest, ShrinksTheLargestInViewToFitTheBudget) {
  const auto big = write("big", 1024), small = write("small", 256);
  cache_.set_budget(bytes(512) + bytes(256));
  std::optional<picture> of_big, of_small;
  auto both = [&] {
    of_big = draw(big, 1.0f);
    of_small = draw(small, 1.0f);
  };
  settle(both);
  EXPECT_TRUE(of_big && of_small);
  EXPECT_EQ(cache_.resident_bytes(), bytes(512) + bytes(256));
  EXPECT_FLOAT_EQ(of_big->area.max.x, 1024.0f) << "still all of the scene";

  const auto updates = gpu_.dynamic_texture_updates;
  settle(both);
  EXPECT_EQ(gpu_.dynamic_texture_updates, updates) << "it does not flip between sizes";

  // A sharp picture already there gives way as well.
  settle([&] { draw(big, 0.5f); });
  cache_.set_budget(bytes(256));
  settle([&] { draw(big, 0.5f); });
  frame([&] { draw(big, 0.5f); });
  EXPECT_EQ(cache_.resident_bytes(), bytes(256));
}

TEST_F(ScenePreviewCacheTest, ManyLargeScenesStayWithinTheBudget) {
  std::vector<std::string> files;
  for (int i = 0; i < 12; ++i)
    files.push_back(write("s" + std::to_string(i), 1024));
  cache_.set_budget(4 * bytes(512));
  int shown = 0;
  settle([&] {
    shown = 0;
    for (const auto& file : files)
      shown += draw(file, 1.0f).has_value();
    EXPECT_LE(cache_.resident_bytes(), 4 * bytes(512));
  });
  EXPECT_EQ(shown, 12);
  EXPECT_EQ(cache_.resident_bytes(), 12 * bytes(256));
}

TEST_F(ScenePreviewCacheTest, ASavedSceneKeepsItsPictureUntilTheNewOneIsThere) {
  const auto file = write("a", 512);
  settle([&] { draw(file, 1.0f); });
  const auto before = fs::last_write_time(file);
  write("a", 300);
  fs::last_write_time(file, before + std::chrono::seconds(2));
  frame([&] {
    const auto old = draw(file, 1.0f);
    ASSERT_TRUE(old);
    EXPECT_FLOAT_EQ(old->area.max.x, 512.0f) << "with the area it shows";
  });
  std::optional<picture> now;
  settle([&] { now = draw(file, 1.0f); });
  ASSERT_TRUE(now);
  EXPECT_FLOAT_EQ(now->area.max.x, 300.0f);
}

TEST_F(ScenePreviewCacheTest, PreviewsWithoutSmallerSizesStillLoadSmall) {
  const auto file = write("old", 1030, false);
  std::optional<picture> now;
  settle([&] { now = draw(file, 0.1f); });
  ASSERT_TRUE(now);
  EXPECT_EQ(cache_.resident_bytes(), bytes(129));
  EXPECT_FLOAT_EQ(now->area.max.x, 1032.0f) << "its last pixel reaches past the scene";
}

TEST_F(ScenePreviewCacheTest, AnUnreadablePreviewIsNotTriedForever) {
  const auto file = write("bad", 512, false);
  const auto info = *genie::read_scene_preview_info(file);
  fs::resize_file(file, 200);
  std::optional<picture> now;
  settle([&] { now = cache_.acquire(gpu_, file, fs::last_write_time(file), info, 1.0f); });
  EXPECT_FALSE(now);
  EXPECT_EQ(cache_.resident_bytes(), 0u);
}

} // namespace
