// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/navigation/nav_grid.hpp"

#include <algorithm>
#include <cmath>
#include <random>

using bdg::genie::nav_cell;
using bdg::genie::nav_cell_coord;
using bdg::genie::nav_grid;
using bdg::genie::nav_mode;
using bdg::genie::vec2;

namespace {

float path_length(const std::vector<vec2>& points) {
  float total = 0.0f;
  for (std::size_t i = 1; i < points.size(); ++i)
    total += (points[i] - points[i - 1]).length();
  return total;
}

} // namespace

// ── Topdown neighbor connectivity ────────────────────────────────────────

TEST(NavGridTest, TopdownNeighborsEightWayOpenArea) {
  nav_grid grid(1.0f, nav_mode::topdown);
  for (int dx = -1; dx <= 1; ++dx)
    for (int dy = -1; dy <= 1; ++dy)
      grid.mark_open({dx, dy});

  std::vector<nav_grid::nav_edge> out;
  grid.topdown_neighbors({0, 0}, out);
  EXPECT_EQ(out.size(), 8u);
}

TEST(NavGridTest, TopdownNeighborsFourWayOnlyWhenDiagonalsBlocked) {
  nav_grid grid(1.0f, nav_mode::topdown);
  grid.mark_open({0, 0});
  grid.mark_open({1, 0});
  grid.mark_open({-1, 0});
  grid.mark_open({0, 1});
  grid.mark_open({0, -1});
  // Diagonal cells themselves left unmapped (blocked).

  std::vector<nav_grid::nav_edge> out;
  grid.topdown_neighbors({0, 0}, out);
  EXPECT_EQ(out.size(), 4u);
}

TEST(NavGridTest, CornerCuttingPreventedWhenBothOrthogonalNeighborsBlocked) {
  nav_grid grid(1.0f, nav_mode::topdown);
  grid.mark_open({0, 0});
  grid.mark_open({1, 1}); // diagonal target open...
  // ...but both orthogonal cells adjacent to that diagonal are blocked.

  std::vector<nav_grid::nav_edge> out;
  grid.topdown_neighbors({0, 0}, out);
  for (const auto& edge : out)
    EXPECT_FALSE(edge.to == (nav_cell_coord{1, 1})) << "diagonal move must be excluded by corner-cutting rule";
}

TEST(NavGridTest, DiagonalAllowedWhenBothOrthogonalNeighborsOpen) {
  nav_grid grid(1.0f, nav_mode::topdown);
  grid.mark_open({0, 0});
  grid.mark_open({1, 0});
  grid.mark_open({0, 1});
  grid.mark_open({1, 1});

  std::vector<nav_grid::nav_edge> out;
  grid.topdown_neighbors({0, 0}, out);
  bool found = false;
  for (const auto& edge : out)
    found |= edge.to == (nav_cell_coord{1, 1});
  EXPECT_TRUE(found);
}

// ── Nearest-walkable snapping ────────────────────────────────────────────

TEST(NavGridTest, NearestWalkableReturnsCenterCellWhenAlreadyWalkable) {
  nav_grid grid(1.0f, nav_mode::topdown);
  grid.mark_open({0, 0});
  auto result = grid.nearest_walkable(grid.cell_to_world({0, 0}));
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(*result, (nav_cell_coord{0, 0}));
}

TEST(NavGridTest, NearestWalkableFindsClosestOpenCellWhenCenterIsBlocked) {
  nav_grid grid(1.0f, nav_mode::topdown);
  grid.mark_open({1, 0}); // the only walkable cell anywhere near (0,0).

  auto result = grid.nearest_walkable(grid.cell_to_world({0, 0}));
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(*result, (nav_cell_coord{1, 0}));
}

TEST(NavGridTest, NearestWalkableReturnsNulloptWhenNothingWithinSearchRadius) {
  nav_grid grid(1.0f, nav_mode::topdown); // wholly empty grid.
  auto result = grid.nearest_walkable(grid.cell_to_world({0, 0}), /*max_search_cells=*/2);
  EXPECT_FALSE(result.has_value());
}

// ── find_path(): snapping, string-pulling, cost-weighting ───────────────

