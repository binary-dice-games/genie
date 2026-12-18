// MIT License © 2026 Binary Dice Games
// Pure sight, illumination and vision memory
// (spec/52_visibility/DESIGN.md sections 3.1, 3.3 and 3.5).
#include <gtest/gtest.h>

#include "src/vision/sight.hpp"
#include "src/vision/vision_memory.hpp"

namespace genie = bdg::genie;
namespace sight = bdg::genie::sight;
namespace oc = bdg::genie::occlusion;
using genie::vec2;

namespace {

std::vector<oc::edge> wall(float x, float y0, float y1) {
  std::vector<oc::edge> out;
  oc::append_closed(out, {{x, y0}, {x + 4, y0}, {x + 4, y1}, {x, y1}}, 1, 1);
  return out;
}

} // namespace

TEST(Sight, RangeAndFieldOfView) {
  sight::eye e;
  e.range = 100.0f;
  EXPECT_EQ(sight::classify(e, {0, 99}), sight::verdict::visible);
  EXPECT_EQ(sight::classify(e, {0, 101}), sight::verdict::out_of_range);
  e.cos_half_fov = sight::cos_half_fov(90.0f); // facing -y
  EXPECT_EQ(sight::classify(e, {0, -50}), sight::verdict::visible);
  EXPECT_EQ(sight::classify(e, {0, 50}), sight::verdict::out_of_view);
  e.near_radius = 60.0f;
  EXPECT_EQ(sight::classify(e, {0, 50}), sight::verdict::visible);
}

TEST(Sight, AnOccluderBlocks) {
  sight::eye e;
  e.range = 200.0f;
  const auto edges = wall(50, -20, 20);
  e.row = oc::build_point_row(edges, e.position, e.mask, e.bias, 1024);
  EXPECT_EQ(sight::classify(e, {30, 0}), sight::verdict::visible);
  EXPECT_EQ(sight::classify(e, {120, 0}), sight::verdict::blocked);
  EXPECT_EQ(sight::classify(e, {0, 120}), sight::verdict::visible);
}

TEST(Sight, LightLevelDecidesDarkness) {
  sight::light l;
  l.weight = 1.0f;
  l.range = 100.0f;
  EXPECT_FLOAT_EQ(sight::contribution(l, {0, 0}), 1.0f);
  EXPECT_FLOAT_EQ(sight::contribution(l, {50, 0}), 0.5f);
  EXPECT_FLOAT_EQ(sight::contribution(l, {200, 0}), 0.0f);

  sight::eye e;
  e.range = 500.0f;
  e.requires_light = true;
  e.light_threshold = 0.25f;
  EXPECT_EQ(sight::judge(e, {50, 0}, {l}), sight::verdict::visible);
  EXPECT_EQ(sight::judge(e, {90, 0}, {l}), sight::verdict::dark);
  EXPECT_EQ(sight::judge(e, {50, 0}, {}), sight::verdict::dark);
}

TEST(Sight, SegmentClear) {
  const auto edges = wall(50, -20, 20);
  EXPECT_FALSE(sight::segment_clear(edges, {0, 0}, {100, 0}, 1, 1.0f));
  EXPECT_TRUE(sight::segment_clear(edges, {0, 0}, {40, 0}, 1, 1.0f));
  EXPECT_TRUE(sight::segment_clear(edges, {0, 0}, {100, 0}, 2, 1.0f));
}

TEST(VisionMemory, CellsAndRecency) {
  genie::vision_memory m;
  m.memory_time = 10.0f;
  EXPECT_TRUE(m.get({-3, 40}).empty());
  genie::vision_cell c;
  c.visible = 255;
  c.explored = 255;
  c.last_seen = 0.0;
  const auto before = m.revision();
  m.set({-3, 40}, c);
  EXPECT_NE(m.revision(), before);
  EXPECT_EQ(m.get({-3, 40}).explored, 255);
  EXPECT_FLOAT_EQ(m.recency(m.get({-3, 40})), 1.0f);
  c.visible = 0;
  m.set({-3, 40}, c);
  m.clock = 5.0;
  EXPECT_FLOAT_EQ(m.recency(m.get({-3, 40})), 0.5f);
  int count = 0;
  m.for_each([&](genie::tile_coord at, const genie::vision_cell&) {
    ++count;
    EXPECT_EQ(at.x, -3);
    EXPECT_EQ(at.y, 40);
  });
  EXPECT_EQ(count, 1);
  m.clear();
  EXPECT_TRUE(m.get({-3, 40}).empty());
}
