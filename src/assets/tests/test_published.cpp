// MIT License © 2026 Binary Dice Games
/// @file test_published.cpp
/// @brief Content replaced while others read it (spec/66 AST-3). Meant to be
///        run under ThreadSanitizer as well.
#include <gtest/gtest.h>

#include "src/assets/atlas_asset.hpp"
#include "src/assets/font_asset.hpp"
#include "src/assets/published.hpp"
#include "src/server/genie_registry.hpp"
#include "tests/bake_fixture.hpp"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace bdg::bison;
namespace genie = bdg::genie;

namespace {

TEST(Published, StartsAsADefaultValueAndIsReplacedWhole) {
  genie::published<std::vector<int>> value;
  EXPECT_TRUE(value->empty());
  value.set({1, 2, 3});
  EXPECT_EQ(value->size(), 3u);
  EXPECT_EQ((*value)[2], 3);
}

TEST(Published, AReferenceIntoAReplacedValueStaysValid) {
  genie::published<std::vector<int>> value;
  value.set({1, 2, 3});
  const std::vector<int>& old = *value;
  value.set({4});
  value.set({5});
  EXPECT_EQ(old, (std::vector<int>{1, 2, 3}));
  EXPECT_EQ(*value, std::vector<int>{5});
}

TEST(Published, ReadersNeverSeeHalfAReplacement) {
  genie::published<std::vector<int>> value;
  std::atomic<bool> done{false};
  std::atomic<int> torn{0};
  std::vector<std::thread> readers;
  for (int i = 0; i < 2; ++i)
    readers.emplace_back([&] {
      while (!done.load()) {
        const std::vector<int>& now = *value;
        for (const int v : now)
          if (v != now.front())
            ++torn;
      }
    });
  for (int i = 0; i < 500; ++i)
    value.set(std::vector<int>(64, i));
  done = true;
  for (std::thread& t : readers)
    t.join();
  EXPECT_EQ(torn.load(), 0);
}

/// Two bakes of an atlas whose image "a" has another place and size in each.
std::filesystem::path write_atlas(int variant) {
  const auto path = std::filesystem::temp_directory_path() /
      ("genie_published_" + std::to_string(variant) + "_" +
          ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".atlas");
  const std::string size = variant == 0 ? "16" : "32";
  std::string images = R"({"name": "a", "page": 0, "x": )" + size + R"(, "y": 0, "w": )" + size + R"(, "h": 8})";
  for (int i = 0; i < variant * 20; ++i)
    images += R"(, {"name": "b)" + std::to_string(i) + R"(", "page": 0, "x": 0, "y": 0, "w": 1, "h": 1})";
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << genie::test::baked_atlas(
      R"({"page_size": 64, "channels": {"albedo": 1, "normal": 0}, "images": [)" + images + "]}");
  return path;
}

TEST(AssetReload, AnAtlasCanBeReadWhileItReloads) {
  genie::register_engine_classes();
  const std::filesystem::path files[2] = {write_atlas(0), write_atlas(1)};
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->load_contents(files[0]));

  std::atomic<bool> done{false};
  std::atomic<int> bad{0}, reads{0};
  std::thread reader([&] {
    while (!done.load()) {
      // What drawing does: look the image up, then read it by its handle.
      const genie::atlas_handle handle = atlas->find_still("a");
      const genie::atlas_image_entry* entry = atlas->image_of(handle); // null once stale
      if (entry && entry->uv.max.x - entry->uv.min.x != entry->uv.min.x)
        ++bad;
      if (!atlas->find_image("a"))
        ++bad;
      ++reads;
    }
  });
  while (reads.load() == 0)
    std::this_thread::yield();
  for (int i = 0; i < 200; ++i)
    EXPECT_TRUE(atlas->load_contents(files[i % 2]));
  done = true;
  reader.join();
  EXPECT_EQ(bad.load(), 0);
}

TEST(AssetReload, AFontCanBeReadWhileItReloads) {
  genie::register_engine_classes();
  const auto path = std::filesystem::temp_directory_path() / "genie_published_font.ttf";
  std::ofstream(path, std::ios::binary) << std::string("\0\1\0\0", 4) << "rest";
  auto font = dynamic::instantiate<genie::font_asset>("genie"_key, "FontAsset"_key);
  std::atomic<bool> done{false};
  std::atomic<int> reads{0};
  std::thread reader([&] {
    while (!done.load()) {
      (void)font->bitmap_rendering();
      (void)font->content_generation();
      ++reads;
    }
  });
  while (reads.load() == 0)
    std::this_thread::yield();
  for (int i = 0; i < 200; ++i)
    EXPECT_TRUE(font->load_contents(path));
  done = true;
  reader.join();
}

} // namespace
