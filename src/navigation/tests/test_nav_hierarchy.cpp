// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/navigation/nav_hierarchy.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <random>
#include <vector>

using bdg::genie::nav_cell;
using bdg::genie::nav_cell_coord;
using bdg::genie::nav_grid;
using bdg::genie::nav_hierarchy;
using bdg::genie::nav_mode;
using bdg::genie::vec2;

namespace {

/// Open cells with probability @p open, a third of them costly, over
/// [origin, origin + n)^2.
nav_grid random_grid(std::mt19937& rng, int n, int origin, float open) {
  nav_grid grid(1.0f, nav_mode::topdown);
  std::uniform_real_distribution<float> u(0.0f, 1.0f);
  for (int y = origin; y < origin + n; ++y)
    for (int x = origin; x < origin + n; ++x)
      if (const float r = u(rng); r < open) {
        grid.mark_open({x, y});
        if (r < open / 3.0f)
          grid.apply_terrain_cost({x, y}, 3.0f);
      }
  grid.label_regions();
  return grid;
}

/// Every step of @p path is a grid edge, and its costs add up.
void expect_valid(const nav_grid& grid, const nav_grid::cell_path_result& path, nav_cell_coord a, nav_cell_coord b) {
  ASSERT_FALSE(path.cells.empty());
  ASSERT_EQ(path.cells.size(), path.cost.size());
  EXPECT_EQ(path.cells.front(), a);
  EXPECT_EQ(path.cells.back(), b);
  EXPECT_FLOAT_EQ(path.cost.front(), 0.0f);
  std::vector<nav_grid::nav_edge> edges;
  for (std::size_t i = 1; i < path.cells.size(); ++i) {
    grid.topdown_neighbors(path.cells[i - 1], edges);
    auto it = std::find_if(edges.begin(), edges.end(), [&](const auto& e) { return e.to == path.cells[i]; });
    ASSERT_NE(it, edges.end()) << "step " << i;
    EXPECT_NEAR(path.cost[i] - path.cost[i - 1], it->cost, 1e-3f) << "step " << i;
  }
}

vec2 centre_of(nav_cell_coord c) {
  return {static_cast<float>(c.cx) + 0.5f, static_cast<float>(c.cy) + 0.5f};
}

} // namespace

// ── Results (spec/59_main_loop_performance/DESIGN.md section 5.6) ──

TEST(NavHierarchy, PathsExistExactlyWhenThePlainSearchFindsOneAndCostAtMostTenPercentMore) {
  std::mt19937 rng(17);
  int compared = 0;
  double total_plain = 0.0, total_hpa = 0.0;
  for (int trial = 0; trial < 6; ++trial) {
    const int n = 100 + 30 * trial, origin = trial % 2 ? -n / 2 : 5;
    nav_grid grid = random_grid(rng, n, origin, trial < 3 ? 0.8f : 0.65f);
    nav_hierarchy hpa;
    std::uniform_int_distribution<int> pick(origin, origin + n - 1);
    for (int q = 0; q < 25; ++q) {
      const nav_cell_coord a{pick(rng), pick(rng)}, b{pick(rng), pick(rng)};
      if (!grid.is_walkable(a) || !grid.is_walkable(b))
        continue;
      const auto plain = grid.search_cells(a, b, false, 0.0f, 0.0f);
      const auto path = hpa.search(grid, a, b, false);
      ASSERT_EQ(path.has_value(), plain.has_value()) << "trial " << trial << " query " << q;
      if (!plain)
        continue;
      expect_valid(grid, *path, a, b);
      EXPECT_GE(path->cost.back(), plain->cost.back() - 1e-3f);
      total_plain += plain->cost.back();
      total_hpa += path->cost.back();
      ++compared;
    }
    EXPECT_GT(hpa.hierarchical_searches(), 0u);
  }
  EXPECT_GT(compared, 60);
  EXPECT_LE(total_hpa, 1.10 * total_plain);
}

TEST(NavHierarchy, ShortQueriesRunThePlainSearch) {
  std::mt19937 rng(3);
  nav_grid grid = random_grid(rng, 64, 0, 1.0f);
  nav_hierarchy hpa;
  const auto path = hpa.search(grid, {1, 1}, {40, 40}, false);
  ASSERT_TRUE(path);
  EXPECT_EQ(hpa.hierarchical_searches(), 0u);
  EXPECT_EQ(hpa.cluster_count(), 0u);
  EXPECT_FLOAT_EQ(path->cost.back(), grid.search_cells({1, 1}, {40, 40}, false, 0.0f, 0.0f)->cost.back());
}

