// MIT License © 2026 Binary Dice Games
/**
 * @file test_demo_lighting.cpp
 * @brief Screenshot regression tests of the demo project
 *        (spec/26_genie_app_and_demos DESIGN.md section 7): the real `genie`
 *        app renders a demo scene in game mode for a few frames on each
 *        native SDL3 backend and saves its last frame (`--exit_after_frames`,
 *        `--screenshot`); the test checks properties of the pixels.
 *
 *  - Lighting scene (night): ground in a torch's light is much brighter than
 *    an unlit corner, and the emissive crystals keep their bright albedo.
 *  - Hex tilemap scene: the map is drawn at its object's position, lakes
 *    painted by terrain group.
 *  - Persistence scene: gems drawn, the global Purse script's HUD line.
 *  - Game UI scene: nine-slice panels keep native borders, a frame's centre
 *    is empty, radial and horizontal fills cover their share.
 *  - Sprites scene: with `pixel_snap` at 2x, texels land on whole 2x2
 *    screen-pixel blocks -- nearest sampling, no interpolated colours.
 *
 * A backend this environment cannot open makes the app exit with code 4;
 * that case is skipped. Set GENIE_DEMO_SCREENSHOT_DIR to keep the PNGs.
 */
#include <gtest/gtest.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct image {
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;
  const uint8_t* px(int x, int y) const { return &rgba[(static_cast<size_t>(y) * w + x) * 4]; }
  /// Mean luminance over a box.
  double mean(int x0, int y0, int x1, int y1) const {
    double sum = 0;
    int n = 0;
    for (int y = y0; y < y1; ++y)
      for (int x = x0; x < x1; ++x, ++n) {
        const uint8_t* p = px(x, y);
        sum += 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
      }
    return n ? sum / n : 0.0;
  }
};

struct render_result {
  bool available = false;
  std::string why;
  image img;
};

/// Runs the genie app on @p scene with @p renderer and loads its screenshot.
render_result render(const std::string& renderer, const std::string& scene) {
  render_result r;
  // Parameterized test names contain '/': keep them out of the file name.
  std::string test_name = ::testing::UnitTest::GetInstance()->current_test_info()->name();
  std::replace(test_name.begin(), test_name.end(), '/', '_');
  fs::path out = fs::temp_directory_path() / ("genie_demo_" + renderer + "_" + scene + "_" + test_name + ".png");
  if (const char* dir = std::getenv("GENIE_DEMO_SCREENSHOT_DIR"))
    out = fs::path(dir) / (renderer + "_" + scene + ".png");
  fs::remove(out);
#ifdef _WIN32
  // cmd.exe has no `VAR=value cmd` prefix: set the environment directly.
  if (!std::getenv("SDL_VIDEODRIVER")) _putenv_s("SDL_VIDEODRIVER", "offscreen");
  _putenv_s("SDL_AUDIODRIVER", "dummy");
  // The outer quotes keep cmd.exe from stripping the inner ones.
  const std::string env_prefix = "\"";
  const std::string env_suffix = "\"";
  const std::string null_dev = "NUL";
#else
  const std::string env_prefix = "SDL_VIDEODRIVER=${SDL_VIDEODRIVER:-offscreen} SDL_AUDIODRIVER=dummy ";
  const std::string env_suffix;
  const std::string null_dev = "/dev/null";
#endif
  const std::string cmd = env_prefix + "\"" + std::string(GENIE_APP) + "\" --project=\"" +
      GENIE_DEMO_PROJECT_DIR + "\" --mode=game --renderer=" + renderer + " --scene=scenes/" + scene +
      ".scene --exit_after_frames=45 --rebake=false --screenshot=\"" + out.string() + "\" > " + null_dev +
      " 2>&1" + env_suffix;
  int status = std::system(cmd.c_str());
#ifdef _WIN32
  int code = status;
#else
  int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
  if (code == 4) {
    r.why = renderer + " unavailable here (exit 4)";
    return r;
  }
  // Any other failure (a crash, e.g. a shader that fails to compile) is a
  // test failure, not an unavailable backend.
  EXPECT_EQ(code, 0) << renderer << " exited with " << code;
  if (!fs::exists(out)) {
    ADD_FAILURE() << renderer << " wrote no screenshot (exit " << code << ")";
    r.why = "no screenshot";
    return r;
  }
  int comp = 0;
  unsigned char* data = stbi_load(out.string().c_str(), &r.img.w, &r.img.h, &comp, 4);
  if (!data) {
    r.why = "screenshot did not decode";
    return r;
  }
  r.img.rgba.assign(data, data + static_cast<size_t>(r.img.w) * r.img.h * 4);
  stbi_image_free(data);
  r.available = true;
  if (!std::getenv("GENIE_DEMO_SCREENSHOT_DIR"))
    fs::remove(out);
  return r;
}

