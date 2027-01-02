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
 *    an unlit corner, the emissive crystals keep their bright albedo, and
 *    the statue with a sprite shader is tinted by it.
 *  - Particles scene: the campfire, rain over the whole width of its line, and
 *    a circle of sparkles that is empty in the middle.
 *  - Shapes scene: mud inside its polygon only, sparkles on the edge of the
 *    concave trigger, and followers away from where they start.
 *  - Isometric tilemap scene: an ordinary map drawn as diamonds that fill the
 *    screen, its house's two near sides with different light.
 *  - Block shapes scene: sides shaded, shadows on an even ground.
 *  - Ambient occlusion scene: creases darken, open floor does not change.
 *  - Persistence scene: gems drawn, the global Purse script's HUD line.
 *  - UI draw-modes scene: nine-slice panels keep native borders, a frame's centre
 *    is empty, radial and horizontal fills cover their share.
 *  - Sprites scene: with `pixel_snap` at 2x, texels land on whole 2x2
 *    screen-pixel blocks -- nearest sampling, no interpolated colours.
 *
 * The game UI menu demo has its own tests (test_demo_ui.cpp). A backend this
 * environment cannot open is skipped; set GENIE_DEMO_SCREENSHOT_DIR to keep
 * the PNGs (demo_screenshot.hpp).
 */
#include <gtest/gtest.h>

#define STB_IMAGE_IMPLEMENTATION
#include "demo_screenshot.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace {

using demo_screenshot::image;
using demo_screenshot::render;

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
  // Two statues 48 x 96 stand at (90, -106) and (-150, -106); the second has
  // the demo's sprite shader, which tints it magenta.
  const auto magenta = [&](float x) {
    long red_blue = 0, green = 0;
    for (int py = sy(-160); py < sy(-110); ++py)
      for (int px = sx(x - 8); px < sx(x + 8); ++px) {
        const uint8_t* p = r.img.px(px, py);
        red_blue += p[0] + p[2];
        green += 2 * p[1];
      }
    return static_cast<double>(red_blue) / static_cast<double>(green);
  };
  EXPECT_GT(magenta(-150), 1.5 * magenta(90));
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

  // spec/73_particle_shapes: rain from a 224 units wide line at the top right.
  const auto drop = [](const uint8_t* p) { return p[2] > 200 && p[2] > p[0] + 60 && p[2] > p[1] + 30; };
  for (const float left : {100.0f, 150.0f, 200.0f, 250.0f}) {
    int drops = 0;
    for (int y = sy(-180); y < sy(0); ++y)
      for (int x = sx(left); x < sx(left + 50); ++x)
        drops += drop(r.img.px(x, y));
    EXPECT_GT(drops, 20) << "rain from x " << left;
  }
  // The magic circle, radius 38 around (70, -70): sparkles start on its edge
  // and do not reach the middle.
  int ring = 0, middle = 0;
  for (int y = sy(-115); y < sy(-25); ++y)
    for (int x = sx(25); x < sx(115); ++x) {
      const float d = std::hypot((x - sx(70)) / 2.0f, (y - sy(-70)) / 2.0f);
      const uint8_t* p = r.img.px(x, y);
      const bool sparkle = p[2] > 180 && p[2] > p[1] + 40;
      ring += sparkle && d > 20 && d < 45;
      middle += sparkle && d < 8;
    }
  EXPECT_GT(ring, 120) << "sparkles on the circle";
  EXPECT_LT(middle, ring / 10) << "and few in the middle";
}