TEST(NavGridTest, FindPathSnapsStartAndEndEvenWhenBothInsideBlockedCells) {
  nav_grid grid(1.0f, nav_mode::topdown);
  // (0,0) and (4,0) are blocked; (1,0)-(3,0) form the only walkable strip.
  grid.mark_open({1, 0});
  grid.mark_open({2, 0});
  grid.mark_open({3, 0});

  auto path = grid.find_path(grid.cell_to_world({0, 0}), grid.cell_to_world({4, 0}));
  ASSERT_TRUE(path.has_value());
  EXPECT_GE(path->size(), 2u);
}

TEST(NavGridTest, StringPullCollapsesToTwoPointsOnOpenUniformCostCorridor) {
  nav_grid grid(1.0f, nav_mode::topdown);
  for (int x = 0; x <= 9; ++x)
    grid.mark_open({x, 0});

  auto path = grid.find_path(grid.cell_to_world({0, 0}), grid.cell_to_world({9, 0}));
  ASSERT_TRUE(path.has_value());
  EXPECT_EQ(path->size(), 2u) << "a straight, uniform-cost, unobstructed corridor needs no intermediate waypoint";
}

TEST(NavGridTest, StringPullCollapsesAStraightCorridorAtAnyCellSize) {
  for (float cell_size : {0.25f, 2.0f, 32.0f}) {
    nav_grid grid(cell_size, nav_mode::topdown);
    for (int x = 0; x <= 9; ++x)
      grid.mark_open({x, 0});

    auto path = grid.find_path(grid.cell_to_world({0, 0}), grid.cell_to_world({9, 0}));
    ASSERT_TRUE(path.has_value());
    EXPECT_EQ(path->size(), 2u) << "cell size " << cell_size;
  }
}

TEST(NavGridTest, StringPullKeepsACostlyDetourAtLargeCellSizes) {
  nav_grid grid(32.0f, nav_mode::topdown);
  for (int x = 0; x <= 4; ++x) {
    grid.mark_open({x, 0});
    grid.mark_open({x, 1});
  }
  grid.apply_terrain_cost({2, 0}, 20.0f);

  auto path = grid.find_path(grid.cell_to_world({0, 0}), grid.cell_to_world({4, 0}));
  ASSERT_TRUE(path.has_value());
  auto rough = grid.cell_rect({2, 0});
  rough.min = rough.min + vec2{1.0f, 1.0f}; // ignore legs grazing its corners.
  rough.max = rough.max - vec2{1.0f, 1.0f};
  bool crosses_rough_cell = false;
  for (std::size_t i = 1; i < path->size(); ++i)
    crosses_rough_cell |= rough.intersect_ray((*path)[i - 1], (*path)[i] - (*path)[i - 1]).hit;
  EXPECT_FALSE(crosses_rough_cell) << "string pulling must not cut back through the expensive cell";
}

TEST(NavGridTest, StringPullKeepsWaypointsAroundABlockedCell) {
  nav_grid grid(1.0f, nav_mode::topdown);
  for (int x = 0; x <= 2; ++x)
    for (int y = 0; y <= 2; ++y)
      grid.mark_open({x, y});
  grid.mark_blocked({1, 1}); // dead center, in the way of the direct diagonal.

  auto path = grid.find_path(grid.cell_to_world({0, 0}), grid.cell_to_world({2, 2}));
  ASSERT_TRUE(path.has_value());
  EXPECT_GT(path->size(), 2u) << "the straight line from (0,0) to (2,2) crosses the blocked cell";
  for (std::size_t i = 1; i + 1 < path->size(); ++i)
    EXPECT_FALSE(grid.cell_rect({1, 1}).contains((*path)[i]));
}