class DemoScreenshotTest : public ::testing::TestWithParam<const char*> {};

/// World (wx, wy) -> screen pixel for the scenes' default camera: centred at
/// the origin, 2x on a 1280x720 window.
int sx(float wx) { return static_cast<int>(640 + wx * 2); }
int sy(float wy) { return static_cast<int>(360 + wy * 2); }

} // namespace

TEST_P(DemoScreenshotTest, LightingSceneIsLitByItsLightsAndEmissiveCrystalsGlow) {
  auto r = render(GetParam(), "lighting");
  if (!r.available)
    GTEST_SKIP() << r.why;
  ASSERT_EQ(r.img.w, 1280);
  ASSERT_EQ(r.img.h, 720);
  // Ground just below the north-east torch (150, -40) vs a corner of the
  // night far from every light.
  const double torch = r.img.mean(sx(155), sy(-12), sx(175), sy(8));
  const double corner = r.img.mean(sx(250), sy(-120), sx(300), sy(-100));
  EXPECT_GT(torch, 1.8 * corner) << "torch " << torch << " corner " << corner;
  // The west crystal (-260, 40) is emissive: bright cyan even at night. Its
  // own light stands behind it (farther up than its base), so it does not
  // light the crystal: emission (0.6 x its albedo's blue, 241) plus the
  // night's ambient and moonlight gives ~190, while the same crystal without
  // emission would stay under ~120.
  int brightest_blue = 0;
  for (int y = sy(25); y < sy(55); ++y)
    for (int x = sx(-266); x < sx(-254); ++x)
      brightest_blue = std::max<int>(brightest_blue, r.img.px(x, y)[2]);
  EXPECT_GT(brightest_blue, 170);
}

TEST_P(DemoScreenshotTest, SpritesSceneSamplesNearestOnWholePixelBlocks) {
  auto r = render(GetParam(), "sprites");
  if (!r.available)
    GTEST_SKIP() << r.why;
  // A patch of grass west of the square: every texel covers a 2x2 block.
  int best = 0, total = 0;
  for (int parity = 0; parity < 2; ++parity) {
    int uniform = 0;
    total = 0;
    for (int y = 300 + parity; y + 1 < 400; y += 2)
      for (int x = 100 + parity; x + 1 < 236; x += 2, ++total) {
        const uint8_t* a = r.img.px(x, y);
        bool same = true;
        for (auto [dx, dy] : {std::pair{1, 0}, std::pair{0, 1}, std::pair{1, 1}}) {
          const uint8_t* b = r.img.px(x + dx, y + dy);
          same = same && a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
        }
        uniform += same;
      }
    best = std::max(best, uniform);
  }
  EXPECT_GT(best, total * 95 / 100) << best << " of " << total << " 2x2 blocks uniform";
}

TEST_P(DemoScreenshotTest, ParticlesSceneShowsTheCampfireFlames) {
  // spec/28_unified_deferred_rendering step 6: particles are drawn in the
  // geometry pass, blended at their emitter's sort position. The campfire
  // (-150, 40) flames are emissive particles rising above it: deep orange.
  auto r = render(GetParam(), "particles");
  if (!r.available)
    GTEST_SKIP() << r.why;
  ASSERT_EQ(r.img.w, 1280);
  ASSERT_EQ(r.img.h, 720);
  int orange = 0;
  for (int y = sy(-15); y < sy(40); ++y)
    for (int x = sx(-165); x < sx(-130); ++x) {
      const uint8_t* p = r.img.px(x, y);
      orange += p[0] > 200 && p[1] < 140 && p[2] < 90;
    }
  EXPECT_GT(orange, 300) << orange << " deep orange pixels above the campfire";
}

