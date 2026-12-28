// MIT License © 2026 Binary Dice Games
/// @file test_occlusion_pass.cpp
/// @brief build_occlusion_rows(): row assignment, caching, the row limit
///        and directional frames (spec/50_light_occlusion/DESIGN.md 3.3).
#include <gtest/gtest.h>

#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/occlusion_pass.hpp"
#include "src/imgui/tests/mock_deferred_renderer.hpp"

namespace genie = bdg::genie;
namespace oc = bdg::genie::occlusion;
using bdg::genie::test::mock_deferred_renderer;

namespace {

/// A closed square wall of half size @p half centred at (@p cx, @p cy).
void add_wall(std::vector<oc::edge>& edges, float cx, float cy, float half, int id = 1) {
  oc::append_closed(edges, {{cx - half, cy - half}, {cx + half, cy - half}, {cx + half, cy + half}, {cx - half, cy + half}},
      id, 1u);
}

genie::occlusion_light point_light(float x, float y, float range, std::vector<oc::edge> edges) {
  genie::occlusion_light l;
  l.position = {x, y};
  l.range = range;
  l.edges = std::move(edges);
  return l;
}

constexpr uint64_t kKey = 77;

} // namespace

TEST(OcclusionPass, NoLightsMeansNoTextureAndNoUpload) {
  mock_deferred_renderer gpu;
  std::vector<genie::occlusion_light> none;
  const auto r = genie::build_occlusion_rows(gpu, kKey, none, {256, 1.0f, 4096});
  EXPECT_FALSE(r.uploaded);
  EXPECT_FALSE(r.texture);
  EXPECT_EQ(gpu.dynamic_texture_updates, 0);
}

TEST(OcclusionPass, AStaticSceneUploadsOnceAndAMovingWallRebuildsOnlyItsRows) {
  mock_deferred_renderer gpu;
  auto make = [](float wall_x) {
    std::vector<oc::edge> a, b;
    add_wall(a, wall_x, 0, 10);
    add_wall(b, 500.0f, 500.0f, 10); // far from the other light's reach
    std::vector<genie::occlusion_light> lights;
    lights.push_back(point_light(-100, 0, 200, a));
    lights.push_back(point_light(500, 400, 50, b));
    return lights;
  };
  auto lights = make(0.0f);
  auto first = genie::build_occlusion_rows(gpu, kKey, lights, {256, 1.0f, 4096});
  ASSERT_EQ(first.rows.size(), 2u);
  EXPECT_EQ(first.rows[0].row, 0);
  EXPECT_EQ(first.rows[1].row, 1);
  EXPECT_EQ(first.rows_built, 2);
  EXPECT_TRUE(first.uploaded);
  EXPECT_TRUE(first.texture);

  lights = make(0.0f);
  auto same = genie::build_occlusion_rows(gpu, kKey, lights, {256, 1.0f, 4096});
  EXPECT_EQ(same.rows_built, 0);
  EXPECT_FALSE(same.uploaded);
  EXPECT_EQ(gpu.dynamic_texture_updates, 1);

  lights = make(20.0f); // the first light's wall moves; the second light is unchanged
  auto moved = genie::build_occlusion_rows(gpu, kKey, lights, {256, 1.0f, 4096});
  EXPECT_EQ(moved.rows_built, 1);
  EXPECT_TRUE(moved.uploaded);
  EXPECT_EQ(gpu.dynamic_texture_updates, 2);
  EXPECT_EQ(gpu.dynamic_texture_rows, genie::kMaxOcclusionRows + 1) << "the whole map once, then one row";
}