TEST(NavHierarchy, ADetourIsNearOptimalAndTheGraphIsReused) {
  nav_grid grid(1.0f, nav_mode::topdown);
  for (int y = 0; y < 256; ++y)
    for (int x = 0; x < 256; ++x)
      grid.mark_open({x, y});
  // A long wall with one gap forces a detour.
  for (int y = 0; y < 250; ++y)
    grid.set_cell_state({128, y}, nav_cell{});
  nav_hierarchy hpa;
  const nav_cell_coord a{2, 2}, b{253, 3};
  const auto plain = grid.search_cells(a, b, false, 0.0f, 0.0f);
  const auto path = hpa.search(grid, a, b, false);
  ASSERT_TRUE(plain && path);
  expect_valid(grid, *path, a, b);
  EXPECT_LE(path->cost.back(), 1.05f * plain->cost.back());
  EXPECT_EQ(hpa.fallbacks(), 0u);
  // A second query reuses the graph: nothing is rebuilt.
  ASSERT_TRUE(hpa.search(grid, {3, 250}, {250, 10}, false));
  EXPECT_EQ(hpa.cluster_rebuilds(), 0u);
}

// ── Validity ──

TEST(NavHierarchy, ADynamicObstacleRebuildsOnlyTheClustersAroundIt) {
  nav_grid grid(1.0f, nav_mode::topdown);
  for (int y = 0; y < 192; ++y)
    for (int x = 0; x < 192; ++x)
      grid.mark_open({x, y});
  nav_hierarchy hpa;
  const nav_cell_coord a{1, 1}, b{190, 190};
  ASSERT_TRUE(hpa.search(grid, a, b, false));
  ASSERT_GT(hpa.cluster_builds(), 9u);

  // Block a whole cluster's interior: its 3x3 neighbourhood rebuilds.
  for (int y = 66; y < 94; ++y)
    for (int x = 66; x < 94; ++x)
      grid.set_cell_state({x, y}, nav_cell{});
  const auto path = hpa.search(grid, a, b, false);
  ASSERT_TRUE(path);
  expect_valid(grid, *path, a, b);
  for (const nav_cell_coord& c : path->cells)
    EXPECT_TRUE(grid.is_walkable(c));
  EXPECT_LE(hpa.cluster_rebuilds(), 9u);
  EXPECT_GT(hpa.cluster_rebuilds(), 0u);

  // Unchanged: nothing rebuilds.
  const std::size_t after = hpa.cluster_builds();
  ASSERT_TRUE(hpa.search(grid, a, b, false));
  EXPECT_EQ(hpa.cluster_builds(), after);
}

TEST(NavHierarchy, AWallThatSplitsTheGridIsSeen) {
  nav_grid grid(1.0f, nav_mode::topdown);
  for (int y = 0; y < 128; ++y)
    for (int x = 0; x < 160; ++x)
      grid.mark_open({x, y});
  nav_hierarchy hpa;
  ASSERT_TRUE(hpa.search(grid, {1, 1}, {158, 126}, false));
  for (int y = 0; y < 128; ++y)
    grid.set_cell_state({80, y}, nav_cell{});
  EXPECT_FALSE(hpa.search(grid, {1, 1}, {158, 126}, false));
  grid.set_cell_state({80, 64}, nav_cell{true, 1.0f});
  const auto path = hpa.search(grid, {1, 1}, {158, 126}, false);
  ASSERT_TRUE(path);
  EXPECT_NE(std::find(path->cells.begin(), path->cells.end(), nav_cell_coord{80, 64}), path->cells.end());
}

TEST(NavHierarchy, CopiesOfAGridShareTheCache) {
  nav_grid grid(1.0f, nav_mode::topdown);
  for (int y = 0; y < 128; ++y)
    for (int x = 0; x < 128; ++x)
      grid.mark_open({x, y});
  nav_hierarchy hpa;
  ASSERT_TRUE(hpa.search(grid, {1, 1}, {126, 126}, false));
  const std::size_t built = hpa.cluster_builds();
  const nav_grid snapshot = grid;
  ASSERT_TRUE(hpa.search(snapshot, {1, 1}, {126, 126}, false));
  EXPECT_EQ(hpa.cluster_builds(), built);
}

TEST(NavHierarchy, FindPathUsesTheSearchItIsGiven) {
  nav_grid grid(1.0f, nav_mode::topdown);
  for (int y = 0; y < 160; ++y)
    for (int x = 0; x < 160; ++x)
      grid.mark_open({x, y});
  for (int y = 10; y < 160; ++y)
    grid.set_cell_state({80, y}, nav_cell{});
  grid.label_regions();
  nav_hierarchy hpa;
  const nav_grid::cell_search search = [&](nav_cell_coord s, nav_cell_coord g) {
    return hpa.search(grid, s, g, false);
  };
  const auto path = grid.find_path_3d({centre_of({2, 150}), 0}, {centre_of({150, 150}), 0}, 0.0f, 0.0f, false, 32,
      false, search);
  ASSERT_TRUE(path);
  EXPECT_EQ(hpa.hierarchical_searches(), 1u);
  EXPECT_GE(path->size(), 3u) << "the detour through the gap keeps waypoints";
  EXPECT_TRUE(nav_hierarchy::applies(grid, false));
  EXPECT_FALSE(nav_hierarchy::applies(grid, true));
}