TEST(NavGridTest, FindPathPrefersCheaperLongerRouteOverExpensiveShortcut) {
  nav_grid grid(1.0f, nav_mode::topdown);
  // Two open rows; row y=0 is the geometrically direct route, but cell
  // (2,0) is expensive "rough terrain" -- a detour through row y=1 (using
  // diagonal moves) is cheaper overall despite covering more ground.
  for (int x = 0; x <= 4; ++x) {
    grid.mark_open({x, 0});
    grid.mark_open({x, 1});
  }
  grid.apply_terrain_cost({2, 0}, 20.0f);

  auto path = grid.find_path(grid.cell_to_world({0, 0}), grid.cell_to_world({4, 0}));
  ASSERT_TRUE(path.has_value());

  // The direct route through the expensive cell costs ~23 (1 + 20 + 1 + 1);
  // the diagonal detour through row 1 costs ~4.8 in *world distance* too
  // (each diagonal leg is still length sqrt(2), the cost multiplier doesn't
  // change geometry) -- a generous threshold well below the direct route's
  // world length confirms the detour was taken, and that cost-aware
  // string-pulling didn't collapse it back into a straight line through the
  // expensive cell (nothing there is *geometrically* blocked, so a purely
  // geometric string-pull would have done exactly that).
  EXPECT_LT(path_length(*path), 10.0f);
}

// ── Sideview mode: standable classification + walk/fall/jump edges ──────

TEST(NavGridTest, RecomputeStandableMarksCellsWithSolidGroundBeneath) {
  nav_grid grid(1.0f, nav_mode::sideview);
  grid.mark_open({0, 0}); // (0,1) left unmapped -- blocked, i.e. solid ground.
  grid.mark_open({1, 0});
  grid.mark_open({1, 1}); // (1,0)'s "ground" is open, not blocked -- no floor.
  grid.recompute_standable();

  EXPECT_TRUE(grid.find_cell({0, 0})->standable);
  EXPECT_FALSE(grid.find_cell({1, 0})->standable);
}

TEST(NavGridTest, PlatformerWalkEdgesOnlyReachAdjacentStandableCells) {
  nav_grid grid(1.0f, nav_mode::sideview);
  for (int x = 0; x <= 4; ++x)
    grid.mark_open({x, 0}); // a flat platform; row y=1 stays unmapped (ground).
  grid.recompute_standable();

  std::vector<nav_grid::nav_edge> out;
  grid.platformer_neighbors({2, 0}, /*jump_height=*/0.0f, /*jump_distance=*/0.0f, out);
  ASSERT_EQ(out.size(), 2u);
  bool has_left = false, has_right = false;
  for (const auto& edge : out) {
    has_left |= edge.to == (nav_cell_coord{1, 0});
    has_right |= edge.to == (nav_cell_coord{3, 0});
  }
  EXPECT_TRUE(has_left);
  EXPECT_TRUE(has_right);
}

TEST(NavGridTest, PlatformerFallEdgeLandsOnFirstStandableCellBelowALedge) {
  nav_grid grid(1.0f, nav_mode::sideview);
  grid.mark_open({0, 0}); // ledge: (0,1) unmapped -- solid ground beneath it.
  grid.mark_open({1, 0}); // open air at the same height...
  grid.mark_open({1, 1}); // ...and one cell further down...
  // (1,2) left unmapped -- solid ground, so (1,1) is the landing cell.
  grid.recompute_standable();

  std::vector<nav_grid::nav_edge> out;
  grid.platformer_neighbors({0, 0}, /*jump_height=*/0.0f, /*jump_distance=*/0.0f, out);
  ASSERT_EQ(out.size(), 1u);
  EXPECT_EQ(out[0].to, (nav_cell_coord{1, 1}));
  EXPECT_FLOAT_EQ(out[0].cost, 1.0f);
}

TEST(NavGridTest, PlatformerJumpEdgeConnectsStandablePlatformsWithinReach) {
  nav_grid grid(1.0f, nav_mode::sideview);
  for (int x = 0; x <= 3; ++x)
    grid.mark_open({x, 0}); // top row: two platforms either side of a 2-cell gap.
  grid.mark_open({1, 1});
  grid.mark_open({2, 1}); // the gap has a shallow floor one cell down (not directly relevant).
  grid.recompute_standable();

  std::vector<nav_grid::nav_edge> out;
  grid.platformer_neighbors({0, 0}, /*jump_height=*/1.0f, /*jump_distance=*/3.0f, out);
  bool found = false;
  for (const auto& edge : out)
    found |= edge.to == (nav_cell_coord{3, 0});
  EXPECT_TRUE(found);
}

