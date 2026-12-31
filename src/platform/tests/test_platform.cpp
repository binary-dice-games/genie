// MIT License © 2026 Binary Dice Games
// Platform tags, --platform and the settings groups they pick
// (docs/platforms.md).
#include <gtest/gtest.h>

#include "src/config/config.hpp"
#include "src/platform/platform.hpp"

#include <stdexcept>
#include <string>
#include <vector>

namespace config = bdg::genie::config;
namespace platform = bdg::genie::platform;
namespace bison = bdg::bison;

using tags = std::vector<std::string>;

namespace {

platform::info desktop() {
  platform::info out;
  out.os = "windows";
  out.quality = "high";
  out.cpu_cores = 16;
  out.memory_mb = 32000;
  return out;
}

platform::info phone_browser() {
  platform::info out;
  out.os = "browser";
  out.mobile = out.touch = true;
  out.quality = "medium";
  return out;
}

} // namespace

// ── Tags ─────────────────────────────────────────────────────────────────────

TEST(PlatformTest, TagsGoFromGeneralToSpecific) {
  EXPECT_EQ(desktop().tags(), (tags{"desktop", "windows", "high"}));
  EXPECT_EQ(phone_browser().tags(), (tags{"mobile", "browser", "touch", "medium"}));
  EXPECT_TRUE(phone_browser().has("touch"));
  EXPECT_FALSE(phone_browser().has("desktop"));
}

TEST(PlatformTest, DetectedTagsExist) {
  const platform::info machine = platform::detect();
  for (const std::string& tag : machine.tags())
    EXPECT_TRUE(platform::is_tag(tag)) << tag;
  EXPECT_FALSE(machine.simulated);
}

TEST(PlatformTest, QualityFollowsCoresAndMemory) {
  platform::info machine = desktop();
  EXPECT_EQ(platform::estimate_quality(machine), "high");
  machine.cpu_cores = 4;
  EXPECT_EQ(platform::estimate_quality(machine), "medium");
  machine.cpu_cores = 2;
  EXPECT_EQ(platform::estimate_quality(machine), "low");
  machine = desktop();
  machine.memory_mb = 3000;
  EXPECT_EQ(platform::estimate_quality(machine), "low");
  // Unknown numbers (0) say nothing.
  machine.cpu_cores = machine.memory_mb = 0;
  EXPECT_EQ(platform::estimate_quality(machine), "high");
  machine.mobile = true;
  EXPECT_EQ(platform::estimate_quality(machine), "medium");
}

// ── --platform ───────────────────────────────────────────────────────────────

TEST(PlatformTest, SimulatedTagsReplaceTheMachines) {
  EXPECT_EQ(platform::with_tags(desktop(), ""), desktop());
  EXPECT_EQ(platform::with_tags(desktop(), "android").tags(), (tags{"mobile", "android", "touch", "medium"}));
  EXPECT_EQ(platform::with_tags(desktop(), "browser, mobile,low").tags(), (tags{"mobile", "browser", "touch", "low"}));
  EXPECT_EQ(platform::with_tags(desktop(), "mobile,browser").tags(), (tags{"mobile", "browser", "touch", "medium"}));
  EXPECT_EQ(platform::with_tags(desktop(), "mobile").tags(), (tags{"mobile", "android", "touch", "medium"}));
  EXPECT_EQ(platform::with_tags(desktop(), "browser").tags(), (tags{"desktop", "browser", "high"}));
  EXPECT_EQ(platform::with_tags(desktop(), "low").tags(), (tags{"desktop", "windows", "low"}));
  EXPECT_EQ(platform::with_tags(phone_browser(), "desktop").tags(), (tags{"desktop", "browser", "medium"}));
  EXPECT_TRUE(platform::with_tags(desktop(), "android").simulated);
}

TEST(PlatformTest, WrongTagsAreErrors) {
  EXPECT_THROW(platform::with_tags(desktop(), "phone"), std::runtime_error);
  EXPECT_THROW(platform::with_tags(desktop(), "low,high"), std::runtime_error);
  EXPECT_THROW(platform::with_tags(desktop(), "windows,linux"), std::runtime_error);
  EXPECT_THROW(platform::with_tags(desktop(), "ios,desktop"), std::runtime_error);
  EXPECT_THROW(platform::with_tags(desktop(), "windows,mobile"), std::runtime_error);
}

// ── Settings ─────────────────────────────────────────────────────────────────

TEST(PlatformTest, MoreSpecificGroupsWin) {
  const auto settings = bison::extensions::from_json(R"({"render": {"fps": 60, "shadow_quality": "soft"}})");
  const auto groups = bison::extensions::from_json(R"({
    "low": {"render": {"shadow_quality": "off"}},
    "browser": {"render": {"fps": 50}},
    "mobile": {"render": {"fps": 30, "shadow_quality": "hard"}},
    "windows": {"render": {"fps": 240}}
  })");
  auto load = [&](const platform::info& p) {
    std::vector<bison::dynamic_ptr> layers{settings};
    for (const auto& layer : platform::settings_layers(groups, p))
      layers.push_back(layer);
    config::load_layers(layers);
  };
  load(platform::with_tags(phone_browser(), "low"));
  EXPECT_EQ(config::get_as<int32_t>("render.fps"), 50);
  EXPECT_EQ(config::get_as<std::string>("render.shadow_quality"), "off");
  load(phone_browser());
  EXPECT_EQ(config::get_as<std::string>("render.shadow_quality"), "hard");
  load(desktop());
  EXPECT_EQ(config::get_as<int32_t>("render.fps"), 240);
  EXPECT_EQ(config::get_as<std::string>("render.shadow_quality"), "soft");
  EXPECT_TRUE(platform::settings_layers({}, desktop()).empty());
}
