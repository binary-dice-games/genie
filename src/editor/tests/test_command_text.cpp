// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/command_text.hpp"
#include "src/server/genie_registry.hpp"

#include <string>
#include <vector>

using namespace bdg::bison;
namespace genie = bdg::genie;

namespace {

struct CommandText : public ::testing::Test {
  static void SetUpTestSuite() {
    genie::register_engine_classes();
  }
};

} // namespace

TEST_F(CommandText, FloatsTrimTrailingZeros) {
  EXPECT_EQ(genie::format_value(field{96.0f}), "96");
  EXPECT_EQ(genie::format_value(field{0.5f}), "0.5");
  EXPECT_EQ(genie::format_value(field{1.33333f}), "1.333");
  EXPECT_EQ(genie::format_value(field{-0.0001f}), "0");
}

TEST_F(CommandText, Vec2AndColorAsTuples) {
  EXPECT_EQ(genie::format_value(field{std::vector<float>{120.0f, 48.0f}}), "(120, 48)");
  EXPECT_EQ(genie::format_value(field{std::vector<float>{1.0f, 0.5f, 0.0f, 1.0f}}), "(1, 0.5, 0, 1)");
}

TEST_F(CommandText, BoolsAsOnOffAndIntsAsIs) {
  EXPECT_EQ(genie::format_value(field{true}), "on");
  EXPECT_EQ(genie::format_value(field{false}), "off");
  EXPECT_EQ(genie::format_value(field{int32_t{-7}}), "-7");
}

TEST_F(CommandText, StringsQuotedAndEllipsized) {
  EXPECT_EQ(genie::format_value(field{std::string{"Torch"}}), "\"Torch\"");
  const std::string text = genie::format_value(field{std::string(100, 'a')});
  EXPECT_EQ(text.size(), genie::kMaxValueText + 2);
  EXPECT_EQ(text.substr(text.size() - 4), "...\"");
}

TEST_F(CommandText, AtlasReferenceShowsImageName) {
  EXPECT_EQ(genie::format_value(field{std::string{"atlases/hero.png#hero_idle"}}), "\"hero_idle\"");
}

TEST_F(CommandText, ObjectsAsBraces) {
  dynamic_ptr child = dynamic::create_instance("genie"_key, "PoseComponent"_key);
  EXPECT_EQ(genie::format_value(field{child}), "{...}");
}

TEST_F(CommandText, HumanizeSnakeCase) {
  EXPECT_EQ(genie::humanize_key("move_speed"), "Move Speed");
  EXPECT_EQ(genie::humanize_key("x"), "X");
  EXPECT_EQ(genie::humanize_key("_hidden_"), "Hidden");
}

TEST_F(CommandText, EllipsizeKeepsUtf8Whole) {
  EXPECT_EQ(genie::ellipsize("short", 10), "short");
  EXPECT_EQ(genie::ellipsize("abcdefghij", 6), "abc...");
  // "\xC3\xA9" is one character ("e" with an accent): never split it.
  const std::string cut = genie::ellipsize("ab\xC3\xA9xyz", 6);
  EXPECT_EQ(cut, "ab...");
}

TEST_F(CommandText, FieldLabelPrefersDisplayName) {
  auto pose = dynamic::create_instance("genie"_key, "PoseComponent"_key);
  ASSERT_TRUE(pose);
  EXPECT_EQ(genie::field_label(*pose, "position"_key), "Position");
  register_key_name(hash("move_speed"), "move_speed");
  EXPECT_EQ(genie::field_label(*pose, bdg::bison::key_t{"move_speed"}), "Move Speed");
}

TEST_F(CommandText, ClassLabelDropsComponentSuffix) {
  EXPECT_EQ(genie::class_label("genie"_key, "PoseComponent"_key), "Pose");
  EXPECT_EQ(genie::class_label("genie"_key, "LightComponent"_key), "Light");
}

TEST_F(CommandText, FileNameOf) {
  EXPECT_EQ(genie::file_name_of("textures/hero.atlas"), "hero.atlas");
  EXPECT_EQ(genie::file_name_of("hero.mat"), "hero.mat");
}