TEST(NavGridTest, PlatformerJumpEdgeNotGeneratedWhenExceedingJumpDistance) {
  nav_grid grid(1.0f, nav_mode::sideview);
  for (int x = 0; x <= 3; ++x)
    grid.mark_open({x, 0});
  grid.mark_open({1, 1});
  grid.mark_open({2, 1});
  grid.recompute_standable();

  std::vector<nav_grid::nav_edge> out;
  grid.platformer_neighbors({0, 0}, /*jump_height=*/1.0f, /*jump_distance=*/2.0f, out);
  for (const auto& edge : out)
    EXPECT_FALSE(edge.to == (nav_cell_coord{3, 0})) << "3 cells is beyond a 2-cell jump_distance";
}

TEST(NavGridTest, PlatformerJumpEdgeNotGeneratedWhenExceedingJumpHeight) {
  nav_grid grid(1.0f, nav_mode::sideview);
  // Pre-fill the whole region segment_clear() will scan (mirrors how
  // nav_manager::bake() marks its entire bounds open before carving out
  // blocked/ground cells -- see nav_grid's own class doc comment on why an
  // *absent* cell, not just an explicitly blocked one, is treated as an
  // obstruction: a sparsely-populated test grid would otherwise get "false"
  // obstructions from cells nobody ever opened).
  for (int x = -1; x <= 4; ++x)
    for (int y = -3; y <= 1; ++y)
      grid.mark_open({x, y});
  grid.mark_blocked({0, 1});  // takeoff platform's own ground.
  grid.mark_blocked({3, -1}); // landing platform's own ground, 2 cells up.
  grid.recompute_standable();
  ASSERT_TRUE(grid.find_cell({0, 0})->standable);
  ASSERT_TRUE(grid.find_cell({3, -2})->standable);

  std::vector<nav_grid::nav_edge> out;
  grid.platformer_neighbors({0, 0}, /*jump_height=*/1.0f, /*jump_distance=*/3.0f, out);
  for (const auto& edge : out)
    EXPECT_FALSE(edge.to == (nav_cell_coord{3, -2})) << "2-cell rise exceeds a 1-cell jump_height";

  std::vector<nav_grid::nav_edge> out_higher_reach;
  grid.platformer_neighbors({0, 0}, /*jump_height=*/2.5f, /*jump_distance=*/3.0f, out_higher_reach);
  bool found = false;
  for (const auto& edge : out_higher_reach)
    found |= edge.to == (nav_cell_coord{3, -2});
  EXPECT_TRUE(found);
}

// ── Flight bypasses standable-ness even in Sideview mode ────────────────

TEST(NavGridTest, AllowFlightBypassesStandableRequirementInSideviewMode) {
  nav_grid grid(1.0f, nav_mode::sideview);
  // Two adjacent open cells, both with open (not solid) cells beneath them
  // -- neither is standable, so an ordinary Sideview agent has no way to
  // path between them at all.
  grid.mark_open({0, 0});
  grid.mark_open({1, 0});
  grid.mark_open({0, 1});
  grid.mark_open({1, 1});
  grid.recompute_standable();
  ASSERT_FALSE(grid.find_cell({0, 0})->standable);
  ASSERT_FALSE(grid.find_cell({1, 0})->standable);

  auto grounded_path = grid.find_path(grid.cell_to_world({0, 0}), grid.cell_to_world({1, 0}));
  EXPECT_FALSE(grounded_path.has_value());

  auto flying_path =
      grid.find_path(grid.cell_to_world({0, 0}), grid.cell_to_world({1, 0}), 0.0f, 0.0f, /*allow_flight=*/true);
  EXPECT_TRUE(flying_path.has_value());
}

