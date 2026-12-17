// MIT License © 2026 Binary Dice Games
/// @file test_occlusion_map.cpp
/// @brief Pure-math tests for spec/50_light_occlusion/DESIGN.md sections 3.1
///        and 3.3.
#include "src/render/occlusion_map.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>

using namespace bdg::genie;
namespace oc = bdg::genie::occlusion;

namespace {

constexpr int kN = 1024;

std::vector<vec2> rect(float x0, float y0, float x1, float y1) {
  return {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
}

/// A 20x100 wall to the right of the origin: x in [100, 120], y in [-50, 50].
std::vector<oc::edge> wall(int id = 1, uint32_t mask = 1) {
  std::vector<oc::edge> e;
  oc::append_closed(e, rect(100, -50, 120, 50), id, mask);
  return e;
}

const oc::texel& at_angle(const std::vector<oc::texel>& row, float radians) {
  const int n = static_cast<int>(row.size());
  const float f = radians / (2.0f * oc::kPi) * static_cast<float>(n) - 0.5f;
  return row[static_cast<size_t>(oc::detail::wrap_index(std::lround(f), n))];
}

} // namespace

TEST(OcclusionMap, WallGivesAnalyticEnterAndExit) {
  const auto row = oc::build_point_row(wall(), {0, 0}, 1, 1.0f, kN);
  const oc::texel& t = at_angle(row, 0.0f); // straight at the wall
  ASSERT_LT(t.enter, oc::kNoHit);
  EXPECT_NEAR(t.enter, 100.0f, 0.5f);
  EXPECT_NEAR(t.exit, 120.0f, 0.5f);

  // 0.3 rad: x = 100 / cos(a) along the ray.
  const oc::texel& u = at_angle(row, 0.3f);
  EXPECT_NEAR(u.enter, 100.0f / std::cos(0.3f), 0.8f);
  EXPECT_NEAR(u.exit, 120.0f / std::cos(0.3f), 0.8f);
}

TEST(OcclusionMap, RaysOutsideTheAngularSpanSeeNothing) {
  const auto row = oc::build_point_row(wall(), {0, 0}, 1, 1.0f, kN);
  // The wall's corners are at atan2(50, 100) = 0.4636 rad.
  EXPECT_EQ(at_angle(row, 0.6f).enter, oc::kNoHit);
  EXPECT_EQ(at_angle(row, oc::kPi).enter, oc::kNoHit);
  EXPECT_EQ(at_angle(row, -0.6f).exit, oc::kNoHit);
}

TEST(OcclusionMap, VisibilityIsLitBeforeAndInsideDarkBeyond) {
  const auto row = oc::build_point_row(wall(), {0, 0}, 1, 1.0f, kN);
  EXPECT_FLOAT_EQ(oc::point_visibility(row, {0, 0}, {50, 0}, 1.0f), 1.0f);   // before
  EXPECT_FLOAT_EQ(oc::point_visibility(row, {0, 0}, {110, 0}, 1.0f), 1.0f);  // inside: lit
  EXPECT_FLOAT_EQ(oc::point_visibility(row, {0, 0}, {119.5f, 0}, 1.0f), 1.0f); // bias
  EXPECT_FLOAT_EQ(oc::point_visibility(row, {0, 0}, {150, 0}, 1.0f), 0.0f);  // beyond
  EXPECT_FLOAT_EQ(oc::point_visibility(row, {0, 0}, {150, 90}, 1.0f), 1.0f); // past the wall's end
}

TEST(OcclusionMap, OpenSegmentHasZeroThickness) {
  std::vector<oc::edge> e;
  oc::append_open(e, {{100, -50}, {100, 50}}, 1, 1);
  const auto row = oc::build_point_row(e, {0, 0}, 1, 1.0f, kN);
  const oc::texel& t = at_angle(row, 0.0f);
  EXPECT_NEAR(t.enter, 100.0f, 0.5f);
  EXPECT_NEAR(t.exit, t.enter, 1e-3f);
  EXPECT_FLOAT_EQ(oc::point_visibility(row, {0, 0}, {99, 0}, 1.0f), 1.0f);
  EXPECT_FLOAT_EQ(oc::point_visibility(row, {0, 0}, {105, 0}, 1.0f), 0.0f);
}

TEST(OcclusionMap, WindingIsNormalized) {
  std::vector<oc::edge> cw;
  std::vector<oc::edge> ccw;
  auto r = rect(100, -50, 120, 50);
  oc::append_closed(cw, r, 1, 1);
  std::reverse(r.begin(), r.end());
  oc::append_closed(ccw, r, 1, 1);
  const auto a = oc::build_point_row(cw, {0, 0}, 1, 1.0f, kN);
  const auto b = oc::build_point_row(ccw, {0, 0}, 1, 1.0f, kN);
  EXPECT_EQ(at_angle(a, 0.1f).enter, at_angle(b, 0.1f).enter);
  EXPECT_EQ(at_angle(a, 0.1f).exit, at_angle(b, 0.1f).exit);
}

TEST(OcclusionMap, CullModeDropsEdgesBySideOfTheLight) {
  // A single open segment x = 100 whose outward normal (e.y, -e.x) for
  // a=(100,-50) b=(100,50) is (100, 0): +x. A light at x = 0 is on its inner side.
  auto make = [](oc::cull_mode c) {
    std::vector<oc::edge> e;
    oc::append_open(e, {{100, -50}, {100, 50}}, 1, 1, c);
    return e;
  };
  const vec2 origin{0, 0};
  EXPECT_LT(at_angle(oc::build_point_row(make(oc::cull_mode::disabled), origin, 1, 1, kN), 0).enter, oc::kNoHit);
  EXPECT_EQ(at_angle(oc::build_point_row(make(oc::cull_mode::clockwise), origin, 1, 1, kN), 0).enter,
      oc::kNoHit); // inner side seen: culled
  EXPECT_LT(at_angle(oc::build_point_row(make(oc::cull_mode::counter_clockwise), origin, 1, 1, kN), 0).enter,
      oc::kNoHit);
  // From the other side the roles swap.
  const vec2 far_side{200, 0};
  EXPECT_LT(at_angle(oc::build_point_row(make(oc::cull_mode::clockwise), far_side, 1, 1, kN), oc::kPi).enter,
      oc::kNoHit);
  EXPECT_EQ(
      at_angle(oc::build_point_row(make(oc::cull_mode::counter_clockwise), far_side, 1, 1, kN), oc::kPi).enter,
      oc::kNoHit);
}

TEST(OcclusionMap, LightInsideAPolygonIgnoresIt) {
  const auto row = oc::build_point_row(wall(), {110, 0}, 1, 1.0f, kN);
  for (const oc::texel& t : row) {
    ASSERT_EQ(t.enter, oc::kNoHit);
  }
}

TEST(OcclusionMap, LightOnTheEdgeWithinBiasIgnoresIt) {
  const auto row = oc::build_point_row(wall(), {99.5f, 0}, 1, 1.0f, kN);
  EXPECT_EQ(at_angle(row, 0.0f).enter, oc::kNoHit);
  const auto far_row = oc::build_point_row(wall(), {90.0f, 0}, 1, 1.0f, kN);
  EXPECT_LT(at_angle(far_row, 0.0f).enter, oc::kNoHit);
}

TEST(OcclusionMap, RingHoleIsOutsideSoLightInsideTheHoleStillSeesTheWalls) {
  std::vector<oc::edge> e;
  oc::append_closed(e, rect(-100, -100, 100, 100), 1, 1);
  oc::append_closed(e, rect(-50, -50, 50, 50), 1, 1);
  const auto ids = oc::polygons_containing(e, {0, 0}, 1.0f);
  EXPECT_TRUE(ids.empty()); // in the hole
  EXPECT_EQ(oc::polygons_containing(e, {75, 0}, 1.0f).size(), 1u);
}

TEST(OcclusionMap, TouchingSquaresAreOneSolid) {
  std::vector<oc::edge> e;
  oc::append_closed(e, rect(100, -50, 120, 50), 1, 1);
  oc::append_closed(e, rect(120, -50, 140, 50), 2, 1);
  const auto row = oc::build_point_row(e, {0, 0}, 1, 1.0f, kN);
  const oc::texel& t = at_angle(row, 0.0f);
  EXPECT_NEAR(t.enter, 100.0f, 0.5f);
  EXPECT_NEAR(t.exit, 140.0f, 0.5f);
  EXPECT_FLOAT_EQ(oc::point_visibility(row, {0, 0}, {130, 0}, 1.0f), 1.0f);
  EXPECT_FLOAT_EQ(oc::point_visibility(row, {0, 0}, {150, 0}, 1.0f), 0.0f);
}

TEST(OcclusionMap, MasksFilterOccluders) {
  EXPECT_EQ(at_angle(oc::build_point_row(wall(1, 0b10), {0, 0}, 0b01, 1, kN), 0).enter, oc::kNoHit);
  EXPECT_LT(at_angle(oc::build_point_row(wall(1, 0b11), {0, 0}, 0b01, 1, kN), 0).enter, oc::kNoHit);
}

TEST(OcclusionMap, EncodeRoundTripsWithinOneStep) {
  const float reach = 1000.0f;
  for (float d : {0.0f, 1.0f, 123.456f, 999.9f}) {
    const float back = oc::decode_distance(oc::encode_distance(d, reach), reach);
    EXPECT_NEAR(back, d, reach / 65534.0f);
  }
  EXPECT_EQ(oc::encode_distance(oc::kNoHit, reach), oc::kEncodedNone);
  EXPECT_EQ(oc::encode_distance(1500.0f, reach), oc::kEncodedNone);

  uint8_t px[4];
  oc::encode_texel({100.0f, 120.0f}, reach, px);
  const oc::texel t = oc::decode_texel(px, reach);
  EXPECT_NEAR(t.enter, 100.0f, 0.02f);
  EXPECT_NEAR(t.exit, 120.0f, 0.02f);
  oc::encode_texel({}, reach, px);
  EXPECT_EQ(oc::decode_texel(px, reach).exit, oc::kNoHit);
}

TEST(OcclusionMap, RowWrapsAtTheAngleZeroSeam) {
  // A wall straddling +x: its rays fall on both the first and the last samples.
  const auto row = oc::build_point_row(wall(), {0, 0}, 1, 1.0f, kN);
  EXPECT_NEAR(row.front().enter, 100.0f, 1.0f);
  EXPECT_NEAR(row.back().enter, 100.0f, 1.0f);
  EXPECT_FLOAT_EQ(oc::point_visibility(row, {0, 0}, {150, 0}, 1.0f), 0.0f);
  EXPECT_FLOAT_EQ(oc::point_visibility(row, {0, 0}, {150, 1.0f}, 1.0f), 0.0f);
  EXPECT_FLOAT_EQ(oc::point_visibility(row, {0, 0}, {150, -1.0f}, 1.0f), 0.0f);
}

TEST(OcclusionMap, WallBehindTheLightAtAnglePi) {
  std::vector<oc::edge> e;
  oc::append_closed(e, rect(-120, -50, -100, 50), 1, 1);
  const auto row = oc::build_point_row(e, {0, 0}, 1, 1.0f, kN);
  EXPECT_NEAR(at_angle(row, oc::kPi).enter, 100.0f, 0.5f);
  EXPECT_FLOAT_EQ(oc::point_visibility(row, {0, 0}, {-150, 0}, 1.0f), 0.0f);
}

TEST(OcclusionMap, OverlappingShapesUnionTheirSolid) {
  // A: x 100..120, B: x 110..140 (overlapping): the solid ends at 140.
  std::vector<oc::edge> e;
  oc::append_closed(e, rect(100, -50, 120, 50), 1, 1);
  oc::append_closed(e, rect(110, -50, 140, 50), 2, 1);
  const auto row = oc::build_point_row(e, {0, 0}, 1, 1.0f, kN);
  EXPECT_NEAR(at_angle(row, 0).enter, 100.0f, 0.5f);
  EXPECT_NEAR(at_angle(row, 0).exit, 140.0f, 0.5f);
  EXPECT_FLOAT_EQ(oc::point_visibility(row, {0, 0}, {130, 0}, 1.0f), 1.0f); // inside the union
}

TEST(OcclusionMap, TouchingShapesWithATinyGapStillMerge) {
  std::vector<oc::edge> e;
  oc::append_closed(e, rect(100, -50, 120, 50), 1, 1);
  oc::append_closed(e, rect(120.002f, -50, 140, 50), 2, 1);
  const auto row = oc::build_point_row(e, {0, 0}, 1, 1.0f, kN);
  EXPECT_NEAR(at_angle(row, 0).exit, 140.0f, 0.5f);
}

TEST(OcclusionMap, CullModeIgnoredOnClosedPolygons) {
  std::vector<oc::edge> e;
  oc::append_closed(e, rect(100, -50, 120, 50), 1, 1, oc::cull_mode::counter_clockwise);
  const auto row = oc::build_point_row(e, {0, 0}, 1, 1.0f, kN);
  EXPECT_NEAR(at_angle(row, 0).enter, 100.0f, 0.5f);
  EXPECT_NEAR(at_angle(row, 0).exit, 120.0f, 0.5f);
}

TEST(OcclusionMap, EdgeInsideASolidIsIgnoredByAnOpenOutline) {
  std::vector<oc::edge> e;
  oc::append_closed(e, rect(100, -50, 120, 50), 1, 1);
  oc::append_open(e, {{110, -50}, {110, 50}}, 2, 1);
  const auto row = oc::build_point_row(e, {0, 0}, 1, 1.0f, kN);
  EXPECT_NEAR(at_angle(row, 0).enter, 100.0f, 0.5f);
  EXPECT_NEAR(at_angle(row, 0).exit, 120.0f, 0.5f);
}

TEST(OcclusionMap, DirectionalRowMeasuresAlongTheTravel) {
  oc::directional_frame fr;
  fr.origin = {0, -200}; // start line 200 above the wall, light travels down
  fr.travel = {0, 1};
  fr.s_min = -200;
  fr.s_max = 200;
  std::vector<oc::edge> e;
  oc::append_closed(e, rect(-50, 0, 50, 20), 1, 1);
  const auto row = oc::build_directional_row(e, fr, 1, kN);
  // The wall's top is 200 below the start line, its bottom 220.
  const float s_mid = fr.s_min + (kN / 2 + 0.5f) / kN * (fr.s_max - fr.s_min);
  (void)s_mid;
  const oc::texel& t = row[kN / 2];
  EXPECT_NEAR(t.enter, 200.0f, 0.01f);
  EXPECT_NEAR(t.exit, 220.0f, 0.01f);
  EXPECT_EQ(row[10].enter, oc::kNoHit);
  EXPECT_FLOAT_EQ(oc::directional_visibility(row, fr, {0, -100}, 1.0f), 1.0f);
  EXPECT_FLOAT_EQ(oc::directional_visibility(row, fr, {0, 100}, 1.0f), 0.0f);
  EXPECT_FLOAT_EQ(oc::directional_visibility(row, fr, {150, 100}, 1.0f), 1.0f);
}

TEST(OcclusionMap, DirectionalAtAnAngle) {
  // Light travelling along +x: perp = (0, 1), so lateral offset is world y.
  oc::directional_frame fr;
  fr.origin = {-100, 0};
  fr.travel = {1, 0};
  fr.s_min = -100;
  fr.s_max = 100;
  std::vector<oc::edge> e;
  oc::append_closed(e, rect(0, -20, 10, 20), 1, 1);
  const auto row = oc::build_directional_row(e, fr, 1, kN);
  EXPECT_NEAR(row[kN / 2].enter, 100.0f, 0.01f);
  EXPECT_FLOAT_EQ(oc::directional_visibility(row, fr, {50, 0}, 1.0f), 0.0f);
  EXPECT_FLOAT_EQ(oc::directional_visibility(row, fr, {50, 60}, 1.0f), 1.0f);
}

TEST(OcclusionMap, CapKeepsTheNearestEdges) {
  std::vector<oc::edge> e;
  for (int i = 0; i < 10; ++i) {
    e.push_back({{float(i * 10), 0}, {float(i * 10), 5}, i, false, oc::cull_mode::disabled, 1});
  }
  EXPECT_FALSE(oc::cap_edges_nearest(e, {0, 0}, 20));
  EXPECT_TRUE(oc::cap_edges_nearest(e, {0, 0}, 3));
  ASSERT_EQ(e.size(), 3u);
  EXPECT_EQ(e[0].polygon, 0);
  EXPECT_EQ(e[2].polygon, 2);
}

// ── Cost (spec/50_light_occlusion/PLAN.md step 8) ────────────────────────────

TEST(OcclusionMapCost, SixteenRowsOf256EdgesAt1024SamplesStayFarUnderAFrame) {
  using clock = std::chrono::steady_clock;
  std::vector<oc::edge> edges;
  // 64 small closed squares (256 edges) scattered around the light.
  for (int i = 0; i < 64; ++i) {
    const float a = static_cast<float>(i) * 0.61f;
    const float r = 60.0f + static_cast<float>(i % 16) * 25.0f;
    const float cx = std::cos(a) * r, cy = std::sin(a) * r;
    oc::append_closed(edges, {{cx - 6, cy - 6}, {cx + 6, cy - 6}, {cx + 6, cy + 6}, {cx - 6, cy + 6}}, i + 1, 1u);
  }
  ASSERT_EQ(edges.size(), 256u);
  const auto start = clock::now();
  size_t sink = 0;
  for (int light = 0; light < 16; ++light)
    sink += oc::build_point_row(edges, {static_cast<float>(light), 0.0f}, 1u, 1.0f, 1024).size();
  const double ms = std::chrono::duration<double, std::milli>(clock::now() - start).count();
  EXPECT_EQ(sink, 16u * 1024u);
  std::printf("[ measure ] 16 point rows, 256 edges, 1024 samples: %.2f ms (%.3f ms per row)\n", ms, ms / 16.0);
  EXPECT_LT(ms, 400.0); // generous: Debug builds on a loaded machine
}