TEST_P(DemoScreenshotTest, HexTilemapSceneDrawsAtItsObjectWithLakes) {
  // spec/30_tilemaps: the hex map's object sits at (-312, -150); a map
  // drawn at the origin instead (its component_owner unset after loading)
  // would leave the top-left quarter empty. Grass there, water in the big
  // lake around (130, 50).
  auto r = render(GetParam(), "tilemap_hex");
  if (!r.available)
    GTEST_SKIP() << r.why;
  ASSERT_EQ(r.img.w, 1280);
  ASSERT_EQ(r.img.h, 720);
  auto count = [&](float x0, float y0, float x1, float y1, auto pred) {
    int n = 0;
    for (int y = sy(y0); y < sy(y1); ++y)
      for (int x = sx(x0); x < sx(x1); ++x)
        n += pred(r.img.px(x, y));
    return n;
  };
  const int area = (sx(-150) - sx(-250)) * (sy(-60) - sy(-120));
  int green = count(-250, -120, -150, -60, [](const uint8_t* p) { return p[1] > p[0] + 20 && p[1] > p[2] + 20; });
  EXPECT_GT(green, area / 2) << green << " grass pixels in the top-left quarter";
  int blue = count(110, 30, 150, 70, [](const uint8_t* p) { return p[2] > p[0] + 60 && p[2] > p[1]; });
  EXPECT_GT(blue, (sx(150) - sx(110)) * (sy(70) - sy(30)) / 2) << blue << " water pixels in the lake";
}

// spec/33_2d_shadows section 5.3: the wall-shadows demo's Upright wall
// tilemap casts shadows across its courtyard floor. The sun circles, so the
// check does not depend on its direction: walls surround the courtyard, so
// some of its dirt is always shadowed (about 9% at the first second), much
// darker than the lit dirt around it (a lit patch has none that dark).
TEST_P(DemoScreenshotTest, WallShadowsSceneDarkensPartOfTheCourtyardFloor) {
  auto r = render(GetParam(), "tilemap_shadows");
  if (!r.available)
    GTEST_SKIP() << r.why;
  ASSERT_EQ(r.img.w, 1280);
  ASSERT_EQ(r.img.h, 720);
  // The courtyard on screen (the camera follows the hero standing in it).
  std::vector<double> dirt;
  for (int y = 40; y < 430; ++y)
    for (int x = 420; x < 1090; ++x) {
      const uint8_t* p = r.img.px(x, y);
      if (p[0] > p[1] && p[1] > p[2] && p[0] > p[2] + 15)
        dirt.push_back(0.3 * p[0] + 0.59 * p[1] + 0.11 * p[2]);
    }
  ASSERT_GT(dirt.size(), 100000u) << "the courtyard is not on screen";
  std::vector<double> sorted = dirt;
  std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
  const double median = sorted[sorted.size() / 2];
  const auto dark = std::count_if(dirt.begin(), dirt.end(), [&](double l) { return l < 0.6 * median; });
  EXPECT_GT(dark, static_cast<long>(dirt.size() / 33))
      << dark << " of " << dirt.size() << " courtyard pixels in shadow (median luminance " << median << ")";
}