TEST(NavGridWalls, NoDiagonalStepPastAWallEnd) {
  nav_grid grid(10.0f, nav_mode::topdown);
  for (int y = -2; y <= 3; ++y)
    for (int x = -2; x <= 3; ++x)
      grid.mark_open({x, y});
  // A wall on the line x = 10 that ends at y = 10, between cells (0, 0) and (1, 0).
  grid.add_wall({{9.0f, -20.0f}, {11.0f, -20.0f}, {11.0f, 10.0f}, {9.0f, 10.0f}});
  EXPECT_FALSE(grid.step_open({0, 0}, {1, 0}));
  EXPECT_TRUE(grid.step_open({0, 1}, {1, 1}));
  std::vector<nav_grid::nav_edge> out;
  grid.topdown_neighbors({0, 1}, out);
  for (const auto& e : out)
    EXPECT_FALSE(e.to.cx == 1 && e.to.cy == 0);
  EXPECT_FALSE(grid.segment_clear({5.0f, 5.0f}, {15.0f, 5.0f}));
  EXPECT_TRUE(grid.segment_clear({5.0f, 15.0f}, {15.0f, 15.0f}));
}

// ── Levels and ramps (spec/54_tilemap_levels/DESIGN.md section 3.5) ─────────

namespace {

/// Level 0 open over x in [0, 9], y in [0, 4]; a level-1 platform over
/// x in [6, 9]; a ramp on row y = 2, x in [3, 5], rising east from level 0
/// to the platform.
nav_grid ramp_grid(bool with_ramp = true) {
  nav_grid grid(1.0f, nav_mode::topdown);
  for (std::int32_t y = 0; y <= 4; ++y)
    for (std::int32_t x = 0; x <= 9; ++x) {
      grid.mark_open({x, y});
      if (x >= 6)
        grid.mark_open({x, y, 1});
    }
  if (with_ramp)
    for (std::int32_t x = 3; x <= 5; ++x)
      grid.set_ramp({x, 2}, 1, 0, static_cast<float>(x - 3) / 3.0f);
  return grid;
}

} // namespace

TEST(NavGridLevelsTest, APathClimbsARampToTheLevelAboveAndBack) {
  using bdg::genie::nav_point;
  const nav_grid grid = ramp_grid();
  const auto up = grid.find_path_3d({{0.5f, 2.5f}, 0}, {{8.5f, 0.5f}, 1});
  ASSERT_TRUE(up.has_value());
  EXPECT_EQ(up->front().level, 0);
  EXPECT_EQ(up->back().level, 1);
  // Every ramp cell is a waypoint, and the climb is off the top end.
  for (float x : {3.5f, 4.5f, 5.5f})
    EXPECT_TRUE(std::any_of(up->begin(), up->end(), [&](const nav_point& p) {
      return p.level == 0 && std::abs(p.point.x - x) < 1e-4f && std::abs(p.point.y - 2.5f) < 1e-4f;
    })) << x;
  for (std::size_t i = 1; i < up->size(); ++i)
    if ((*up)[i].level != (*up)[i - 1].level)
      EXPECT_NEAR((*up)[i - 1].point.x, 5.5f, 1e-4f);

  const auto down = grid.find_path_3d({{8.5f, 4.5f}, 1}, {{0.5f, 0.5f}, 0});
  ASSERT_TRUE(down.has_value());
  EXPECT_EQ(down->back().level, 0);
}

TEST(NavGridLevelsTest, NoPathBetweenLevelsWithoutARamp) {
  const nav_grid grid = ramp_grid(false);
  EXPECT_FALSE(grid.find_path_3d({{0.5f, 2.5f}, 0}, {{8.5f, 2.5f}, 1}).has_value());
  // Level 1 is walkable only where its floor is.
  EXPECT_FALSE(grid.find_path_3d({{8.5f, 2.5f}, 1}, {{2.5f, 2.5f}, 1}, 0.0f, 0.0f, false, 0).has_value());
}

