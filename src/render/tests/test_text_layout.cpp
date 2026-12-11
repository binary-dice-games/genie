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

TEST(TextLayoutTest, BoxShorterThanALineKeepsTheFirstLine) {
  auto face = load_font(text::glyph_mode::sdf);
  ASSERT_NE(face, nullptr);
  text::layout_options o;
  o.font_size = 10.0f;
  o.box_width = 200.0f;
  o.box_height = 10.0f; // one font size: less than ascent + descent
  EXPECT_EQ(text::layout_text(*face, "AB\nCD", o).size(), 2u);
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

// ── Game UI text: alignment, overflow, fallbacks (spec/44_game_ui) ──

namespace {

float min_y(const std::vector<text::laid_glyph>& g) {
  float v = 1e9f;
  for (const auto& q : g)
    v = std::min(v, q.y0);
  return v;
}

float max_y(const std::vector<text::laid_glyph>& g) {
  float v = -1e9f;
  for (const auto& q : g)
    v = std::max(v, q.y1);
  return v;
}

std::shared_ptr<text::font_face> load_file(const char* path) {
  std::ifstream file(path, std::ios::binary);
  std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  return text::font_face::load(std::move(bytes), text::glyph_mode::sdf);
}

} // namespace

TEST(TextLayoutTest, VerticalAlignmentPlacesTheBlockInTheBox) {
  auto face = load_font(text::glyph_mode::sdf);
  ASSERT_NE(face, nullptr);
  text::layout_options o;
  o.font_size = 10.0f;
  o.box_width = 100.0f;
  o.box_height = 100.0f;
  o.valign = text::text_valign::top;
  const auto top = text::layout_text(*face, "AB", o);
  EXPECT_LT(min_y(top), -40.0f);
  o.valign = text::text_valign::bottom;
  const auto bottom = text::layout_text(*face, "AB", o);
  EXPECT_GT(max_y(bottom), 40.0f);
  o.valign = text::text_valign::middle;
  const auto middle = text::layout_text(*face, "AB", o);
  EXPECT_NEAR(min_y(middle) + max_y(middle), 0.0f, 6.0f);
}

TEST(TextLayoutTest, MeasureReportsWidestLineAndHeight) {
  auto face = load_font(text::glyph_mode::sdf);
  ASSERT_NE(face, nullptr);
  text::layout_options o;
  o.font_size = 10.0f;
  const auto one = text::measure_text(*face, "AB", o);
  const auto two = text::measure_text(*face, "AB\nABCD", o);
  EXPECT_GT(one.width, 0.0f);
  EXPECT_NEAR(two.width, one.width * 2.0f, 0.5f); // monospace
  EXPECT_GT(two.height, one.height * 1.5f);
  o.line_spacing = 2.0f;
  EXPECT_GT(text::measure_text(*face, "AB\nAB", o).height, two.height * 1.3f);
}

TEST(TextLayoutTest, ClipDoesNotWrapAndDropsGlyphsPastTheBox) {
  auto face = load_font(text::glyph_mode::sdf);
  ASSERT_NE(face, nullptr);
  text::layout_options o;
  o.font_size = 10.0f;
  o.box_width = 20.0f;
  o.overflow = text::text_overflow::clip;
  text::layout_result r;
  const auto g = text::layout_text(*face, "ABCDEFGHIJ", o, &r);
  EXPECT_EQ(line_count(g), 1u);
  EXPECT_LT(g.size(), 10u);
  EXPECT_TRUE(r.truncated);
}

TEST(TextLayoutTest, EllipsisEndsTheLastLineThatFits) {
  auto face = load_font(text::glyph_mode::sdf);
  ASSERT_NE(face, nullptr);
  text::layout_options o;
  o.font_size = 10.0f;
  o.box_width = 60.0f;
  o.box_height = 14.0f; // one line
  o.overflow = text::text_overflow::ellipsis;
  text::layout_result r;
  const auto g = text::layout_text(*face, "AAAA BBBB CCCC", o, &r);
  EXPECT_TRUE(r.truncated);
  EXPECT_EQ(line_count(g), 1u);
  EXPECT_LE(max_x(g), 30.0f + kPad);
  // The ellipsis replaces the end of the line wrapping alone would draw.
  o.overflow = text::text_overflow::wrap;
  text::layout_result plain_result;
  const auto plain = text::layout_text(*face, "AAAA BBBB CCCC", o, &plain_result);
  ASSERT_FALSE(plain.empty());
  EXPECT_FALSE(g.back().u0 == plain.back().u0 && g.back().v0 == plain.back().v0); // last glyph differs
}

TEST(TextLayoutTest, ShrinkReducesTheSizeUntilTheTextFits) {
  auto face = load_font(text::glyph_mode::sdf);
  ASSERT_NE(face, nullptr);
  text::layout_options o;
  o.font_size = 10.0f;
  o.box_width = 200.0f;
  o.box_height = 14.0f;
  o.min_font_size = 2.0f;
  o.overflow = text::text_overflow::shrink;
  text::layout_result r;
  const auto g = text::layout_text(*face, "AB\nCD", o, &r);
  EXPECT_LT(r.font_size, 10.0f);
  EXPECT_GE(r.font_size, 2.0f);
  EXPECT_EQ(g.size(), 4u);
  EXPECT_LE(r.height, 14.0f + 1e-3f);
}

TEST(TextLayoutTest, OverflowKeepsEveryLine) {
  auto face = load_font(text::glyph_mode::sdf);
  ASSERT_NE(face, nullptr);
  text::layout_options o;
  o.font_size = 10.0f;
  o.box_width = 200.0f;
  o.box_height = 14.0f;
  o.overflow = text::text_overflow::overflow;
  EXPECT_EQ(text::layout_text(*face, "AB\nCD\nEF", o).size(), 6u);
}

TEST(TextLayoutTest, CjkBreaksBetweenIdeographsButNotBeforeClosingPunctuation) {
  EXPECT_FALSE(text::can_break_between('a', 'b'));
  EXPECT_TRUE(text::can_break_between(0x65E5, 0x672C));  // 日本
  EXPECT_FALSE(text::can_break_between(0x672C, 0x3002)); // 本。
  EXPECT_FALSE(text::can_break_between(0x300C, 0x65E5)); // 「日
  EXPECT_TRUE(text::can_break_between(0x3002, 0x65E5));  // 。日
}

TEST(TextLayoutTest, MissingGlyphsComeFromFallbackFaces) {
  auto face = load_font(text::glyph_mode::sdf);
  auto fallback = load_file(GENIE_TEST_FALLBACK_FONT);
  ASSERT_NE(face, nullptr);
  ASSERT_NE(fallback, nullptr);
  EXPECT_TRUE(face->has_glyph('A'));
  uint32_t missing = 0;
  for (uint32_t cp = 0x100; cp < 0x3000 && !missing; ++cp)
    if (!face->has_glyph(cp) && fallback->has_glyph(cp) && fallback->get(cp, 16).has_image)
      missing = cp;
  if (!missing)
    GTEST_SKIP() << "no codepoint the fallback has and the primary lacks";
  const float before = face->get(missing, 16).advance;
  face->set_fallbacks({fallback});
  const text::glyph& g = face->get(missing, 16);
  EXPECT_TRUE(g.has_image);
  EXPECT_NEAR(g.advance, fallback->get(missing, 16).advance, 1e-3f);
  (void)before;
}
