// MIT License © 2026 Binary Dice Games
//
// genie's glyph atlas and text layout (spec/34_post_processing/DESIGN.md
// section 3.8), on a real TTF (ImGui's bundled Cousine, a monospace font).
#include <gtest/gtest.h>

#include "src/render/text_layout.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>

namespace text = bdg::genie::text;

namespace {

std::shared_ptr<text::font_face> load_font(text::glyph_mode mode) {
  std::ifstream file(GENIE_TEST_FONT, std::ios::binary);
  std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  return text::font_face::load(std::move(bytes), mode);
}

float min_x(const std::vector<text::laid_glyph>& g) {
  float v = 1e9f;
  for (const auto& q : g)
    v = std::min(v, q.x0);
  return v;
}

float max_x(const std::vector<text::laid_glyph>& g) {
  float v = -1e9f;
  for (const auto& q : g)
    v = std::max(v, q.x1);
  return v;
}

/// Number of lines: glyph centres more than half a font size apart in y
/// start a new line.
size_t line_count(const std::vector<text::laid_glyph>& g, float font_size = 10.0f) {
  std::vector<float> ys;
  for (const auto& q : g)
    ys.push_back((q.y0 + q.y1) * 0.5f);
  std::sort(ys.begin(), ys.end());
  size_t lines = ys.empty() ? 0 : 1;
  for (size_t i = 1; i < ys.size(); ++i)
    if (ys[i] - ys[i - 1] > font_size * 0.5f)
      ++lines;
  return lines;
}

/// SDF quads extend past the glyph's box by the distance spread.
constexpr float kPad = text::kSdfSpread * 10.0f / text::kSdfPixels + 0.2f;

} // namespace

TEST(TextLayoutTest, DecodesUtf8AndReplacesInvalidBytes) {
  EXPECT_EQ(text::decode_utf8("A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80"),
      (std::vector<uint32_t>{'A', 0xE9, 0x20AC, 0x1F600}));
  EXPECT_EQ(text::decode_utf8("a\xFF" "b"), (std::vector<uint32_t>{'a', 0xFFFD, 'b'}));
  EXPECT_EQ(text::decode_utf8("\xC3"), (std::vector<uint32_t>{0xFFFD})); // truncated
}

TEST(TextLayoutTest, RejectsNonFonts) {
  EXPECT_EQ(text::font_face::load({1, 2, 3}, text::glyph_mode::sdf), nullptr);
  EXPECT_EQ(text::font_face::load(std::vector<uint8_t>(64, 0), text::glyph_mode::sdf), nullptr);
}

TEST(TextLayoutTest, OneLineHasOneQuadPerVisibleGlyphLeftToRight) {
  auto face = load_font(text::glyph_mode::sdf);
  ASSERT_NE(face, nullptr);
  text::layout_options o;
  o.font_size = 10.0f;
  const auto g = text::layout_text(*face, "AB CD", o);
  ASSERT_EQ(g.size(), 4u); // the space has no quad
  for (size_t i = 1; i < g.size(); ++i)
    EXPECT_GT(g[i].x0, g[i - 1].x0);
  EXPECT_EQ(line_count(g), 1u);
  // Glyph height scales with the font size.
  const float h10 = g[0].y1 - g[0].y0;
  o.font_size = 20.0f;
  const auto g2 = text::layout_text(*face, "AB CD", o);
  EXPECT_NEAR(g2[0].y1 - g2[0].y0, 2.0f * h10, 0.01f);
}

TEST(TextLayoutTest, NewlinesBreakAndWordsWrapAtTheBoxWidth) {
  auto face = load_font(text::glyph_mode::sdf);
  ASSERT_NE(face, nullptr);
  text::layout_options o;
  o.font_size = 10.0f;
  EXPECT_EQ(line_count(text::layout_text(*face, "AB\nCD", o)), 2u);

  o.box_width = 40.0f; // Cousine advances ~6 units per glyph at size 10
  const auto g = text::layout_text(*face, "ABCD EFGH IJKL", o);
  EXPECT_EQ(g.size(), 12u);
  EXPECT_EQ(line_count(g), 3u);
  EXPECT_GE(min_x(g), -20.0f - kPad);
  EXPECT_LE(max_x(g), 20.0f + kPad);

  // A word longer than the box breaks between glyphs.
  const auto long_word = text::layout_text(*face, "ABCDEFGHIJKL", o);
  EXPECT_EQ(long_word.size(), 12u);
  EXPECT_GE(line_count(long_word), 2u);
  EXPECT_LE(max_x(long_word), 20.0f + kPad);
}

TEST(TextLayoutTest, LinesBelowTheBoxAreDropped) {
  auto face = load_font(text::glyph_mode::sdf);
  ASSERT_NE(face, nullptr);
  text::layout_options o;
  o.font_size = 10.0f;
  o.box_width = 200.0f;
  o.box_height = 14.0f; // one line fits
  const auto g = text::layout_text(*face, "AB\nCD\nEF", o);
  EXPECT_EQ(g.size(), 2u);
  for (const auto& q : g)
    EXPECT_GE(q.y0, -7.0f - 0.01f); // starts at the box's top edge
}

TEST(TextLayoutTest, LinesAlignInTheBox) {
  auto face = load_font(text::glyph_mode::sdf);
  ASSERT_NE(face, nullptr);
  text::layout_options o;
  o.font_size = 10.0f;
  o.box_width = 100.0f;
  o.align = text::text_align::left;
  EXPECT_NEAR(min_x(text::layout_text(*face, "AB", o)), -50.0f, kPad + 1.0f);
  o.align = text::text_align::right;
  EXPECT_NEAR(max_x(text::layout_text(*face, "AB", o)), 50.0f, kPad + 1.0f);
  o.align = text::text_align::center;
  const auto c = text::layout_text(*face, "AB", o);
  EXPECT_NEAR(min_x(c) + max_x(c), 0.0f, 1.5f);
}

TEST(TextLayoutTest, SdfGlyphsAreRasterizedOnceIntoADirtyPage) {
  auto face = load_font(text::glyph_mode::sdf);
  ASSERT_NE(face, nullptr);
  const text::glyph& a = face->get('A', 12);
  ASSERT_TRUE(a.has_image);
  EXPECT_EQ(&face->get('A', 99), &a); // one raster size for SDF
  ASSERT_EQ(face->pages().size(), 1u);
  text::glyph_page& page = face->pages()[0];
  EXPECT_TRUE(page.dirty);
  // The glyph's border texel is outside the shape (< the 128 edge value);
  // the SDF spread pads every glyph.
  const int x = static_cast<int>(a.u0 * text::kPageSize);
  const int y = static_cast<int>(a.v0 * text::kPageSize);
  EXPECT_LT(page.rgba[(static_cast<size_t>(y) * text::kPageSize + x) * 4 + 3], 128);
  EXPECT_FALSE(face->get(' ', 12).has_image);
  EXPECT_GT(face->get(' ', 12).advance, 0.0f);
}

TEST(TextLayoutTest, BitmapGlyphsAreRasterizedPerPixelSize) {
  auto face = load_font(text::glyph_mode::bitmap);
  ASSERT_NE(face, nullptr);
  const text::glyph& small = face->get('A', 10);
  const text::glyph& big = face->get('A', 30);
  EXPECT_NE(&small, &big);
  EXPECT_GT(big.x1 - big.x0, small.x1 - small.x0);
  EXPECT_EQ(face->raster_size(12.4f), 12);
}