// spec/66 LGT-4: a row belongs to its light, not to its place in the list.
TEST(OcclusionPass, ALightKeepsItsRowWhenOthersComeAndGo) {
  mock_deferred_renderer gpu;
  const auto light = [](uint64_t id, float x) {
    std::vector<oc::edge> e;
    add_wall(e, x + 20.0f, 0, 5);
    genie::occlusion_light l = point_light(x, 0, 100, e);
    l.id = id;
    return l;
  };
  std::vector<genie::occlusion_light> lights{light(1, 0), light(2, 300), light(3, 600)};
  auto first = genie::build_occlusion_rows(gpu, kKey, lights, {128, 1.0f, 4096});
  EXPECT_EQ(first.rows_built, 3);

  // The first one is gone: the others are where they were, not rebuilt.
  lights = {light(3, 600), light(2, 300)};
  auto without = genie::build_occlusion_rows(gpu, kKey, lights, {128, 1.0f, 4096});
  EXPECT_EQ(without.rows_built, 0);
  EXPECT_EQ(without.rows[0].row, 2);
  EXPECT_EQ(without.rows[1].row, 1);

  // A new one takes the free row.
  lights = {light(4, 900), light(2, 300), light(3, 600)};
  auto added = genie::build_occlusion_rows(gpu, kKey, lights, {128, 1.0f, 4096});
  EXPECT_EQ(added.rows_built, 1);
  EXPECT_EQ(added.rows[0].row, 0);
  EXPECT_EQ(added.rows[1].row, 1);
  EXPECT_EQ(added.rows[2].row, 2);
}

// spec/66 LGT-4: with a known edge source the edges are not needed again.
TEST(OcclusionPass, AKnownEdgeSourceKeepsTheRowWithoutItsEdges) {
  mock_deferred_renderer gpu;
  const genie::occlusion_params params{128, 1.0f, 4096};
  std::vector<oc::edge> e;
  add_wall(e, 50, 0, 10);
  genie::occlusion_light light = point_light(0, 0, 200, e);
  light.id = 5;
  light.edge_source = 7;
  EXPECT_FALSE(genie::occlusion_row_kept(gpu, kKey, light, params)) << "nothing built yet";
  std::vector<genie::occlusion_light> lights{light};
  const auto first = genie::build_occlusion_rows(gpu, kKey, lights, params);

  light.edges.clear();
  ASSERT_TRUE(genie::occlusion_row_kept(gpu, kKey, light, params));
  lights = {light};
  const auto kept = genie::build_occlusion_rows(gpu, kKey, lights, params);
  EXPECT_EQ(kept.rows_built, 0);
  EXPECT_EQ(kept.rows[0].row, first.rows[0].row);
  EXPECT_EQ(kept.rows[0].edge_count, 4u);

  // Anything the row depends on asks for the edges again.
  genie::occlusion_light other = light;
  other.edge_source = 8;
  EXPECT_FALSE(genie::occlusion_row_kept(gpu, kKey, other, params));
  other = light;
  other.position.x = 1.0f;
  EXPECT_FALSE(genie::occlusion_row_kept(gpu, kKey, other, params));
  other = light;
  other.id = 6;
  EXPECT_FALSE(genie::occlusion_row_kept(gpu, kKey, other, params));
  other = light;
  other.edge_source = 0;
  EXPECT_FALSE(genie::occlusion_row_kept(gpu, kKey, other, params));
  EXPECT_FALSE(genie::occlusion_row_kept(gpu, kKey, light, {128, 2.0f, 4096}));
  EXPECT_FALSE(genie::occlusion_row_kept(gpu, kKey, light, {256, 1.0f, 4096}));
  EXPECT_FALSE(genie::occlusion_row_kept(gpu, kKey + 1, light, params));
}

TEST(OcclusionPass, RowsEncodeTheWallDistanceNormalisedByTheReach) {
  mock_deferred_renderer gpu;
  std::vector<oc::edge> e;
  add_wall(e, 50, 0, 10); // spans x 40..60 east of a light at the origin
  std::vector<genie::occlusion_light> lights;
  lights.push_back(point_light(0, 0, 200, e));
  const auto r = genie::build_occlusion_rows(gpu, kKey, lights, {256, 1.0f, 4096});
  ASSERT_EQ(r.rows.size(), 1u);
  EXPECT_FLOAT_EQ(r.rows[0].reach, 200.0f);
  EXPECT_EQ(r.rows[0].edge_count, 4u);
  EXPECT_EQ(r.rows[0].row, 0);
}

