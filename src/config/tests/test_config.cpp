// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/config/config.hpp"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace genie = bdg::genie;
namespace bison = bdg::bison;
using bdg::bison::operator""_key;

namespace {

// Writes `contents` to a fresh temp file (named after the running test, so
// parallel gtest_discover_tests processes never collide) and returns its
// path.
std::filesystem::path write_temp_json(const std::string& contents) {
  const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
  auto path = std::filesystem::temp_directory_path() /
      (std::string("genie_config_test_") + info->test_suite_name() + "_" + info->name() + ".json");
  std::ofstream out(path, std::ios::binary);
  out << contents;
  out.close();
  return path;
}

} // namespace

// ── get_as() defaults ────────────────────────────────────────────────────────

TEST(ConfigTest, GetAsReturnsDefaultBeforeLoad) {
  // gtest_discover_tests runs each TEST in its own process, so the
  // process-global config starts empty here -- no load() call in this test.
  EXPECT_EQ(genie::config::get_as<int32_t>("video.width", 1280), 1280);
}

// ── load() from a real file ──────────────────────────────────────────────────

TEST(ConfigTest, LoadsNestedObjectValues) {
  auto path = write_temp_json(R"({"video": {"width": 1920, "height": 1080}})");
  genie::config::load(path.string());

  EXPECT_EQ(genie::config::get_as<int32_t>("video.width", -1), 1920);
  EXPECT_EQ(genie::config::get_as<int32_t>("video.height", -1), 1080);

  std::filesystem::remove(path);
}

TEST(ConfigTest, UnsetParameterReturnsCallerDefault) {
  auto path = write_temp_json(R"({"video": {"width": 1920}})");
  genie::config::load(path.string());

  // "video.height" is present in the file's namespace but this particular
  // key isn't set; "audio.driver" isn't even a known top-level section.
  EXPECT_EQ(genie::config::get_as<int32_t>("video.height", 720), 720);
  EXPECT_EQ(genie::config::get_as<std::string>("audio.driver", "default"), "default");

  std::filesystem::remove(path);
}

TEST(ConfigTest, UnknownParametersAreIgnoredNotErrors) {
  auto path = write_temp_json(R"({"video": {"width": 640}, "totally_unknown_section": {"foo": 1}})");
  EXPECT_NO_THROW(genie::config::load(path.string()));
  EXPECT_EQ(genie::config::get_as<int32_t>("video.width", -1), 640);

  std::filesystem::remove(path);
}

TEST(ConfigTest, MissingFileLeavesConfigAtDefaults) {
  auto missing = std::filesystem::temp_directory_path() / "genie_config_test_does_not_exist.json";
  std::filesystem::remove(missing); // ensure it's actually absent
  EXPECT_NO_THROW(genie::config::load(missing.string()));
  EXPECT_EQ(genie::config::get_as<int32_t>("video.width", 1280), 1280);
}

TEST(ConfigTest, MalformedExistingFileThrows) {
  auto path = write_temp_json("{ not valid json");
  EXPECT_THROW(genie::config::load(path.string()), std::exception);
  std::filesystem::remove(path);
}

// ── Concurrent reads ──────────────────────────────────────────────────────────

TEST(ConfigTest, ReadableConcurrentlyFromMultipleThreadsWithNoLocking) {
  auto path = write_temp_json(R"({"video": {"width": 800, "height": 600}})");
  genie::config::load(path.string());

  std::atomic<int> mismatches{0};
  std::vector<std::thread> readers;
  for (int i = 0; i < 8; ++i) {
    readers.emplace_back([&mismatches] {
      for (int j = 0; j < 1000; ++j) {
        if (genie::config::get_as<int32_t>("video.width", -1) != 800 ||
            genie::config::get_as<int32_t>("video.height", -1) != 600)
          ++mismatches;
      }
    });
  }
  for (auto& t : readers)
    t.join();

  EXPECT_EQ(mismatches.load(), 0);
  std::filesystem::remove(path);
}

// ── load_layers() (spec/26_genie_app_and_demos G7) ──────────────────────────

namespace {

bison::dynamic_ptr layer_from(const std::string& json) {
  return bison::extensions::from_json(json);
}

} // namespace

TEST(ConfigLayersTest, LaterLayerOverridesScalarsKeyByKey) {
  genie::config::load_layers({layer_from(R"({"video": {"width": 800, "height": 600}, "render": {"fps": 30}})"),
      layer_from(R"({"video": {"width": 1920}})")});
  EXPECT_EQ(genie::config::get_as<int32_t>("video.width", 0), 1920);
  EXPECT_EQ(genie::config::get_as<int32_t>("video.height", 0), 600);
  EXPECT_EQ(genie::config::get_as<int32_t>("render.fps", 0), 30);
}

TEST(ConfigLayersTest, ArraysAndScalarsReplaceRatherThanMerge) {
  genie::config::load_layers(
      {layer_from(R"({"maps": ["a", "b"], "mode": {"x": 1}})"), layer_from(R"({"maps": ["c"], "mode": 5})")});
  EXPECT_EQ(genie::config::get_as<int32_t>("mode", 0), 5);
  // String arrays load as an indexed dynamic: the second layer's
  // one-element array must replace, not merge into, the first's.
  const auto* maps = genie::config::root().findField<bison::dynamic_ptr>("maps"_key);
  ASSERT_TRUE(maps && *maps);
  EXPECT_EQ((*maps)->get_as<std::string>(bison::key_t{0U}, ""), "c");
  EXPECT_EQ((*maps)->findField<std::string>(bison::key_t{1U}), nullptr);
}

TEST(ConfigLayersTest, LayersAreNotModified) {
  auto base = layer_from(R"({"video": {"width": 800}})");
  genie::config::load_layers({base, layer_from(R"({"video": {"width": 1024, "height": 9}})")});
  auto* video = base->findField<bison::dynamic_ptr>("video"_key);
  ASSERT_TRUE(video && *video);
  EXPECT_EQ((*video)->get_as<int32_t>("width"_key, 0), 800);
  EXPECT_EQ((*video)->findField<int32_t>("height"_key), nullptr);
}

TEST(ConfigLayersTest, ReadFileOfMissingPathIsAnEmptyLayer) {
  auto missing = genie::config::read_file("/definitely/not/here/genie.json");
  genie::config::load_layers({layer_from(R"({"video": {"width": 640}})"), missing});
  EXPECT_EQ(genie::config::get_as<int32_t>("video.width", 0), 640);
}

TEST(ConfigTest, EveryLoadChangesTheRevision) {
  const uint64_t before = genie::config::revision();
  EXPECT_NE(before, 0u);
  genie::config::load("genie_config_test_no_such_file.json");
  EXPECT_NE(genie::config::revision(), before);
}
