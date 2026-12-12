// MIT License © 2026 Binary Dice Games
/**
 * @file test_settings_store.cpp
 * @brief settings_store (spec/44_game_ui/DESIGN.md section 8.2).
 */
#include <gtest/gtest.h>

#include "src/persistence/settings_store.hpp"
#include "src/server/genie_registry.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

using namespace bdg::bison;
namespace genie = bdg::genie;

namespace {

class SettingsStoreTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    dir_ = std::filesystem::temp_directory_path() /
        ("genie_settings_" + std::string{::testing::UnitTest::GetInstance()->current_test_info()->name()} + "_" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    file_ = dir_ / "saves" / "settings.json";
  }
  void TearDown() override {
    std::error_code ec;
    std::filesystem::remove_all(dir_, ec);
  }

  std::filesystem::path dir_;
  std::filesystem::path file_;
};

} // namespace

TEST_F(SettingsStoreTest, SetNormalizesAndReportsChanges) {
  auto store = genie::settings_store::instantiate(file_);
  EXPECT_FALSE(store->get("audio.music_volume").has_value());
  const auto v0 = store->version();
  EXPECT_TRUE(store->set("audio.music_volume", field{0.5f}));
  EXPECT_FALSE(store->set("audio.music_volume", field{0.5f})) << "same value: no change";
  EXPECT_GT(store->version(), v0);
  EXPECT_TRUE(store->set("ui.name", field{"Ada"_rkey}));
  EXPECT_EQ(store->get("ui.name")->get_as<std::string>(), "Ada") << "keys store as their name";
  EXPECT_THROW(store->set("", field{true}), std::invalid_argument);
  EXPECT_THROW(store->set("x", field{std::vector<float>{1.0f}}), std::invalid_argument);
  EXPECT_EQ(store->keys(), (std::vector<std::string>{"audio.music_volume", "ui.name"}));
}

TEST_F(SettingsStoreTest, UnsetKeysReadTheDefaultProviderWithoutStoringIt) {
  auto store = genie::settings_store::instantiate(file_);
  float bus = 0.8f;
  store->set_default_provider([&](const std::string& key) -> std::optional<field> {
    if (key == "audio.music_volume")
      return field{bus};
    return std::nullopt;
  });
  std::vector<std::string> applied;
  store->set_applier([&](const std::string& key, const field&) { applied.push_back(key); });
  EXPECT_FLOAT_EQ(store->get("audio.music_volume")->get_as<float>(), 0.8f);
  bus = 0.6f;
  EXPECT_FLOAT_EQ(store->get("audio.music_volume")->get_as<float>(), 0.6f) << "read live, not cached";
  EXPECT_FALSE(store->has("audio.music_volume"));
  EXPECT_FALSE(store->get("player.name").has_value());
  EXPECT_TRUE(store->keys().empty());
  store->apply_pending(std::chrono::milliseconds(0));
  EXPECT_TRUE(applied.empty()) << "defaults are not applied";
  EXPECT_FALSE(std::filesystem::exists(file_)) << "nor written";

  EXPECT_TRUE(store->set("audio.music_volume", field{0.25f}));
  EXPECT_TRUE(store->has("audio.music_volume"));
  EXPECT_FLOAT_EQ(store->get("audio.music_volume")->get_as<float>(), 0.25f) << "a stored value wins";
}

TEST_F(SettingsStoreTest, ApplierRunsOnceForEachPendingKey) {
  auto store = genie::settings_store::instantiate(file_);
  std::vector<std::pair<std::string, float>> applied;
  store->set_applier([&](const std::string& key, const field& value) {
    applied.emplace_back(key, value.get_as<float>());
  });
  store->set("audio.sfx_volume", field{0.2f});
  store->set("audio.sfx_volume", field{0.3f});
  store->apply_pending(std::chrono::hours(1));
  ASSERT_EQ(applied.size(), 1u);
  EXPECT_EQ(applied[0].first, "audio.sfx_volume");
  EXPECT_FLOAT_EQ(applied[0].second, 0.3f);
  store->apply_pending(std::chrono::hours(1));
  EXPECT_EQ(applied.size(), 1u) << "nothing pending";
  EXPECT_FALSE(std::filesystem::exists(file_)) << "not written before the delay";
}

TEST_F(SettingsStoreTest, WritesAfterTheDelayAndReloadsEveryType) {
  {
    auto store = genie::settings_store::instantiate(file_);
    store->set("video.vsync", field{true});
    store->set("ui.scale", field{1.25f});
    store->set("game.difficulty", field{int32_t{2}});
    store->set("locale.language", field{std::string{"es"}});
    store->apply_pending(std::chrono::milliseconds(0));
    ASSERT_TRUE(std::filesystem::exists(file_));
  }
  auto store = genie::settings_store::instantiate(file_);
  std::vector<std::string> applied;
  store->set_applier([&](const std::string& key, const field&) { applied.push_back(key); });
  store->load();
  EXPECT_TRUE(store->get("video.vsync")->get_as<bool>());
  EXPECT_FLOAT_EQ(store->get("ui.scale")->get_as<float>(), 1.25f);
  EXPECT_TRUE(store->get("game.difficulty")->is<int32_t>());
  EXPECT_EQ(store->get("locale.language")->get_as<std::string>(), "es");
  store->apply_pending();
  EXPECT_EQ(applied.size(), 4u) << "loaded settings are applied at start";
}

TEST_F(SettingsStoreTest, MalformedFileLeavesDefaults) {
  std::filesystem::create_directories(file_.parent_path());
  std::ofstream(file_) << "[1, 2";
  auto store = genie::settings_store::instantiate(file_);
  store->load();
  EXPECT_TRUE(store->keys().empty());
}

TEST_F(SettingsStoreTest, ScriptMethodsUseJson) {
  auto store = genie::settings_store::instantiate({});
  dynamic args;
  args["key"_key] = std::string{"audio.master_volume"};
  args["value"_key] = std::string{"0.75"};
  EXPECT_TRUE(store->call("set_json"_key, args).get_as<bool>("value"_key, false));
  EXPECT_FLOAT_EQ(store->get("audio.master_volume")->get_as<float>(), 0.75f);
  EXPECT_EQ(store->call("get_json"_key, args).get_as<std::string>("value"_key, ""), "0.75");
  args["key"_key] = std::string{"missing"};
  EXPECT_EQ(store->call("get_json"_key, args).get_as<std::string>("value"_key, ""), "null");
  EXPECT_EQ(store->call("keys_json"_key, args).get_as<std::string>("value"_key, ""), "[\"audio.master_volume\"]");
}
