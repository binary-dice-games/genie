// MIT License © 2026 Binary Dice Games
/// @file test_atlas_naming.cpp
/// @brief `"name_pattern"` and `"direction_names"` of an atlas's `.meta`
///        (spec/64_directional_sprites/DESIGN.md section 2.4).
#include "src/toolchains/atlas_naming.hpp"

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>

namespace toolchains = bdg::genie::toolchains;
using toolchains::atlas_channel;

namespace {

toolchains::atlas_naming naming(const std::string& fields) {
  return {bdg::bison::extensions::from_json("{" + fields + "}"), "hero"};
}

/// "<base>|<animation>|<frame>|<set>" of @p stem, or "" if nothing fits.
std::string read(const toolchains::atlas_naming& n, const std::string& stem) {
  const auto p = n.parse(stem);
  return p ? p->base_name + "|" + p->anim_name + "|" + std::to_string(p->frame) + "|" + p->direction_set : "";
}

} // namespace

TEST(AtlasNaming, WithoutFieldsTheConventionApplies) {
  for (const auto& n : {toolchains::atlas_naming{}, toolchains::atlas_naming{nullptr, "hero"}, naming("")}) {
    EXPECT_FALSE(n.has_pattern());
    EXPECT_EQ(read(n, "enemy_color_walk-down_03"), "enemy|walk-down|3|");
    EXPECT_EQ(read(n, "tree-left_color"), "tree-left||-1|");
    EXPECT_EQ(read(n, "tree"), "");
  }
}

TEST(AtlasNaming, TheConventionTakesOtherDirectionNames) {
  const auto n = naming(R"("direction_names": ["s", "se", "e", "ne", "n", "nw", "w", "sw"])");
  EXPECT_EQ(read(n, "enemy_color_walk-ne_03"), "enemy|walk-up-right|3|");
  EXPECT_EQ(read(n, "tree-S_color"), "tree-down||-1|");
  EXPECT_EQ(read(n, "crate_color"), "crate||-1|");
}

TEST(AtlasNaming, PatternsNameTheParts) {
  const auto n = naming(R"("name_pattern": "{name}_{animation}_{direction}_{frame}[_{channel}]")");
  EXPECT_EQ(read(n, "knight_walk_down-by-left_12"), "knight|walk-down-by-left|12|knight_walk");
  EXPECT_EQ(read(n, "knight_walk_RIGHT_0"), "knight|walk-right|0|knight_walk");
  EXPECT_EQ(n.parse("knight_walk_up_0")->channel, atlas_channel::Albedo);
  EXPECT_EQ(n.parse("knight_walk_up_0_Normal")->channel, atlas_channel::Normal);
  EXPECT_EQ(read(n, "knight_walk_0"), "");
  // The first part takes the least.
  EXPECT_EQ(read(n, "dark_knight_walk_up_0"), "dark|knight_walk-up|0|dark_knight_walk");
}

TEST(AtlasNaming, TheFirstPatternThatFitsCounts) {
  const auto n = naming(R"("name_pattern": ["{name}_{animation}_{frame}", "{name}[-{direction}]"])");
  EXPECT_EQ(read(n, "knight_walk_01"), "knight|walk|1|");
  EXPECT_EQ(read(n, "tree-up-left"), "tree-up-left||-1|tree");
  EXPECT_EQ(read(n, "crate"), "crate||-1|");
}

TEST(AtlasNaming, MissingNamesHaveDefaults) {
  const auto n = naming(R"("name_pattern": ["{animation} ({direction}).{frame}", "{direction}{frame}"])");
  EXPECT_EQ(read(n, "walk (up).7"), "hero|walk-up|7|hero_walk");
  EXPECT_EQ(read(n, "up07"), "hero|default-up|7|hero_default");
}

TEST(AtlasNaming, SixteenNumberedDirections) {
  // Numbered clockwise from up, so down is 8 and right 4.
  const auto n = naming(R"("name_pattern": "{name}_{direction}_{frame}", "direction_names":
      ["8", "7", "6", "5", "4", "3", "2", "1", "0", "15", "14", "13", "12", "11", "10", "9"])");
  EXPECT_EQ(read(n, "ship_0_1"), "ship|default-up|1|ship_default");
  EXPECT_EQ(read(n, "ship_7_1"), "ship|default-down-by-right|1|ship_default");
  EXPECT_EQ(read(n, "ship_15_1"), "ship|default-up-by-left|1|ship_default");
}

TEST(AtlasNaming, UnnamedDirectionsAreLeftOut) {
  // Four diagonals.
  const auto n =
      naming(R"("name_pattern": "{name}{direction}", "direction_names": ["", "SE", "", "NE", "", "NW", "", "SW"])");
  EXPECT_EQ(read(n, "treeSW"), "tree-down-left||-1|tree");
  EXPECT_EQ(read(n, "treeS"), "");
}

TEST(AtlasNaming, MalformedFieldsAreErrors) {
  for (const char* fields :
       {R"("name_pattern": "{name}_{pose}")",
        R"("name_pattern": "{name")",
        R"("name_pattern": "name}")",
        R"("name_pattern": "{name}[_{frame}")",
        R"("name_pattern": "{name}]")",
        R"("name_pattern": "{name}_{name}")",
        R"("name_pattern": "")",
        R"("name_pattern": [])",
        R"("name_pattern": 3)",
        R"("name_pattern": ["{name}", 3])",
        R"("direction_names": ["a", "b", "c"])",
        R"("direction_names": ["a", "b", "c", "A"])",
        R"("direction_names": ["", "", "", ""])",
        R"("direction_names": [0, 90, 180, 270])"})
    EXPECT_THROW(naming(fields), std::runtime_error) << fields;
}