// spec/43_persistence: the saving & loading demo draws its gems (the saved
// "Dynamic" subtree), and the purse line, written every frame by the
// Purse script running in the global tree, is on screen.
TEST_P(DemoScreenshotTest, PersistenceSceneShowsGemsAndTheGlobalPurse) {
  auto r = render(GetParam(), "persistence");
  if (!r.available)
    GTEST_SKIP() << r.why;
  ASSERT_EQ(r.img.w, 1280);
  ASSERT_EQ(r.img.h, 720);
  auto count = [&](int x0, int y0, int x1, int y1, auto pred) {
    int n = 0;
    for (int y = y0; y < y1; ++y)
      for (int x = x0; x < x1; ++x)
        n += pred(r.img.px(x, y)) ? 1 : 0;
    return n;
  };
  auto blue = [](const uint8_t* p) {
    return p[2] > 180 && p[2] > p[1] + 20 && p[2] > p[0] + 60;
  };
  auto bright = [](const uint8_t* p) {
    return 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2] > 210;
  };
  // Gem0 (blue) at (-200, -60); grass next to it has no such blue.
  EXPECT_GT(count(sx(-206), sy(-66), sx(-194), sy(-54), blue), 40);
  EXPECT_EQ(count(sx(-170), sy(-30), sx(-158), sy(-18), blue), 0);
  // HUD: "Gems in purse (global tree): 0" at the camera's top-left.
  EXPECT_GT(count(18, 60, 380, 78, bright), 300) << "the purse line is drawn";
}

TEST_P(DemoScreenshotTest, UiSceneDrawsSlicedPanelsAndFills) {
  auto r = render(GetParam(), "ui");
  if (!r.available)
    GTEST_SKIP() << r.why;
  ASSERT_EQ(r.img.w, 1280);
  ASSERT_EQ(r.img.h, 720);
  auto lum = [&](float wx, float wy) {
    const uint8_t* p = r.img.px(sx(wx), sy(wy));
    return 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
  };
  const double background = lum(0, 150);
  // WidePanel (160 x 60 at (-120, -90)): the 48-pixel panel's light border
  // stays a few units wide at the edge; stretched it would be 10 units.
  EXPECT_GT(lum(-199, -90), 100.0) << "border";
  EXPECT_LT(lum(-195, -90), 80.0) << "inside, past a native border";
  EXPECT_GT(lum(-120, -90), background + 10.0) << "the centre is drawn";
  // Frame (hidden centre) at (170, -90): border drawn, centre empty.
  EXPECT_GT(lum(122, -90), 100.0);
  EXPECT_NEAR(lum(170, -90), background, 4.0);
  // Radial0 (a quarter, clockwise from the top) at (140, 110).
  EXPECT_GT(lum(146, 104), 150.0) << "top-right quadrant filled";
  EXPECT_NEAR(lum(134, 116), background, 4.0) << "bottom-left quadrant empty";
  // HealthBar (120 wide at (40, 70), 60 % horizontal fill from the left).
  EXPECT_GT(lum(-10, 70), background + 15.0);
  EXPECT_NEAR(lum(90, 70), background, 4.0);
  // The Screen canvas's Menu (spec/44_game_ui section 5): anchored 10
  // reference units from the top-right corner of the viewport (1264 x 704
  // inside the padded window, so the 640 x 360 reference scales by ~0.98),
  // 140 wide, its height from its two content-sized buttons.
  auto blue = [&](float wx, float wy) {
    const uint8_t* p = r.img.px(sx(wx), sy(wy));
    return int(p[2]) - int(p[0]) > 60;
  };
  EXPECT_TRUE(blue(200, -149)) << "Play button";
  EXPECT_TRUE(blue(290, -149)) << "it fills the menu's width";
  EXPECT_TRUE(blue(200, -124)) << "Options button, stacked below";
  EXPECT_FALSE(blue(200, -100)) << "nothing below the menu";
  EXPECT_NEAR(lum(312, -150), background, 4.0) << "the right margin";
  // The masked Inventory window (spec/44_game_ui section 5.4), centred on
  // the right edge: its rows draw inside it, and the rows that overflow its
  // bottom (which reach y = 60 unclipped) are clipped.
  EXPECT_TRUE(blue(200, -20)) << "first rows inside the window";
  EXPECT_FALSE(blue(200, 40)) << "rows past the mask are clipped";
  EXPECT_FALSE(blue(200, 55)) << "rows past the mask are clipped";
}

INSTANTIATE_TEST_SUITE_P(NativeBackends, DemoScreenshotTest, ::testing::Values("sdl3_gpu", "sdl3_gl"),
    [](const ::testing::TestParamInfo<const char*>& info) { return std::string(info.param); });