// spec/74_shapes: shapes are fields of the components that use them.
TEST_P(DemoScreenshotTest, ShapesSceneShowsAreasAndMovesAlongWays) {
  auto r = render(GetParam(), "shapes");
  if (!r.available)
    GTEST_SKIP() << r.why;
  // The mud's polygon around (90, 70): dark brown inside, none beside it.
  const auto mud = [&](float left, float top, float right, float bottom) {
    int found = 0, all = 0;
    for (int y = sy(top); y < sy(bottom); ++y)
      for (int x = sx(left); x < sx(right); ++x, ++all) {
        const uint8_t* p = r.img.px(x, y);
        found += p[0] > p[1] + 10 && p[0] < 100 && p[1] < 70;
      }
    return static_cast<double>(found) / all;
  };
  EXPECT_GT(mud(60, 40, 120, 90), 0.15);
  EXPECT_LT(mud(-60, 40, 0, 90), 0.02);
  // The ward's edge at x = -250 glows over its height; between its arms
  // (x -210 to -170, above y 10) there is nothing.
  const auto glow = [&](float left, float top, float right, float bottom) {
    int found = 0;
    for (int y = sy(top); y < sy(bottom); ++y)
      for (int x = sx(left); x < sx(right); ++x) {
        const uint8_t* p = r.img.px(x, y);
        found += p[2] > 200 && p[2] > p[0] + 60;
      }
    return found;
  };
  EXPECT_GT(glow(-256, -50, -244, 50), 40);
  EXPECT_LT(glow(-202, -56, -178, 2), 10);
  // The wisp has left the start of its way: there is no fire there any more.
  int fire = 0, elsewhere = 0;
  for (int y = sy(-120); y < sy(20); ++y)
    for (int x = sx(0); x < sx(310); ++x) {
      const uint8_t* p = r.img.px(x, y);
      const bool flame = p[0] > 230 && p[2] < 120 && p[1] > 60;
      (x < sx(36) && y > sy(-60) ? fire : elsewhere) += flame;
    }
  EXPECT_GT(elsewhere, 60);
  EXPECT_LT(fire, 20);
}

// spec/61_isometric_view: the house of the view-directions demo, an ordinary
// tilemap, seen along its cells' diagonals. The ground is a diamond (two of the
// screen's corners stay empty), the dirt floor is inside, and both near sides of
// the blocks show as stone.
TEST_P(DemoScreenshotTest, IsometricTilemapSceneShowsDiamondsAndBothWallSides) {
  auto r = render(GetParam(), "tilemap_isometric");
  if (!r.available)
    GTEST_SKIP() << r.why;
  ASSERT_EQ(r.img.w, 1280);
  ASSERT_EQ(r.img.h, 720);
  // The share of a box's pixels that match.
  auto share = [&](int x0, int y0, int x1, int y1, auto pred) {
    int n = 0;
    for (int y = y0; y < y1; ++y)
      for (int x = x0; x < x1; ++x)
        n += pred(r.img.px(x, y));
    return static_cast<double>(n) / ((x1 - x0) * (y1 - y0));
  };
  auto grass = [](const uint8_t* p) { return p[1] > p[0] + 20 && p[1] > p[2] + 20; };
  auto dirt = [](const uint8_t* p) { return p[0] > p[1] && p[1] > p[2] && p[0] > p[2] + 15; };
  auto stone = [](const uint8_t* p) { return p[2] >= p[1] && p[1] >= p[0] && p[2] < p[0] + 45 && p[2] > 35; };
  EXPECT_LT(share(1262, 3, 1277, 15, grass), 0.05);
  EXPECT_LT(share(5, 600, 150, 715, grass), 0.05);
  EXPECT_GT(share(20, 380, 160, 470, grass), 0.9);
  EXPECT_GT(share(1120, 520, 1260, 640, grass), 0.9);
  EXPECT_GT(share(710, 250, 850, 330, dirt), 0.9);
  EXPECT_GT(share(753, 460, 803, 490, stone), 0.8) << "the side facing down-left";
  EXPECT_GT(share(1133, 421, 1183, 450, stone), 0.8) << "the side facing down-right";
}