TEST(OcclusionPass, OnlyTheMapsRowsAreFilled) {
  mock_deferred_renderer gpu;
  std::vector<genie::occlusion_light> lights;
  for (int i = 0; i < 24; ++i) {
    std::vector<oc::edge> e;
    add_wall(e, 40.0f, static_cast<float>(i), 5);
    lights.push_back(point_light(0, static_cast<float>(i), 100, e));
  }
  const auto r = genie::build_occlusion_rows(gpu, kKey, lights, {128, 1.0f, 4096});
  ASSERT_EQ(r.rows.size(), 24u);
  for (int i = 0; i < genie::kMaxOcclusionRows; ++i)
    EXPECT_EQ(r.rows[static_cast<size_t>(i)].row, i);
  for (int i = genie::kMaxOcclusionRows; i < 24; ++i)
    EXPECT_EQ(r.rows[static_cast<size_t>(i)].row, -1);
}

TEST(OcclusionPass, EdgesBeyondTheLightsReachAreDroppedAndTheCapKeepsTheNearest) {
  mock_deferred_renderer gpu;
  std::vector<oc::edge> e;
  add_wall(e, 40, 0, 5, 1);
  add_wall(e, 900, 0, 5, 2); // outside a range of 100
  std::vector<genie::occlusion_light> lights;
  lights.push_back(point_light(0, 0, 100, e));
  EXPECT_EQ(genie::build_occlusion_rows(gpu, kKey, lights, {128, 1.0f, 4096}).rows[0].edge_count, 4u);

  std::vector<oc::edge> many;
  for (int i = 0; i < 10; ++i)
    add_wall(many, 30.0f + static_cast<float>(i) * 5.0f, 0, 1, i + 1);
  lights.clear();
  lights.push_back(point_light(0, 0, 100, many));
  const auto capped = genie::build_occlusion_rows(gpu, kKey, lights, {128, 1.0f, 16});
  EXPECT_EQ(capped.rows[0].edge_count, 16u);
  EXPECT_TRUE(capped.rows[0].dropped_edges);
}

TEST(OcclusionPass, ADirectionalFrameCoversTheViewAndTheUpstreamDistance) {
  mock_deferred_renderer gpu;
  std::vector<oc::edge> e;
  add_wall(e, 0, -300, 10); // 300 units upstream of the view
  genie::occlusion_light l;
  l.directional = true;
  l.travel = {0.0f, 1.0f};
  l.view = {{-100, -100}, {100, 100}};
  l.max_distance = 400.0f;
  l.edges = e;
  std::vector<genie::occlusion_light> lights;
  lights.push_back(l);
  const auto r = genie::build_occlusion_rows(gpu, kKey, lights, {128, 1.0f, 4096});
  ASSERT_EQ(r.rows.size(), 1u);
  EXPECT_EQ(r.rows[0].row, 0);
  EXPECT_EQ(r.rows[0].edge_count, 4u);
  EXPECT_FLOAT_EQ(r.rows[0].reach, 600.0f); // 200 of view + 400 upstream
  EXPECT_FLOAT_EQ(r.rows[0].frame.travel.y, 1.0f);
  EXPECT_FLOAT_EQ(r.rows[0].frame.origin.y, -500.0f);

  // The same wall beyond max_distance is ignored.
  lights[0].max_distance = 100.0f;
  lights[0].edges = e;
  EXPECT_EQ(genie::build_occlusion_rows(gpu, kKey + 1, lights, {128, 1.0f, 4096}).rows[0].edge_count, 0u);
}

TEST(OcclusionPass, QualityNamesParseAndTapsFollow) {
  using Q = genie::occlusion_quality;
  EXPECT_EQ(genie::parse_occlusion_quality("off"), Q::Off);
  EXPECT_EQ(genie::parse_occlusion_quality("hard"), Q::Hard);
  EXPECT_EQ(genie::parse_occlusion_quality("high"), Q::High);
  EXPECT_EQ(genie::parse_occlusion_quality("whatever"), Q::Soft);
  EXPECT_EQ(genie::occlusion_taps(Q::Hard), 1);
  EXPECT_EQ(genie::occlusion_taps(Q::Soft), 5);
  EXPECT_EQ(genie::occlusion_taps(Q::High), 13);
}