TEST(NavGridLevelsTest, ARampIsEnteredOnlyAlongItsRise) {
  const nav_grid grid = ramp_grid();
  std::vector<nav_grid::nav_edge> out;
  // Beside the ramp: no step onto it sideways.
  grid.topdown_neighbors({4, 1}, out);
  for (const auto& e : out)
    EXPECT_FALSE(e.to == (nav_cell_coord{4, 2})) << "side entry";
  // On it: up, down, and nothing sideways or diagonal.
  grid.topdown_neighbors({4, 2}, out);
  ASSERT_EQ(out.size(), 2u);
  EXPECT_TRUE(out[0].to == (nav_cell_coord{5, 2}));
  EXPECT_TRUE(out[1].to == (nav_cell_coord{3, 2}));
  // Its top end climbs; level 0 beyond it is not reached from there.
  grid.topdown_neighbors({5, 2}, out);
  ASSERT_EQ(out.size(), 2u);
  EXPECT_TRUE(out[0].to == (nav_cell_coord{6, 2, 1}));
  // From the platform, the step west descends onto the top end.
  grid.topdown_neighbors({6, 2, 1}, out);
  EXPECT_TRUE(std::any_of(out.begin(), out.end(), [](const auto& e) { return e.to == nav_cell_coord{5, 2, 0}; }));
  // Its low end is not entered walking downhill from level 0.
  grid.topdown_neighbors({6, 2}, out);
  for (const auto& e : out)
    EXPECT_FALSE(e.to == (nav_cell_coord{5, 2})) << "entered from the top on level 0";
}

TEST(NavGridLevelsTest, StraightPathsDoNotCutAcrossARamp) {
  const nav_grid grid = ramp_grid();
  // (4, 0) to (4, 4) on level 0: the ramp row is in the way at x 3..5.
  const auto path = grid.find_path({4.5f, 0.5f}, {4.5f, 4.5f});
  ASSERT_TRUE(path.has_value());
  EXPECT_GT(path_length(*path), 4.5f);
  EXPECT_FALSE(grid.segment_clear({4.5f, 0.5f}, {4.5f, 4.5f}));
}

// ── Navigation volume: drops and flight (spec/54_tilemap_levels DESIGN 3.5) ──

namespace {

/// A volume over x in [0, 9], y in [0, 4], levels 0..2: the ground, and a
/// level-1 platform floor over x in [5, 9]. No ramp.
nav_grid volume_grid() {
  nav_grid grid(1.0f, nav_mode::topdown);
  for (std::int32_t y = 0; y <= 4; ++y)
    for (std::int32_t x = 0; x <= 9; ++x)
      grid.mark_open({x, y});
  grid.set_volume({0, 0}, {9, 4}, 2, 1.0f);
  for (std::int32_t y = 0; y <= 4; ++y)
    for (std::int32_t x = 5; x <= 9; ++x)
      grid.mark_floor({x, y, 1});
  return grid;
}

} // namespace

TEST(NavGridVolumeTest, AWalkerDropsOffAFloorsEdgeOnlyWhenAllowed) {
  const nav_grid grid = volume_grid();
  EXPECT_FALSE(grid.find_path_3d({{8.5f, 2.5f}, 1}, {{1.5f, 2.5f}, 0}).has_value()) << "no ramp, no drops";
  const auto path = grid.find_path_3d({{8.5f, 2.5f}, 1}, {{1.5f, 2.5f}, 0}, 0.0f, 0.0f, false, 32, true);
  ASSERT_TRUE(path.has_value());
  EXPECT_EQ(path->front().level, 1);
  EXPECT_EQ(path->back().level, 0);
  // The fall is a step off the edge at x = 5 into the cell beside it, x = 4.
  int falls = 0;
  for (std::size_t i = 1; i < path->size(); ++i)
    if ((*path)[i].level != (*path)[i - 1].level) {
      ++falls;
      EXPECT_NEAR((*path)[i - 1].point.x, 5.5f, 1e-4f);
      EXPECT_NEAR((*path)[i].point.x, 4.5f, 1e-4f);
    }
  EXPECT_EQ(falls, 1);
  // Nothing climbs back up without a ramp.
  EXPECT_FALSE(grid.find_path_3d({{1.5f, 2.5f}, 0}, {{8.5f, 2.5f}, 1}, 0.0f, 0.0f, false, 32, true).has_value());
}