// spec/71_block_shapes: an island of colored shapes without a tileset.
TEST_P(DemoScreenshotTest, BlockShapesAreShadedCastShadowsAndLeaveTheGroundEven) {
  auto r = render(GetParam(), "tilemap_blocks");
  if (!r.available)
    GTEST_SKIP() << r.why;
  const auto at = [&](int x, int y) { return r.img.mean(x - 2, y - 2, x + 3, y + 3); };
  // The two near walls of the house and the two sides of a round tower.
  EXPECT_GT(at(720, 540), 1.1 * at(810, 530));
  EXPECT_GT(at(975, 380), 1.05 * at(1018, 380));
  // The ground is one color wherever nothing stands in the sun: neither the
  // blocks below it nor a limit on casters darken or spare parts of it.
  const double ground = at(640, 560);
  for (const auto& [x, y] : {std::pair{250, 420}, {460, 230}, {820, 340}, {960, 480}})
    EXPECT_NEAR(at(x, y), ground, 2.0) << x << ", " << y;
  EXPECT_LT(at(345, 250), 0.6 * ground) << "in a tree's shadow";
}

// spec/75_buildings: a town of buildings. The hall has no art and shows as
// shaded blocks; a character passes behind and in front of the tower's picture.
TEST_P(DemoScreenshotTest, BuildingsHideWhatIsBehindAndShowAsBlocksWithoutArt) {
  auto town = render(GetParam(), "tilemap_buildings", "", "town");
  if (!town.available)
    GTEST_SKIP() << town.why;
  // One plain shade on each side of the hall's near corner.
  const auto flat = [&](int x, int y) {
    int lo = 255, hi = 0;
    for (int dy = -8; dy <= 8; ++dy)
      for (int dx = -8; dx <= 8; ++dx) {
        lo = std::min<int>(lo, town.img.px(x + dx, y + dy)[0]);
        hi = std::max<int>(hi, town.img.px(x + dx, y + dy)[0]);
      }
    return hi - lo;
  };
  EXPECT_LE(flat(600, 75), 3);
  EXPECT_LE(flat(670, 75), 3);
  const double left = town.img.mean(592, 67, 608, 83), right = town.img.mean(662, 67, 678, 83);
  EXPECT_GT(left, 1.1 * right) << "shaded by the side they face";

  // A still camera on the tower, and the hero at cell (x, y).
  const auto hero_at = [&](const char* tag, const std::string& x, const std::string& y) {
    const std::string project = demo_screenshot::edited_project(std::string("buildings_") + GetParam(),
        "assets/scenes/tilemap_buildings.scene",
        {{"\"target\": \"Hero\"", "\"target\": \"Nobody\""},
            {"\"sort_order\": 1000", "\"sort_order\": 1000, \"position\": [-113.1, -158.4, 0.0]"},
            {"22.6, 108.6", x + ", " + y}});
    auto r = render(GetParam(), "tilemap_buildings", "", tag, project, true);
    std::filesystem::remove_all(project);
    return r.img;
  };
  const auto away = hero_at("away", "300.0", "300.0");
  const auto behind = hero_at("behind", "-149.3", "-194.6");
  const auto front = hero_at("front", "-77.0", "-122.0");
  // Pixels of the tower that the hero changes.
  const auto changed = [&](const demo_screenshot::image& img) {
    int n = 0;
    for (int y = 180; y < 380; ++y)
      for (int x = 612; x < 668; ++x)
        n += std::abs(img.px(x, y)[0] - away.px(x, y)[0]) + std::abs(img.px(x, y)[2] - away.px(x, y)[2]) > 12;
    return n;
  };
  EXPECT_LT(changed(behind), 20);
  EXPECT_GT(changed(front), 2000);
}

