// MIT License © 2026 Binary Dice Games
/**
 * @file test_demo_cull_volumes.cpp
 * @brief Screenshots of the cull volumes demo (spec/67_cull_volumes): the real
 *        app on each native SDL3 backend, with the hero outside the house, in
 *        it (roof and upper walls hidden), half way through the fade, and with
 *        only the hero's room shown; from the demo's own perspective camera,
 *        straight above and isometric.
 */
#include <gtest/gtest.h>

#define STB_IMAGE_IMPLEMENTATION
#include "demo_screenshot.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace {

using demo_screenshot::edited_project;
using demo_screenshot::image;
using demo_screenshot::render;

using edits = std::vector<std::pair<std::string, std::string>>;

/// What a picture shows in a box: the mean red, green and blue.
struct color {
  double r = 0, g = 0, b = 0;
};

color mean_color(const image& img, int x0, int y0, int x1, int y1) {
  color c;
  const double n = static_cast<double>(x1 - x0) * (y1 - y0);
  for (int y = y0; y < y1; ++y)
    for (int x = x0; x < x1; ++x) {
      const uint8_t* p = img.px(x, y);
      c.r += p[0] / n;
      c.g += p[1] / n;
      c.b += p[2] / n;
    }
  return c;
}

double distance(const color& a, const color& b) {
  return std::abs(a.r - b.r) + std::abs(a.g - b.g) + std::abs(a.b - b.b);
}

/// Puts the hero at a point, in the scene file's own layout.
edits hero_at(const std::string& x, const std::string& y) {
  const std::string gap = ",\n                  ";
  return {{"-80.0" + gap + "104.0" + gap + "0.0", x + gap + y + gap + "0.0"}};
}

/// Edits one more file of a project edited_project() made.
void edit_file(const std::filesystem::path& file, const std::string& from, const std::string& to) {
  std::string text;
  {
    std::ifstream in(file, std::ios::binary);
    text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }
  const size_t at = text.find(from);
  ASSERT_NE(at, std::string::npos) << file << " has no \"" << from << "\"";
  text.replace(at, from.size(), to);
  std::ofstream(file, std::ios::binary) << text;
}

/// How a picture is taken.
struct setup {
  edits scene;  ///< Changes to the scene file.
  edits script; ///< Changes to the demo's script.
};

class DemoCullVolumesTest : public ::testing::TestWithParam<const char*> {
 protected:
  demo_screenshot::render_result shot(const std::string& tag, setup s) {
    const std::filesystem::path assets = "assets";
    const std::string project = edited_project(
        std::string("cull_") + GetParam() + "_" + tag, assets / "scenes" / "cull_volumes.scene", s.scene);
    for (const auto& [from, to] : s.script)
      edit_file(std::filesystem::path(project) / assets / "scripts" / "demos" / "house.py", from, to);
    auto r = render(GetParam(), "cull_volumes", "--exit_after_frames=90", tag, project, /*rebake=*/true);
    std::error_code ignored;
    std::filesystem::remove_all(project, ignored);
    return r;
  }

  /// @p s with the hero in the house's west room.
  static setup inside(setup s = {}) {
    for (const auto& e : hero_at("-80.0", "-10.0"))
      s.scene.push_back(e);
    return s;
  }
};

/// Stops the fade about half way: from there on it takes ages.
const edits kHalfWay = {
    {"            self.object.cull_volume.enabled = True\n",
        "            self.object.cull_volume.enabled = True\n\n"
        "    def on_tick(self, dt):\n"
        "        if self.object.cull_volume.weight() >= 0.4:\n"
        "            self.object.cull_volume.fade_time = 100000.0\n"}};

} // namespace

TEST_P(DemoCullVolumesTest, TheRoofFadesOutWhileTheHeroIsInTheHouse) {
  const auto outside = shot("outside", {});
  if (!outside.available)
    GTEST_SKIP() << outside.why;
  const auto half = shot("half", inside({{}, kHalfWay}));
  const auto open = shot("inside", inside());
  ASSERT_TRUE(half.available && open.available);
  const auto at = [](const image& img) { return mean_color(img, 720, 270, 860, 325); };
  const color roof = at(outside.img), fading = at(half.img), room = at(open.img);
  EXPECT_GT(roof.r, 1.8 * roof.b) << "red bricks";
  EXPECT_LT(room.r, 1.2 * room.b) << "grey stones";
  // Blended: on the way from one to the other.
  const double way = distance(roof, room);
  EXPECT_GT(distance(roof, fading), 0.15 * way);
  EXPECT_GT(distance(fading, room), 0.15 * way);
  // What is not in the volume stays: the front wall's lower half, the grass.
  for (const auto& [x, y] : {std::pair{700, 480}, std::pair{40, 560}})
    EXPECT_LT(distance(mean_color(outside.img, x, y, x + 60, y + 30), mean_color(open.img, x, y, x + 60, y + 30)), 12.0);
}

TEST_P(DemoCullVolumesTest, OnlyTheHerosRoomIsShown) {
  const auto r = shot("room", inside({{}, {{"Param(False,", "Param(True,"}}}));
  if (!r.available)
    GTEST_SKIP() << r.why;
  const color nothing = mean_color(r.img, 1100, 300, 1200, 400);
  EXPECT_LT(nothing.r + nothing.g + nothing.b, 110.0);
  // The other room, the ground in front of the house and the cells its outer
  // walls are painted on.
  EXPECT_LT(distance(mean_color(r.img, 720, 270, 860, 325), nothing), 3.0);
  EXPECT_LT(distance(mean_color(r.img, 450, 560, 620, 620), nothing), 3.0);
  EXPECT_LT(distance(mean_color(r.img, 40, 300, 200, 500), nothing), 3.0);
  // This room and its walls.
  EXPECT_GT(distance(mean_color(r.img, 520, 290, 600, 340), nothing), 40.0);
  EXPECT_GT(distance(mean_color(r.img, 300, 460, 400, 510), nothing), 40.0);
  EXPECT_GT(distance(mean_color(r.img, 400, 140, 560, 200), nothing), 40.0);
}

TEST_P(DemoCullVolumesTest, TheHouseOpensInEveryView) {
  struct view {
    const char* name;
    edits camera;
    int x0, y0, x1, y1; ///< Some of the east room's floor.
  };
  const std::string perspective = "\"perspective\": 0.3,";
  for (const view& v : {view{"top", {{perspective, "\"perspective\": 0.0,"}}, 768, 270, 900, 330},
           view{"isometric", {{perspective, "\"perspective\": 0.0, \"view_pitch\": \"Isometric\","}}, 700, 300, 760, 330}}) {
    SCOPED_TRACE(v.name);
    const auto closed = shot(std::string(v.name) + "_outside", {v.camera, {}});
    if (!closed.available)
      GTEST_SKIP() << closed.why;
    const auto open = shot(std::string(v.name) + "_inside", inside({v.camera, {}}));
    ASSERT_TRUE(open.available);
    const color roof = mean_color(closed.img, v.x0, v.y0, v.x1, v.y1);
    const color room = mean_color(open.img, v.x0, v.y0, v.x1, v.y1);
    EXPECT_GT(roof.r, 1.8 * roof.b);
    EXPECT_LT(room.r, 1.2 * room.b);
  }
}

INSTANTIATE_TEST_SUITE_P(Backends, DemoCullVolumesTest, ::testing::Values("sdl3_gpu", "sdl3_gl"));
