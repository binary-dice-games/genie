// MIT License © 2026 Binary Dice Games
/// @file test_texture_streamer.cpp
/// @brief Images decoded on the asset workers (spec/66 AST-1).
#include <gtest/gtest.h>

#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/render/texture_streamer.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace genie = bdg::genie;

namespace {

/// Records the rows uploaded; a finished image counts as cached.
class recording_renderer : public genie::test::mock_deferred_renderer {
 public:
  struct upload {
    std::string src;
    int width, height, first_row, rows;
    uint8_t first_red;
  };
  void upload_texture_rows(
      const std::string& src, int width, int height, const uint8_t* rgba, int first_row, int rows) override {
    uploads_made.push_back({src, width, height, first_row, rows, rgba[0]});
    if (first_row + rows == height)
      cached.insert(src);
  }
  bool has_cached_texture(const std::string& src) const override { return cached.count(src) != 0; }

  std::vector<upload> uploads_made;
  std::set<std::string> cached;
};

class TextureStreamerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = std::filesystem::temp_directory_path() /
        (std::string{"genie_texture_streamer_"} +
            ::testing::UnitTest::GetInstance()->current_test_info()->name());
    std::filesystem::create_directories(dir_);
  }
  void TearDown() override { std::filesystem::remove_all(dir_); }

  /// A binary PPM of one colour, which stb_image reads.
  std::string write_image(const std::string& name, int width, int height, uint8_t red) const {
    const std::filesystem::path path = dir_ / name;
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << width << " " << height << "\n255\n";
    for (int i = 0; i < width * height; ++i)
      out.put(static_cast<char>(red)).put(0).put(0);
    return path.string();
  }

  /// Frames until nothing is on its way.
  bool pump_all() {
    for (int i = 0; i < 5000; ++i) {
      if (!streamer_.pump(gpu_, pool_, 4.0f))
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    return false;
  }

  std::filesystem::path dir_;
  recording_renderer gpu_;
  genie::load_pool pool_{2};
  genie::texture_streamer streamer_;
};

TEST_F(TextureStreamerTest, IsOffUntilTheApplicationTurnsItOn) {
  EXPECT_FALSE(streamer_.enabled());
  EXPECT_FALSE(streamer_.pump(gpu_, pool_, 4.0f)); // nothing asked for
}

TEST_F(TextureStreamerTest, ARequestedImageIsWaitingUntilItIsUploaded) {
  const std::string file = write_image("a.ppm", 4, 2, 200);
  EXPECT_FALSE(streamer_.waiting("a"));
  EXPECT_TRUE(streamer_.request(file, "a"));
  EXPECT_TRUE(streamer_.request(file, "a")); // asked again in the same frame
  EXPECT_TRUE(streamer_.waiting("a"));
  EXPECT_TRUE(gpu_.uploads_made.empty());

  ASSERT_TRUE(pump_all());
  EXPECT_FALSE(streamer_.waiting("a"));
  ASSERT_EQ(gpu_.uploads_made.size(), 1u);
  EXPECT_EQ(gpu_.uploads_made[0].src, file);
  EXPECT_EQ(gpu_.uploads_made[0].width, 4);
  EXPECT_EQ(gpu_.uploads_made[0].height, 2);
  EXPECT_EQ(gpu_.uploads_made[0].first_red, 200);
}

TEST_F(TextureStreamerTest, ATallImageIsUploadedInBands) {
  const std::string file = write_image("tall.ppm", 2, 600, 9);
  ASSERT_TRUE(streamer_.request(file, "tall"));
  ASSERT_TRUE(pump_all());
  ASSERT_EQ(gpu_.uploads_made.size(), 3u);
  EXPECT_EQ(gpu_.uploads_made[1].first_row, 256);
  EXPECT_EQ(gpu_.uploads_made[2].first_row, 512);
  EXPECT_EQ(gpu_.uploads_made[2].rows, 88);
}

TEST_F(TextureStreamerTest, WithoutBudgetOneBandIsUploadedPerFrame) {
  const std::string file = write_image("tall.ppm", 2, 600, 9);
  ASSERT_TRUE(streamer_.request(file, "tall"));
  size_t seen = 0;
  for (int i = 0; i < 5000 && streamer_.pump(gpu_, pool_, 0.0f); ++i) {
    EXPECT_LE(gpu_.uploads_made.size(), seen + 1);
    seen = gpu_.uploads_made.size();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  EXPECT_EQ(gpu_.uploads_made.size(), 3u);
}

TEST_F(TextureStreamerTest, AFailedImageIsRefusedTheNextTime) {
  const std::string file = (dir_ / "missing.png").string();
  EXPECT_TRUE(streamer_.request(file, "missing"));
  ASSERT_TRUE(pump_all());
  EXPECT_FALSE(streamer_.waiting("missing"));
  EXPECT_FALSE(streamer_.request(file, "missing")); // loaded on the spot instead
  EXPECT_TRUE(gpu_.uploads_made.empty());
}

TEST_F(TextureStreamerTest, AnImageCachedMeanwhileIsNotUploadedAgain) {
  const std::string file = write_image("a.ppm", 4, 2, 1);
  ASSERT_TRUE(streamer_.request(file, "a"));
  gpu_.cached.insert(file);
  ASSERT_TRUE(pump_all());
  EXPECT_FALSE(streamer_.waiting("a"));
  EXPECT_TRUE(gpu_.uploads_made.empty());
}

TEST_F(TextureStreamerTest, MoreImagesThanDecodesAtATimeAllArrive) {
  for (int i = 0; i < 12; ++i) {
    const std::string name = "image" + std::to_string(i) + ".ppm";
    ASSERT_TRUE(streamer_.request(write_image(name, 8, 8, static_cast<uint8_t>(i)), name));
  }
  ASSERT_TRUE(pump_all());
  EXPECT_EQ(gpu_.cached.size(), 12u);
}

} // namespace