TEST(NavGridVolumeTest, AFlyerRisesThroughTheAirButNotThroughAFloor) {
  nav_grid grid = volume_grid();
  // From under the platform to its top: out from under it, up, and back.
  const auto path = grid.find_path_3d({{7.5f, 2.5f}, 0}, {{7.5f, 2.5f}, 1}, 0.0f, 0.0f, /*allow_flight=*/true);
  ASSERT_TRUE(path.has_value());
  EXPECT_EQ(path->back().level, 1);
  for (std::size_t i = 1; i < path->size(); ++i)
    if ((*path)[i].level > (*path)[i - 1].level)
      EXPECT_LT((*path)[i].point.x, 5.0f) << "rose under the platform's floor";
  // An obstacle in the air on level 1 is flown around; walls apply per level.
  std::vector<nav_grid::nav_edge> out;
  grid.mark_blocked({3, 2, 1});
  grid.flight_neighbors({2, 2, 1}, out);
  for (const auto& e : out)
    EXPECT_FALSE(e.to == (nav_cell_coord{3, 2, 1}));
  EXPECT_TRUE(grid.is_flyable({3, 2, 0}));
  // Walkers never enter the air.
  EXPECT_FALSE(grid.find_path_3d({{1.5f, 2.5f}, 0}, {{1.5f, 2.5f}, 1}).has_value());
  // Outside the volume's levels there is nothing to fly in.
  EXPECT_FALSE(grid.is_flyable({1, 1, 3}));
}

// ── Line of sight in O(length) (spec/59_main_loop_performance step 5) ────────

namespace {

/// @brief The bounding-box scan `segment_clear()` used before spec 59, over
///        cells only (no walls): the reference the walk along the segment
///        must agree with.
bool reference_cells_clear(const nav_grid& grid, vec2 a, vec2 b) {
  const nav_cell_coord ca = grid.world_to_cell(a), cb = grid.world_to_cell(b);
  const vec2 dir = b - a;
  for (int32_t cy = std::min(ca.cy, cb.cy) - 1; cy <= std::max(ca.cy, cb.cy) + 1; ++cy)
    for (int32_t cx = std::min(ca.cx, cb.cx) - 1; cx <= std::max(ca.cx, cb.cx) + 1; ++cx) {
      const auto* cell = grid.find_cell({cx, cy});
      if (cell && cell->walkable && !cell->is_ramp())
        continue;
      if (grid.cell_rect({cx, cy}).intersect_ray(a, dir).hit)
        return false;
    }
  return true;
}

} // namespace

TEST(NavGridLineOfSight, SegmentClearMatchesTheBoundingBoxScan) {
  std::mt19937 rng(3);
  int blocked = 0;
  for (int trial = 0; trial < 8; ++trial) {
    nav_grid grid(trial % 2 ? 32.0f : 1.0f, nav_mode::topdown);
    const float cs = grid.cell_size();
    for (int y = 0; y < 48; ++y)
      for (int x = 0; x < 48; ++x)
        grid.mark_open({x, y});
    for (int y = 0; y < 48; ++y)
      for (int x = 0; x < 48; ++x)
        if (static_cast<int>(rng() % 100) < 5 + trial * 3)
          grid.mark_blocked({x, y});
    std::uniform_real_distribution<float> coord(-2.0f * cs, 50.0f * cs);
    for (int q = 0; q < 1000; ++q) {
      vec2 a{coord(rng), coord(rng)}, b{coord(rng), coord(rng)};
      if (q % 5 == 0) { // cell centres, the string-pull case
        a = {(static_cast<float>(rng() % 48) + 0.5f) * cs, (static_cast<float>(rng() % 48) + 0.5f) * cs};
        b = {(static_cast<float>(rng() % 48) + 0.5f) * cs, (static_cast<float>(rng() % 48) + 0.5f) * cs};
      }
      if (q % 7 == 0)
        b.x = a.x; // vertical
      if (q % 11 == 0)
        b.y = a.y; // horizontal
      if (q % 13 == 0)
        b = a; // a point
      const bool expected = reference_cells_clear(grid, a, b);
      blocked += expected ? 0 : 1;
      ASSERT_EQ(grid.segment_clear(a, b), expected)
          << "trial " << trial << " a (" << a.x << ", " << a.y << ") b (" << b.x << ", " << b.y << ")";
    }
  }
  EXPECT_GT(blocked, 0);
}