// spec/33_2d_shadows section 5.3: the wall-shadows demo's Upright wall
// tilemap casts shadows across its courtyard floor. The sun circles, so the
// check does not depend on its direction: walls surround the courtyard, so
// some of its dirt is always shadowed (about 9% at the first second), much
// darker than the lit dirt around it (a lit patch has none that dark).
TEST_P(DemoScreenshotTest, WallShadowsSceneDarkensPartOfTheCourtyardFloor) {
  // The sun circles by the real clock, and flat walls cast next to no shadow
  // while it shines along them: hold it at a slant.
  const std::string project = demo_screenshot::edited_project(std::string("wall_shadows_") + GetParam(),
      "assets/scripts/demos/wall_shadows.py",
      {{"sun.pose.rotation = t * self.sun_speed", "sun.pose.rotation = 0.6"}});
  auto r = render(GetParam(), "tilemap_shadows", "", "", project, true);
  std::filesystem::remove_all(project);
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

// spec/60_tilemap_ambient_occlusion: the scene with the effect on and off, from
// every direction. It darkens the floor beside walls and leaves open floor as
// it was.
TEST_P(DemoScreenshotTest, AmbientOcclusionSceneDarkensCreasesOnly) {
  namespace fs = std::filesystem;
  const fs::path source = GENIE_DEMO_PROJECT_DIR;
  const fs::path project = fs::temp_directory_path() / ("genie_demo_ao_" + std::string(GetParam()));
  fs::remove_all(project);
  fs::create_directories(project);
  fs::copy(source / "genie.project", project / "genie.project");
  fs::copy(source / "assets", project / "assets", fs::copy_options::recursive);
  std::ifstream in(source / "assets/scenes/tilemap_ambient_occlusion.scene", std::ios::binary);
  const std::string scene{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  const auto variant = [&](const std::string& direction, bool on) {
    std::string text = scene;
    const std::string setting = "\"ambient_occlusion\": true";
    const size_t map = text.find(setting);
    EXPECT_NE(map, std::string::npos);
    if (!on)
      text.replace(map, setting.size(), "\"ambient_occlusion\": false");
    const std::string fields = "\"fields\": {";
    const size_t camera = text.find(fields, text.find("\"class\": \"CameraComponent\""));
    EXPECT_NE(camera, std::string::npos);
    text.insert(camera + fields.size(), "\"view_direction\": \"" + direction + "\",");
    const std::string name = "ao_" + direction + (on ? "_on" : "_off");
    std::ofstream(project / "assets/scenes" / (name + ".scene"), std::ios::binary) << text;
    std::ofstream(project / "assets/scenes" / (name + ".meta"), std::ios::binary)
        << "{\"toolchain\": \"scene\", \"sources\": [{\"role\": \"scene\", \"path\": \"" << name << ".scene\"}]}";
    return render(GetParam(), name, "", "", project.string(), true);
  };
  for (const std::string direction : {"North", "East", "South", "West"}) {
    const auto on = variant(direction, true);
    if (!on.available)
      GTEST_SKIP() << on.why;
    const auto off = variant(direction, false);
    ASSERT_TRUE(off.available) << off.why;
    ASSERT_EQ(on.img.rgba.size(), off.img.rgba.size());
    long darker = 0, brighter = 0, same = 0;
    for (int y = 0; y < on.img.h; ++y)
      for (int x = 0; x < on.img.w; ++x) {
        const uint8_t *a = on.img.px(x, y), *b = off.img.px(x, y);
        const int change = (a[0] + a[1] + a[2]) - (b[0] + b[1] + b[2]);
        darker += change < -30;
        brighter += change > 6;
        same += std::abs(change) <= 6;
      }
    const long pixels = static_cast<long>(on.img.w) * on.img.h;
    EXPECT_GT(darker, pixels / 20) << direction;
    EXPECT_GT(same, pixels / 3) << direction; // open floor
    EXPECT_LT(brighter, pixels / 200) << direction; // the status text and the hero's idle frame
    if (direction == "North") {
      // The room's sand in front of its north wall, against its middle.
      const auto light = [](const image& img, int x0, int y0, int x1, int y1) { return img.mean(x0, y0, x1, y1); };
      EXPECT_LT(light(on.img, 330, 141, 400, 146), 0.75 * light(on.img, 330, 210, 400, 215));
      EXPECT_GT(light(off.img, 330, 141, 400, 146), 0.9 * light(off.img, 330, 210, 400, 215));
      EXPECT_NEAR(light(on.img, 330, 210, 400, 215), light(off.img, 330, 210, 400, 215), 1.0);
    }
    if (direction == "East") {
      // The ramp's planks cover the foot of the brick wall behind them
      // (spec/54_tilemap_levels section 3.3). Bricks have as much blue as green.
      int planks = 0;
      for (int y = 46; y < 56; ++y)
        for (int x = 580; x < 604; ++x)
          planks += off.img.px(x, y)[1] > 1.45 * off.img.px(x, y)[2];
      EXPECT_GT(planks, 24 * 10 * 9 / 10);
    }
  }
  fs::remove_all(project);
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
  auto r = render(GetParam(), "ui_draw_modes");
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

// spec/50_light_occlusion: the occlusion demo (a torch circling a walled
// courtyard under a tilted camera). With `render.occlusion_quality=off` the
// same frame is lit through the walls, trees, crate and barrel; with occlusion
// on, a large part of the lit floor goes dark and nothing gets brighter.
TEST_P(DemoScreenshotTest, OcclusionSceneBlocksTheTorchBehindWallsAndProps) {
  // The torch circles and the door opens on wall-clock time: two runs only
  // compare in a copy of the project where both stand still.
  const std::string project = demo_screenshot::edited_project(GetParam(), "assets/scripts/demos/occlusion.py",
      {{"torch_speed: float = Param(0.5,", "torch_speed: float = Param(0.0,"},
          {"door_period: float = Param(3.0,", "door_period: float = Param(1000000.0,"}});
  auto on = render(GetParam(), "occlusion", "", "on", project, true);
  if (!on.available)
    GTEST_SKIP() << on.why;
  auto off = render(GetParam(), "occlusion", "", "off", project, true,
      R"(, "render": {"occlusion_quality": "off"})");
  ASSERT_TRUE(off.available);
  ASSERT_EQ(on.img.w, off.img.w);
  ASSERT_EQ(on.img.h, off.img.h);
  auto luminance = [](const uint8_t* p) { return 0.3 * p[0] + 0.59 * p[1] + 0.11 * p[2]; };
  long darker = 0, brighter = 0, lit = 0;
  for (int y = 40; y < 700; ++y)
    for (int x = 0; x < on.img.w; ++x) {
      const double a = luminance(on.img.px(x, y)), b = luminance(off.img.px(x, y));
      if (b > 60)
        ++lit;
      if (b - a > 25)
        ++darker;
      if (a - b > 25)
        ++brighter;
    }
  ASSERT_GT(lit, 20000L) << "the torch lights nothing without occlusion";
  EXPECT_GT(darker, lit / 20) << darker << " of " << lit << " lit pixels blocked";
  EXPECT_LT(brighter, darker / 50 + 50) << brighter << " pixels got brighter";
}

// spec/54_tilemap_levels DESIGN 3.6: a lamp on a platform of blocks lights its
// top, and a wall standing on the platform throws a shadow over it.
TEST_P(DemoScreenshotTest, ALampOnAPlatformLightsItsTop) {
  namespace fs = std::filesystem;
  const fs::path project = demo_screenshot::edited_project("platform_" + std::string(GetParam()), "genie.project", {});
  // Levels, cells and blocks as the editor saves them: a chunk's page, level,
  // kind of channel and place, then its 256 cells.
  std::ofstream(project / "assets/scenes/platform.scene", std::ios::binary)
      << R"({"genie_scene": 1, "fields": {"cell_size": 16.0}, "layers": [{"class": "Layer", "key": "World",
  "fields": {"name": "World"}, "objects": [
  {"children": [], "class": "Object", "key": "#cad41bde", "id": "#3bae6dde", "fields": {"name": "Map"}, "components": [
    {"class": "PoseComponent", "fields": {}},
    {"class": "TilemapComponent", "fields": {"chunks": {"$list": [
      {"$ints": "-1*2 9 0*154 106512*7 0*9 106512*7 0*9 106512*7 0*9 106512*7 0*9 106512*7 0*9 106512*7 0*9 106512*7"},
      {"$ints": "-1 0 9 0*10 106512*7 0*9 106512*7 0*9 106512*7 0*9 106512*7 0*9 106512*7 0*9 106512*7 0*9 106512*7 0*9 106512*7 0*128"},
      {"$ints": "0 -1 9 0*145 106512*8 0*8 106512*8 0*8 106512*8 0*8 106512*8 0*8 106512*8 0*8 106512*8 0*8 106512*8 0*8"},
      {"$ints": "0*2 9 0 106512*8 0*8 106512*8 0*8 106512*8 0*8 106512*8 0*8 106512*8 0*8 106512*8 0*8 106512*8 0*8 106512*8 0*136"},
      {"$ints": "0 -1 9 1 0*226 106512 0*15 106512 0*13"},
      {"$ints": "0*2 9 1 0*2 106512 0*15 106512 0*15 106512 0*221"}]}}}
  ]},
  {"children": [], "class": "Object", "key": "#fca9c936", "id": "#ab94880a", "fields": {"name": "Camera"}, "components": [
    {"class": "CameraComponent", "fields": {"background_color": [0.0, 0.0, 0.0, 1.0], "orthographic_size": 100.0}},
    {"class": "PoseComponent", "fields": {"position": [8.0, 0.0, 0.0]}}
  ]},
  {"children": [], "class": "Object", "key": "#fb37a536", "id": "#3d6d4d37", "fields": {"name": "Lamp"}, "components": [
    {"class": "LightComponent", "fields": {"inner_range": 20, "intensity": 1.5, "occlusion": true, "range": 150, "floor_pivot": [0, 8]}},
    {"class": "PoseComponent", "fields": {"position": [-16.0, 8.0, 16.0]}}
  ]}
]}]})";
  std::ofstream(project / "assets/scenes/platform.meta", std::ios::binary)
      << R"({"toolchain": "scene", "sources": [{"role": "scene", "path": "platform.scene"}]})";
  auto r = render(GetParam(), "platform", "", "", project.string(), true);
  if (!r.available)
    GTEST_SKIP() << r.why;
  // The platform's top is drawn a cell higher than the ground below it.
  const float scale = static_cast<float>(r.img.h) / 200.0f;
  const auto top_at = [&](float x, float y) {
    const int px = static_cast<int>(static_cast<float>(r.img.w) * 0.5f + (x - 8.0f) * scale);
    const int py = static_cast<int>(static_cast<float>(r.img.h) * 0.5f + (y - 16.0f) * scale);
    return r.img.mean(px - 4, py - 4, px + 4, py + 4);
  };
  EXPECT_GT(top_at(-16, 16), 60.0) << "the top under the lamp";
  EXPECT_GT(top_at(20, 16), 25.0) << "before the wall";
  EXPECT_LT(top_at(64, 16), 3.0) << "behind the wall";
  EXPECT_GT(top_at(20, 84), 10.0) << "past the wall's end";
  // No seam where the ground ends and the lamp's side of it begins.
  EXPECT_NEAR(top_at(-16, 26), top_at(-16, 6), 6.0);
  fs::remove_all(project);
}

