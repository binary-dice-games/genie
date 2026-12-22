// MIT License © 2026 Binary Dice Games
/**
 * @file bench_spatial_nav.cpp
 * @brief Standalone benchmark of `quad_tree` and `nav_grid`
 *        (spec/59_main_loop_performance/DESIGN.md section 1). Built with
 *        `-DGENIE_BUILD_BENCHMARKS=ON`; never run by ctest. Prints one line
 *        per case: the median of several runs, in milliseconds.
 */
#include "src/navigation/nav_grid.hpp"
#include "src/navigation/nav_hierarchy.hpp"
#include "src/spatial/quad_tree.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <functional>
#include <random>
#include <vector>

using namespace bdg::genie;

namespace {

/// @brief Median wall time of @p runs calls of @p fn, in milliseconds.
double median_ms(int runs, const std::function<void()>& fn) {
  std::vector<double> times;
  for (int i = 0; i < runs; ++i) {
    const auto start = std::chrono::steady_clock::now();
    fn();
    times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
  }
  std::sort(times.begin(), times.end());
  return times[times.size() / 2];
}

// ── quad_tree ────────────────────────────────────────────────────────────

void bench_quad_tree() {
  constexpr int kSprites = 20000;
  constexpr int kQueries = 1000;
  constexpr float kExtent = 1'000'000.0f; // layer::kWorldExtent
  std::mt19937 rng(1);
  std::uniform_real_distribution<float> pos(-4000.0f, 4000.0f);
  std::vector<rect> sprites;
  for (int i = 0; i < kSprites; ++i) {
    const float x = pos(rng), y = pos(rng);
    sprites.push_back({{x, y}, {x + 32.0f, y + 32.0f}});
  }
  std::vector<rect> views;
  for (int i = 0; i < kQueries; ++i) {
    const float x = pos(rng), y = pos(rng);
    views.push_back({{x, y}, {x + 1280.0f, y + 720.0f}});
  }

  quad_tree<int> tree(rect{{-kExtent, -kExtent}, {kExtent, kExtent}});
  std::vector<quad_tree<int>::id_t> ids;
  const double insert = median_ms(1, [&] {
    for (int i = 0; i < kSprites; ++i)
      ids.push_back(tree.insert(sprites[i], i));
  });
  std::size_t hits = 0;
  std::vector<int> out;
  const double query = median_ms(5, [&] {
    hits = 0;
    for (const rect& view : views) {
      out.clear();
      tree.query(view, out);
      hits += out.size();
    }
  });
  const double reinsert = median_ms(5, [&] {
    for (int i = 0; i < 5000; ++i) {
      tree.remove(ids[i]);
      ids[i] = tree.insert(sprites[i], i);
    }
  });
  std::printf("quad_tree: insert %d %.2f ms; %d screen queries %.2f ms (%zu hits each); 5000 reinserts %.2f ms\n",
      kSprites, insert, kQueries, query, hits / kQueries, reinsert);
}

// ── nav_grid ─────────────────────────────────────────────────────────────

/// @brief An @p n x @p n top-down grid with 15% of the cells blocked.
nav_grid scattered_grid(int n) {
  nav_grid grid(32.0f, nav_mode::topdown);
  std::mt19937 rng(2);
  for (int y = 0; y < n; ++y)
    for (int x = 0; x < n; ++x)
      grid.mark_open({x, y});
  for (int y = 0; y < n; ++y)
    for (int x = 0; x < n; ++x)
      if (rng() % 100 < 15)
        grid.mark_blocked({x, y});
  grid.mark_open({0, 0});
  grid.mark_open({n - 1, n - 1});
  grid.label_regions(); // as nav_manager::bake() does
  return grid;
}

void bench_nav_grid() {
  for (int n : {128, 256, 512, 1024}) {
    // What bake() does after gathering shapes: rasterize and label regions,
    // all on the main thread today (DESIGN section 8).
    const auto t0 = std::chrono::steady_clock::now();
    const nav_grid grid = scattered_grid(n);
    const double bake = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const vec2 start{16.0f, 16.0f};
    const vec2 goal{(static_cast<float>(n) - 0.5f) * 32.0f, (static_cast<float>(n) - 0.5f) * 32.0f};
    std::size_t waypoints = 0;
    const double path = median_ms(3, [&] {
      auto found = grid.find_path(start, goal);
      waypoints = found ? found->size() : 0;
    });

    // The goal walled into the far corner.
    nav_grid walled(32.0f, nav_mode::topdown);
    for (int y = 0; y < n; ++y)
      for (int x = 0; x < n; ++x)
        walled.mark_open({x, y});
    for (int i = n - 3; i < n; ++i) {
      walled.mark_blocked({i, n - 3});
      walled.mark_blocked({n - 3, i});
    }
    walled.label_regions();
    const double unreachable = median_ms(3, [&] { (void)walled.find_path(start, goal); });
    // HPA* (DESIGN 5.6): the first query builds the clusters it visits,
    // later ones reuse them.
    bdg::genie::nav_hierarchy hpa;
    const nav_grid::cell_search search = [&](nav_cell_coord s, nav_cell_coord g) {
      return hpa.search(grid, s, g, false);
    };
    auto hpa_path = [&] {
      (void)grid.find_path_3d({start, 0}, {goal, 0}, 0.0f, 0.0f, false, 32, false, search);
    };
    const auto t1 = std::chrono::steady_clock::now();
    hpa_path();
    const double hpa_cold = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
    const double hpa_warm = median_ms(3, hpa_path);
    std::printf("nav_grid %dx%d: bake %.0f ms; path %.2f ms (%zu waypoints); HPA* %.2f ms cold, %.2f ms warm; "
                "unreachable %.2f ms\n",
        n, n, bake, path, waypoints, hpa_cold, hpa_warm, unreachable);
  }
}

} // namespace

int main() {
  bench_quad_tree();
  bench_nav_grid();
  return 0;
}