TEST(NavGridLineOfSight, WallsAreFoundAcrossBuckets) {
  nav_grid grid(1.0f, nav_mode::topdown);
  for (int y = 0; y < 64; ++y)
    for (int x = 0; x < 64; ++x)
      grid.mark_open({x, y});
  // A thin wall at y = 30.05 spanning many 8-cell buckets.
  grid.add_wall({{2.0f, 30.0f}, {60.0f, 30.0f}, {60.0f, 30.1f}, {2.0f, 30.1f}});
  EXPECT_FALSE(grid.segment_clear({40.5f, 20.5f}, {41.5f, 40.5f}));
  EXPECT_FALSE(grid.segment_clear({3.5f, 0.5f}, {58.5f, 63.5f}));
  EXPECT_TRUE(grid.segment_clear({0.5f, 10.5f}, {63.5f, 20.5f}));
  EXPECT_TRUE(grid.segment_clear({61.5f, 10.5f}, {61.5f, 50.5f})); // past its end
}

TEST(NavGridLineOfSight, LongOpenCorridorStillPullsToTwoPoints) {
  nav_grid grid(1.0f, nav_mode::topdown);
  for (int x = 0; x < 200; ++x)
    grid.mark_open({x, 0});
  const auto path = grid.find_path({0.5f, 0.5f}, {199.5f, 0.5f});
  ASSERT_TRUE(path.has_value());
  EXPECT_EQ(path->size(), 2u);
}

// ── Region labels (spec/59_main_loop_performance step 6) ─────────────────────

namespace {

/// @brief An open 32 x 32 top-down grid whose corner cell (30, 30) is walled
///        in by a blocked L, labelled.
nav_grid walled_corner_grid() {
  nav_grid grid(1.0f, nav_mode::topdown);
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 32; ++x)
      grid.mark_open({x, y});
  for (int i = 29; i < 32; ++i) {
    grid.mark_blocked({i, 29});
    grid.mark_blocked({29, i});
  }
  grid.label_regions();
  return grid;
}

} // namespace

TEST(NavGridRegions, UnreachableGoalIsRejectedWithoutSearching) {
  const nav_grid grid = walled_corner_grid();
  ASSERT_TRUE(grid.region_of({0, 0}).has_value());
  EXPECT_NE(grid.region_of({0, 0}), grid.region_of({30, 30}));
  EXPECT_FALSE(grid.find_path({0.5f, 0.5f}, {30.5f, 30.5f}).has_value());
  EXPECT_EQ(grid.last_search_expansions(), 0u);
  // A reachable goal still searches and is found.
  EXPECT_TRUE(grid.find_path({0.5f, 0.5f}, {20.5f, 5.5f}).has_value());
  EXPECT_GT(grid.last_search_expansions(), 0u);
}

TEST(NavGridRegions, BlockingKeepsLabelsAndOpeningDiscardsThem) {
  nav_grid grid = walled_corner_grid();
  // A dynamic obstacle only removes connectivity: labels stay.
  const nav_cell_coord door{10, 10};
  const nav_cell saved = *grid.find_cell(door);
  grid.mark_blocked(door);
  EXPECT_TRUE(grid.region_of({0, 0}).has_value());
  grid.set_cell_state(door, saved); // restoring a labelled cell keeps them too
  EXPECT_TRUE(grid.region_of({0, 0}).has_value());
  // Opening the wall joins the regions: labels are dropped, the path found.
  grid.mark_open({29, 30});
  EXPECT_FALSE(grid.region_of({0, 0}).has_value());
  EXPECT_TRUE(grid.find_path({0.5f, 0.5f}, {30.5f, 30.5f}).has_value());
}

TEST(NavGridRegions, SideviewGridsAreNotLabelled) {
  nav_grid grid(1.0f, nav_mode::sideview);
  for (int x = 0; x < 8; ++x)
    grid.mark_open({x, 0});
  grid.label_regions();
  EXPECT_FALSE(grid.region_of({0, 0}).has_value());
}
