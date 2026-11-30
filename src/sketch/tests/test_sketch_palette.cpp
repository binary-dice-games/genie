// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/sketch/sketch_palette.hpp"

using namespace bdg::genie;

TEST(SketchPaletteTest, PaletteNamesMapBackToThemselves) {
  for (const auto& s : sketch_palette())
    EXPECT_EQ(sketch_color_name(s.color), s.name);
}

TEST(SketchPaletteTest, OffPaletteColorsMapToNearest) {
  EXPECT_EQ(sketch_color_name({0.1f, 0.4f, 0.9f, 1.0f}), "blue");
  EXPECT_EQ(sketch_color_name({0.9f, 0.1f, 0.1f, 1.0f}), "red");
  EXPECT_EQ(sketch_color_name({0.0f, 0.0f, 0.0f, 1.0f}), "black");
  EXPECT_EQ(sketch_color_name({1.0f, 0.0f, 0.0f, 0.0f}), "none");
}

TEST(SketchPaletteTest, HexRoundTrip) {
  color4 c;
  ASSERT_TRUE(sketch_parse_hex("#d9382b", c));
  EXPECT_EQ(sketch_color_hex(c), "#d9382b");
  ASSERT_TRUE(sketch_parse_hex("#f00", c));
  EXPECT_FLOAT_EQ(c.r, 1.0f);
  ASSERT_TRUE(sketch_parse_hex("#00ff0080", c));
  EXPECT_EQ(sketch_color_hex(c), "#00ff0080");
  EXPECT_FALSE(sketch_parse_hex("d9382b", c));
  EXPECT_FALSE(sketch_parse_hex("#12345", c));
  EXPECT_FALSE(sketch_parse_hex("#gg0000", c));
}

TEST(SketchPaletteTest, ByNameIsCaseInsensitive) {
  color4 c;
  ASSERT_TRUE(sketch_color_by_name("Blue", c));
  EXPECT_EQ(sketch_color_name(c), "blue");
  EXPECT_FALSE(sketch_color_by_name("chartreuse", c));
}
