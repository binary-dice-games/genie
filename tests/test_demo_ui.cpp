// MIT License © 2026 Binary Dice Games
/**
 * @file test_demo_ui.cpp
 * @brief Screenshot tests of the demo's game UI menu (`scenes/ui.scene`,
 *        spec/44_game_ui PLAN step 13) on each native SDL3 backend:
 *
 *  - English at 16:9: the menu buttons are skinned from the `ui` atlas,
 *    their captions drawn, and the hint row shows keyboard prompt glyphs.
 *  - Japanese and pseudo-localization (`--lang`): the same captions draw
 *    with other glyphs (Japanese through the CJK font that `ja.fonts`
 *    swaps in), so the label pixels differ from English but are present.
 *  - 4:3: the canvas still centres the menu and anchors the hints to the
 *    bottom-left corner.
 *
 * A backend this environment cannot open is skipped (demo_screenshot.hpp).
 */
#include <gtest/gtest.h>

#define STB_IMAGE_IMPLEMENTATION
#include "demo_screenshot.hpp"

#include <cstdint>
#include <string>

namespace {

using demo_screenshot::image;
using demo_screenshot::render;

class DemoUiScreenshotTest : public ::testing::TestWithParam<const char*> {};

/// The skin's button fill: a saturated blue.
bool is_button_blue(const uint8_t* p) {
  return p[2] > 110 && p[2] > p[0] + 60 && p[2] > p[1] + 40;
}

/// Caption text and key caps: near white.
bool is_bright(const uint8_t* p) {
  return p[0] > 200 && p[1] > 200 && p[2] > 200;
}

int count(const image& img, int x0, int y0, int x1, int y1, bool (*pred)(const uint8_t*)) {
  int n = 0;
  for (int y = y0; y < y1; ++y)
    for (int x = x0; x < x1; ++x)
      n += pred(img.px(x, y)) ? 1 : 0;
  return n;
}

/// Pixels whose brightness class differs between two screenshots in a box.
int bright_diff(const image& a, const image& b, int x0, int y0, int x1, int y1) {
  int n = 0;
  for (int y = y0; y < y1; ++y)
    for (int x = x0; x < x1; ++x)
      n += is_bright(a.px(x, y)) != is_bright(b.px(x, y)) ? 1 : 0;
  return n;
}

// At 1280x720 the 640x360 reference canvas is drawn at 2x: the menu's four
// buttons span x 496..784, the first ("Play") y 314..350, the hint row's
// first key cap x 40..78, y 664..692.
constexpr int kButtonX0 = 500, kButtonX1 = 780;
constexpr int kPlayY0 = 316, kPlayY1 = 348;
constexpr int kMenuY0 = 316, kMenuY1 = 492;

} // namespace

TEST_P(DemoUiScreenshotTest, TitleMenuIsSkinnedWithCaptionsAndPromptGlyphs) {
  auto r = render(GetParam(), "ui", "--lang=en");
  if (!r.available)
    GTEST_SKIP() << r.why;
  const image& img = r.img;
  ASSERT_EQ(img.w, 1280);
  ASSERT_EQ(img.h, 720);
  const int area = (kButtonX1 - kButtonX0) * (kPlayY1 - kPlayY0);
  EXPECT_GT(count(img, kButtonX0, kPlayY0, kButtonX1, kPlayY1, is_button_blue), area / 2)
      << "the Play button is filled with the skin's blue";
  EXPECT_GT(count(img, kButtonX0, kPlayY0, kButtonX1, kPlayY1, is_bright), 20) << "its caption is drawn";
  EXPECT_GT(count(img, 20, 650, 100, 710, is_bright), 60) << "the Enter key cap of the hint row";
  EXPECT_LT(count(img, 20, 150, 100, 210, is_bright), 20) << "no key cap above the hint row";
}

TEST_P(DemoUiScreenshotTest, JapaneseAndPseudoLocalizationRedrawTheCaptions) {
  auto en = render(GetParam(), "ui", "--lang=en", "en");
  if (!en.available)
    GTEST_SKIP() << en.why;
  auto ja = render(GetParam(), "ui", "--lang=ja", "ja");
  auto qps = render(GetParam(), "ui", "--lang=qps", "qps");
  ASSERT_TRUE(ja.available && qps.available);
  for (const auto* r : {&ja, &qps}) {
    const char* lang = r == &ja ? "ja" : "qps";
    EXPECT_GT(count(r->img, kButtonX0, kPlayY0, kButtonX1, kPlayY1, is_bright), 20) << lang << ": caption drawn";
    EXPECT_GT(bright_diff(en.img, r->img, kButtonX0, kMenuY0, kButtonX1, kMenuY1), 100)
        << lang << ": the captions differ from English";
    const int area = (kButtonX1 - kButtonX0) * (kPlayY1 - kPlayY0);
    EXPECT_GT(count(r->img, kButtonX0, kPlayY0, kButtonX1, kPlayY1, is_button_blue), area / 2)
        << lang << ": the layout is unchanged";
  }
}

TEST_P(DemoUiScreenshotTest, FourByThreeKeepsTheMenuCentredAndHintsInTheCorner) {
  auto r = render(GetParam(), "ui", "--lang=en --width=960 --height=720", "4x3");
  if (!r.available)
    GTEST_SKIP() << r.why;
  const image& img = r.img;
  ASSERT_EQ(img.w, 960);
  // The menu is centred: a blue button run around the centre column, and as
  // much blue left of the centre as right of it.
  const int left = count(img, 300, 250, 480, 500, is_button_blue);
  const int right = count(img, 480, 250, 660, 500, is_button_blue);
  EXPECT_GT(left, 4000);
  EXPECT_NEAR(left, right, left / 10);
  EXPECT_GT(count(img, 0, 620, 140, 720, is_bright), 60) << "the hint row stays in the bottom-left corner";
}

INSTANTIATE_TEST_SUITE_P(NativeBackends, DemoUiScreenshotTest, ::testing::Values("sdl3_gpu", "sdl3_gl"),
                         [](const auto& info) { return std::string(info.param); });