// The door opens (every 3 s in the demo) without stopping the script, which
// render() reports.
TEST_P(DemoScreenshotTest, OcclusionDoorOpensAndCloses) {
  const std::string project = demo_screenshot::edited_project(GetParam(), "assets/scripts/demos/occlusion.py",
      {{"door_period: float = Param(3.0,", "door_period: float = Param(0.25,"}});
  auto r = render(GetParam(), "occlusion", "", "door", project, true);
  if (!r.available)
    GTEST_SKIP() << r.why;
}

// spec/53_view_directions: the house drawn from all four sides. A copy of the
// demo project gets one scene per direction; each shows the floor and both
// axes of walls, and the four frames differ.
TEST_P(DemoScreenshotTest, ViewDirectionsSceneShowsTheHouseFromEveryDirection) {
  namespace fs = std::filesystem;
  const fs::path source = GENIE_DEMO_PROJECT_DIR;
  const fs::path project = fs::temp_directory_path() / ("genie_demo_views_" + std::string(GetParam()));
  fs::remove_all(project);
  fs::create_directories(project);
  fs::copy(source / "genie.project", project / "genie.project");
  fs::copy(source / "assets", project / "assets", fs::copy_options::recursive);
  std::ifstream in(source / "assets/scenes/view_directions.scene", std::ios::binary);
  const std::string scene{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  const std::string camera = "\"class\": \"CameraComponent\"";
  const size_t at = scene.find("\"fields\": {", scene.find(camera));
  ASSERT_NE(at, std::string::npos);

  std::vector<demo_screenshot::image> frames;
  for (const std::string direction : {"North", "East", "South", "West"}) {
    const std::string name = "views_" + direction;
    std::string variant = scene;
    variant.insert(at + std::string("\"fields\": {").size(), "\"view_direction\": \"" + direction + "\",");
    std::ofstream(project / "assets/scenes" / (name + ".scene"), std::ios::binary) << variant;
    std::ofstream(project / "assets/scenes" / (name + ".meta"), std::ios::binary)
        << "{\"toolchain\": \"scene\", \"sources\": [{\"role\": \"scene\", \"path\": \"" << name << ".scene\"}]}";
    auto r = render(GetParam(), name, "", "", project.string(), true);
    if (!r.available)
      GTEST_SKIP() << r.why;
    // Grey stone (the walls) and brown dirt (the floor) are both on screen.
    long stone = 0, dirt = 0;
    for (int y = 0; y < r.img.h; ++y)
      for (int x = 0; x < r.img.w; ++x) {
        const uint8_t* p = r.img.px(x, y);
        if (p[2] >= p[1] && p[1] >= p[0] && p[2] > 40 && p[2] - p[0] < 45)
          ++stone;
        if (p[0] > p[1] && p[1] > p[2] && p[0] > p[2] + 15)
          ++dirt;
      }
    EXPECT_GT(stone, 15000) << direction;
    EXPECT_GT(dirt, 80000) << direction;
    frames.push_back(std::move(r.img));
  }
  for (size_t i = 1; i < frames.size(); ++i)
    EXPECT_NE(frames[i].rgba, frames[0].rgba);
  fs::remove_all(project);
}

// spec/64_directional_sprites: in every heading and pitch, a hero showing the
// set "walk" and facing south looks like the one showing the member that view
// should see (right of it), not like the opposite one (left of it).
TEST_P(DemoScreenshotTest, DirectionalSpritesShowTheSideEachViewSees) {
  namespace fs = std::filesystem;
  const fs::path source = GENIE_DEMO_PROJECT_DIR;
  const fs::path project = fs::temp_directory_path() / ("genie_demo_directions_" + std::string(GetParam()));
  fs::remove_all(project);
  fs::create_directories(project);
  fs::copy(source / "genie.project", project / "genie.project");
  fs::copy(source / "assets", project / "assets", fs::copy_options::recursive);
  if (fs::exists(source / "resources"))
    fs::copy(source / "resources", project / "resources", fs::copy_options::recursive);

  // The hero is drawn in the four straight directions, so an isometric view
  // shows the one an eighth further on.
  struct heading_case {
    const char* name;
    int right_x, right_y; // the world direction to the right on the screen
    int up_x, up_y;       // and up
    const char* expected;
    const char* opposite;
  };
  const heading_case headings[] = {{"North", 1, 0, 0, -1, "down", "up"}, {"East", 0, 1, 1, 0, "right", "left"},
      {"South", -1, 0, 0, 1, "up", "down"}, {"West", 0, -1, -1, 0, "left", "right"}};
  const auto hero = [](const std::string& name, int x, int y, const std::string& animation) {
    return R"({"class": "Object", "key": ")" + name + R"(", "fields": {"name": ")" + name + R"("}, "children": [], "components": [
      {"class": "PoseComponent", "fields": {"position": [)" +
        std::to_string(x) + ".0, " + std::to_string(y) + R"(.0, 0.0], "facing": "South"}},
      {"class": "SpriteComponent", "fields": {"image": "textures/characters.atlas#hero", "emissive": 1.0,
        "pivot_source": "Image", "size_mode": "Sprite"}},
      {"class": "AnimatedSpriteComponent", "fields": {"image": "textures/characters.atlas#hero",
        "animation": ")" + animation + R"(", "frame_rate": 0.001, "loop": true, "playing": true}}]})";
  };
  const auto scene_name = [](const heading_case& h, const char* pitch) {
    return std::string{"directions_"} + pitch + "_" + h.name;
  };
  for (const heading_case& h : headings)
    for (const char* pitch : {"Top", "Isometric"}) {
      const bool isometric = pitch == std::string{"Isometric"};
      const int dx = 60 * (h.right_x + (isometric ? h.up_x : 0)), dy = 60 * (h.right_y + (isometric ? h.up_y : 0));
      const std::string name = scene_name(h, pitch);
      std::ofstream(project / "assets/scenes" / (name + ".scene"), std::ios::binary)
          << R"({"genie_scene": 1, "fields": {"name": ""}, "layers": [{"class": "Layer", "key": "World",
              "fields": {"name": "World", "order": 0, "sort_mode": "YSort", "visible": true}, "objects": [)"
          << hero("Set", 0, 0, "walk") << "," << hero("Expected", dx, dy, std::string{"walk-"} + h.expected) << ","
          << hero("Opposite", -dx, -dy, std::string{"walk-"} + h.opposite)
          << R"(, {"class": "Object", "key": "Camera", "fields": {"name": "Camera"}, "children": [], "components": [
              {"class": "PoseComponent", "fields": {"position": [0.0, 0.0, 0.0]}},
              {"class": "CameraComponent", "fields": {"orthographic_size": 90.0, "view_direction": ")"
          << h.name << R"(", "view_pitch": ")" << pitch << R"("}}]}]}]})";
      std::ofstream(project / "assets/scenes" / (name + ".meta"), std::ios::binary)
          << "{\"toolchain\": \"scene\", \"sources\": [{\"role\": \"scene\", \"path\": \"" << name << ".scene\"}]}";
    }

  for (const heading_case& h : headings)
    for (const char* pitch : {"Top", "Isometric"}) {
      SCOPED_TRACE(scene_name(h, pitch));
      auto r = render(GetParam(), scene_name(h, pitch), "", "", project.string(), true);
      if (!r.available)
        GTEST_SKIP() << r.why;
      // 60 units on the screen; a diagonal of the ground is longer.
      const double zoom = r.img.h / 180.0;
      const int apart = static_cast<int>(std::lround(60.0 * zoom * (pitch == std::string{"Isometric"} ? std::sqrt(2.0) : 1.0)));
      const int half = static_cast<int>(25 * zoom);
      // Mean difference between the middle hero and the one @p dx beside it.
      const auto difference = [&](int dx) {
        double sum = 0;
        int n = 0;
        for (int y = r.img.h / 2 - 2 * half; y < r.img.h / 2 + half; ++y)
          for (int x = r.img.w / 2 - half; x < r.img.w / 2 + half; ++x, ++n)
            for (int c = 0; c < 3; ++c)
              sum += std::abs(r.img.px(x, y)[c] - r.img.px(x + dx, y)[c]);
        return sum / n;
      };
      const double same = difference(apart), other = difference(-apart);
      EXPECT_GT(other, 3.0) << "nothing drawn?";
      EXPECT_LT(same, 0.4 * other);
    }
  fs::remove_all(project);
}
