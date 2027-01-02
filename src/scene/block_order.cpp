// MIT License © 2026 Binary Dice Games
/// @file block_order.cpp
#include "src/scene/block_order.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <queue>
#include <span>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace bdg::genie {

namespace {

constexpr float kEps = 1e-4f;

const std::vector<vec2>& whole_cell() {
  static const std::vector<vec2> foot{{0, 0}, {1, 0}, {1, 1}, {0, 1}};
  return foot;
}

/// @brief Whether @p item is the box of a building.
bool is_box(const volume_item& item) {
  return item.shape && item.shape->id == kBuildingShape;
}

/// @brief The view: ground points turned, heights in levels.
struct sight {
  const block_grid& grid;
  view_2d turned;
  vec2 camera; ///< In view space.
  float squash; ///< Screen height of a step toward the viewer; 0 looking level.
  float slope;  ///< Change of the depth factor per world unit of depth.
  bool side;
  float eye;    ///< Height looked from in a side view, in levels.

  explicit sight(const block_grid& g) : grid(g), side(g.sight.side), eye(g.side_eye.value_or(0.0f)) {
    turned.heading = g.heading;
    camera = turned.turn_vector(g.camera);
    squash = side ? 0.0f : is_diagonal(g.heading) ? kIsometricSquash : 1.0f;
    slope = g.sight.perspective * (is_diagonal(g.heading) ? kIsometricSquash : 1.0f);
  }

  float depth(float y) const { return std::max(1.0f - slope * (y - camera.y), view_2d::kMinDepth); }
  /// Screen column: lines of sight are upright in it.
  float column(vec2 p) const { return (p.x - camera.x) / depth(p.y); }
  /// Screen row, growing downward, of view depth @p y at height @p z.
  float row(float y, float z) const {
    const float k = 1.0f / depth(y), height = z * grid.unit;
    return side ? -(height - eye * grid.unit) * k : ((y - camera.y) * squash - height) * k;
  }
  vec2 to_view(vec2 world) const { return turned.turn_vector(world); }
  /// The ground direction toward the viewer along screen column @p s.
  vec2 nearer(float s) const { return turned.unturn_vector({-s * slope, 1.0f}); }
};

/// @brief One of the map's own items: where it is in view space.
struct solid {
  size_t item = 0;
  std::span<const vec2> foot; ///< (screen column, view depth).
  float left = 0.0f, right = 0.0f;
  float bottom = 0.0f, top = 0.0f; ///< In levels.
  std::tuple<int64_t, float, float, int, float> key;
  std::array<int32_t, 4> cells{}; ///< x0, y0, x1, y1 (past the end).
  bool box = false;               ///< A building's, of any number of cells.
};

/// @brief Depth range of outline @p foot on screen column @p s.
std::pair<float, float> depth_span(std::span<const vec2> foot, float s) {
  float lo = 1e30f, hi = -1e30f;
  const auto add = [&](float y) {
    lo = std::min(lo, y);
    hi = std::max(hi, y);
  };
  for (size_t i = 0; i < foot.size(); ++i) {
    const vec2 a = foot[i], b = foot[(i + 1) % foot.size()];
    if ((a.x - s) * (b.x - s) > 0.0f)
      continue;
    if (std::abs(a.x - b.x) < 1e-6f) {
      add(a.y);
      add(b.y);
    } else {
      add(a.y + (b.y - a.y) * (s - a.x) / (b.x - a.x));
    }
  }
  return {lo, hi};
}

/// @brief Screen rows that @p s covers between the columns @p left and @p right.
std::pair<float, float> row_span(const sight& view, const solid& s, float left, float right) {
  const auto [lo_a, hi_a] = depth_span(s.foot, left);
  const auto [lo_b, hi_b] = depth_span(s.foot, right);
  float lo = std::min(lo_a, lo_b), hi = std::max(hi_a, hi_b);
  for (const vec2 p : s.foot)
    if (p.x > left && p.x < right) {
      lo = std::min(lo, p.y);
      hi = std::max(hi, p.y);
    }
  const auto [low, high] =
      std::minmax({view.row(lo, s.top), view.row(hi, s.top), view.row(lo, s.bottom), view.row(hi, s.bottom)});
  return {low, high};
}

/**
 * @brief Which of two of the map's items the other can hide, on screen column
 *        @p column: -1 if @p a goes first, 1 if @p b does, 0 if no line of sight
 *        meets both. Boxes that do not intersect are parted by a plane along the
 *        grid, and the one beyond it from the eye goes first.
 */
int box_relation(const sight& view, const solid& a, const solid& b, float column) {
  const vec2 nearer = view.nearer(column);
  int found = 0;
  bool parted = false, never = false;
  // `toward` > 0: a line of sight coming nearer to the eye rises on this axis.
  const auto axis = [&](float a0, float a1, float b0, float b1, auto toward) {
    const bool a_low = a1 <= b0 + 1e-3f, b_low = b1 <= a0 + 1e-3f;
    if (a_low == b_low) // not parted here, or both flat on one plane
      return;
    const float rise = toward(a_low ? (a1 + b0) * 0.5f : (b1 + a0) * 0.5f);
    const int order = std::abs(rise) < 1e-4f ? 0 : (rise > 0.0f) == a_low ? -1 : 1;
    never = never || order == 0 || (parted && order != found);
    found = order;
    parted = true;
  };
  const auto f = [](int32_t v) { return static_cast<float>(v); };
  axis(f(a.cells[0]), f(a.cells[2]), f(b.cells[0]), f(b.cells[2]), [&](float) { return nearer.x; });
  axis(f(a.cells[1]), f(a.cells[3]), f(b.cells[1]), f(b.cells[3]), [&](float) { return nearer.y; });
  axis(a.bottom, a.top, b.bottom, b.top, [&](float z) { return !view.side ? 1.0f : view.slope > 0.0f ? view.eye - z : 0.0f; });
  if (never)
    return 0;
  if (parted)
    return found;
  // In one cell, or a wall left inside a building.
  return a.box != b.box ? (b.box ? -1 : 1) : a.key <= b.key ? -1 : 1;
}

/// @brief Height of @p item's surface above its level at cell point @p at.
std::optional<float> surface_at(const volume_item& item, vec2 at) {
  if (!item.shape)
    return 0.0f; // a floor
  auto h = item.shape->height_at(at);
  if (h && item.shape->id == ramp_shape_id())
    *h = item.low + (item.high - item.low) * *h;
  return h;
}

/// @brief Whether @p item rises toward the viewer faster than the line of
///        sight from the feet at cell point @p at, @p z levels above its floor.
bool crest_hides(const sight& view, const volume_item& item, vec2 at, float z) {
  if (!item.shape)
    return false;
  const vec2 world = view.turned.unturn_vector({0.0f, 1.0f});
  const vec2 step{world.x / view.grid.cell.x * view.grid.unit, world.y / view.grid.cell.y * view.grid.unit};
  for (int i = 1; i <= 28; ++i) {
    const float d = static_cast<float>(i) / 20.0f;
    const vec2 p = at + step * d;
    if (p.x < 0.0f || p.y < 0.0f || p.x > 1.0f || p.y > 1.0f || !item.shape->contains(p))
      return false;
    if (surface_at(item, p).value_or(0.0f) > z + view.squash * d + 0.02f)
      return true;
  }
  return false;
}

} // namespace

std::vector<size_t> block_draw_order(const std::vector<volume_item>& items, const block_grid& grid) {
  const sight view(grid);
  const bool diagonal = is_diagonal(grid.heading);

  // ── The map's own items, by cell ──────────────────────────────────────────
  const auto foot_of = [](const volume_item& item) -> const std::vector<vec2>& {
    return item.shape ? item.shape->foot : whole_cell();
  };
  size_t walls = 0, points = 0;
  for (const volume_item& item : items)
    if (item.wall) {
      ++walls;
      points += foot_of(item).size();
    }
  std::vector<vec2> feet; ///< Of all solids, one after the other.
  feet.reserve(points);
  std::vector<solid> solids;
  solids.reserve(walls);
  bool boxes = false; ///< Any of several cells: they have no order of their own.
  for (size_t i = 0; i < items.size(); ++i) {
    const volume_item& item = items[i];
    if (!item.wall)
      continue;
    solid s;
    s.item = i;
    const vec2 corner = grid.origin + vec2{static_cast<float>(item.cell.x) * grid.cell.x,
                                          static_cast<float>(item.cell.y) * grid.cell.y};
    float near = -1e30f;
    const size_t first_point = feet.size();
    for (const vec2 p : foot_of(item)) {
      const vec2 q = view.to_view(corner + vec2{p.x * grid.cell.x, p.y * grid.cell.y});
      feet.push_back({view.column(q), q.y});
      near = std::max(near, q.y);
    }
    s.foot = std::span<const vec2>(feet).subspan(first_point);
    s.left = std::min_element(s.foot.begin(), s.foot.end(), [](vec2 a, vec2 b) { return a.x < b.x; })->x;
    s.right = std::max_element(s.foot.begin(), s.foot.end(), [](vec2 a, vec2 b) { return a.x < b.x; })->x;
    const float z = item.z / grid.unit;
    s.bottom = s.top = z;
    if (item.shape) {
      s.bottom = z + item.shape->bottom;
      s.top = z + (item.shape->id == ramp_shape_id() ? item.high : item.shape->top);
    }
    const std::array<int32_t, 2> span = item.shape ? item.shape->cells : std::array<int32_t, 2>{1, 1};
    s.cells = {item.cell.x, item.cell.y, item.cell.x + span[0], item.cell.y + span[1]};
    s.box = is_box(item);
    boxes = boxes || (s.box && (span[0] > 1 || span[1] > 1 || item.shape->top > 1.5f));
    const vec2 half{static_cast<float>(span[0]) * 0.5f, static_cast<float>(span[1]) * 0.5f};
    const vec2 q = view.turned.quarter_turn(
        {static_cast<float>(item.cell.x) + half.x - 0.5f, static_cast<float>(item.cell.y) + half.y - 0.5f});
    const vec2 middle = view.to_view(corner + vec2{half.x * grid.cell.x, half.y * grid.cell.y});
    const float level = static_cast<float>(item.level);
    // Bottom up; from the side the farthest from the eye's height first.
    const float height = view.side ? -std::abs(level + 0.5f - view.eye) : level;
    // A floor is the bottom of its cell: behind what stands there, unless it
    // is seen from below.
    const int part = item.shape ? 1 : view.side && view.eye < level ? 2 : 0;
    if (diagonal)
      s.key = {std::lround(q.x + q.y), 0.0f, height, part, near};
    else
      s.key = {std::lround(q.y), -std::abs(middle.x - view.camera.x), height, part, near};
    solids.push_back(s);
  }
  std::stable_sort(solids.begin(), solids.end(), [](const solid& a, const solid& b) { return a.key < b.key; });
  // Ties between solids follow this order, so with nothing between them it is
  // the answer.
  if (solids.size() == items.size() && !boxes) {
    std::vector<size_t> order;
    order.reserve(solids.size());
    for (const solid& s : solids)
      order.push_back(s.item);
    return order;
  }

  // ── Nodes: the solids, then the objects ───────────────────────────────────
  struct node {
    size_t item = 0;
    std::vector<size_t> more; ///< The other objects of its group: they stay together.
    float depth = 0.0f;
    size_t last = SIZE_MAX; ///< The last node tied after this one.
    size_t waits = 0;
  };
  std::vector<node> nodes(solids.size());
  for (size_t i = 0; i < solids.size(); ++i) {
    nodes[i].item = solids[i].item;
    const auto& c = solids[i].cells;
    nodes[i].depth = view.to_view(grid.origin +
        vec2{static_cast<float>(c[0] + c[2]) * 0.5f * grid.cell.x,
            static_cast<float>(c[1] + c[3]) * 0.5f * grid.cell.y}).y;
  }
  for (size_t i = 0; i < items.size(); ++i) {
    if (items[i].wall)
      continue;
    const volume_item* last = i > 0 ? &items[i - 1] : nullptr;
    if (last && !last->wall && last->point.x == items[i].point.x && last->point.y == items[i].point.y &&
        last->z == items[i].z) {
      nodes.back().more.push_back(i);
      continue;
    }
    node n;
    n.item = i;
    n.depth = items[i].point.y;
    nodes.push_back(std::move(n));
  }
  std::vector<std::pair<uint32_t, uint32_t>> ties; ///< (first, second).
  ties.reserve(solids.size() * 4);
  const auto tie = [&](size_t first, size_t second) {
    ties.emplace_back(static_cast<uint32_t>(first), static_cast<uint32_t>(second));
    nodes[first].last = second;
    ++nodes[second].waits;
  };

  // Solids only have an order where they share screen columns: a chain per
  // strip of the screen, a quarter of a cell wide.
  const float strip = std::max(std::min(grid.cell.x, grid.cell.y) * (diagonal ? 0.5f * view_2d::kDiagonal : 0.25f), 1e-3f);
  const auto strips = [&](float left, float right) {
    const auto lo = static_cast<int32_t>(std::floor(left / strip + 1e-3f));
    return std::pair{lo, std::max(lo, static_cast<int32_t>(std::ceil(right / strip - 1e-3f)) - 1)};
  };
  // Columns are measured from the camera; the strips from a grid corner.
  const float corner = view.to_view(grid.origin).x - view.camera.x;
  // The strips objects can look into are kept whole, the others only their end.
  int32_t first_strip = INT32_MAX, last_strip = INT32_MIN;
  for (const solid& s : solids) {
    const auto [lo, hi] = strips(s.left - corner, s.right - corner);
    first_strip = std::min(first_strip, lo);
    last_strip = std::max(last_strip, hi);
  }
  struct strip_members {
    size_t end = SIZE_MAX; ///< The last solid.
    bool looked_into = false;
    std::vector<size_t> all;
  };
  std::vector<strip_members> by_strip(solids.empty() ? 0 : static_cast<size_t>(last_strip - first_strip) + 1);
  const auto strip_at = [&](int32_t k) {
    return k < first_strip || k > last_strip ? nullptr : &by_strip[static_cast<size_t>(k - first_strip)];
  };
  for (size_t n = solids.size(); n < nodes.size(); ++n) {
    const volume_item& object = items[nodes[n].item];
    const float reach = std::max(object.half_width, 0.1f * grid.cell.x) / view.depth(object.point.y);
    const float x = view.column(object.point) - corner;
    const auto [lo, hi] = strips(x - reach, x + reach);
    for (int32_t k = std::max(lo, first_strip); k <= std::min(hi, last_strip); ++k)
      strip_at(k)->looked_into = true;
  }
  std::map<int32_t, std::vector<size_t>> all_by_strip; ///< With boxes: instead of the chains.
  for (size_t i = 0; i < solids.size(); ++i) {
    const auto [lo, hi] = strips(solids[i].left - corner, solids[i].right - corner);
    for (int32_t k = lo; k <= hi; ++k) {
      if (boxes) {
        all_by_strip[k].push_back(i);
      } else {
        size_t& end = strip_at(k)->end;
        if (end != SIZE_MAX && nodes[end].last != i)
          tie(end, i);
        end = i;
      }
      if (strip_members& members = *strip_at(k); members.looked_into)
        members.all.push_back(i);
    }
  }

  // Boxes of several cells have no order of their own (spec/75_buildings 4):
  // two items are tied where they share screen rows too, each pair by the plane
  // between them. Unit cells keep the order of their keys that way.
  struct stretch {
    float top, bottom; ///< Screen rows.
    size_t node;
  };
  std::vector<stretch> rows;
  for (const auto& [k, members] : all_by_strip) {
    const float from = static_cast<float>(k) * strip + corner, to = from + strip;
    rows.clear();
    for (const size_t i : members) {
      const solid& s = solids[i];
      const float inset = std::min(1e-3f * strip, (s.right - s.left) * 0.25f);
      const float left = std::clamp(from, s.left + inset, s.right - inset);
      const auto [top, bottom] = row_span(view, s, left, std::clamp(to, left, s.right - inset));
      rows.push_back({top, bottom, i});
    }
    std::sort(rows.begin(), rows.end(), [](const stretch& a, const stretch& b) { return a.top < b.top; });
    for (size_t a = 0; a < rows.size(); ++a)
      for (size_t b = a + 1; b < rows.size() && rows[b].top < rows[a].bottom - 1e-3f * grid.unit; ++b) {
        const size_t i = rows[a].node, j = rows[b].node;
        const solid &p = solids[i], &q = solids[j];
        const float left = std::max({from, p.left, q.left}), right = std::min({to, p.right, q.right});
        if (left >= right - kEps * strip)
          continue;
        const int r = box_relation(view, p, q, (left + right) * 0.5f);
        if (r && nodes[r < 0 ? i : j].last != (r < 0 ? j : i))
          tie(r < 0 ? i : j, r < 0 ? j : i);
      }
  }

  // ── Objects ───────────────────────────────────────────────────────────────
  /// -1: the object goes before the solid, 1: after it, 0: no matter.
  const auto relation = [&](const volume_item& object, const solid& s) {
    const volume_item& item = items[s.item];
    const float k = 1.0f / view.depth(object.point.y);
    const float x = view.column(object.point), reach = std::max(object.half_width, 0.1f * grid.cell.x) * k;
    const float left = std::max(s.left, x - reach), right = std::min(s.right, x + reach);
    if (left >= right - kEps * strip)
      return 0;
    const float z = object.z / grid.unit, head = z + (object.height > 0.0f ? object.height / grid.unit : 1.0f);
    const float y = object.point.y;
    const float inset = std::min(1e-3f * strip, (right - left) * 0.25f);
    const auto [lo, hi] = depth_span(s.foot, std::clamp(x, left + inset, right - inset));
    // Apart on every column they share: higher but behind, or lower but in front.
    if (view.row(y, z) <= view.row(lo, s.top) || view.row(y, head) >= view.row(hi, s.bottom))
      return 0;
    const vec2 world = view.turned.unturn_vector(object.point) - grid.origin;
    const vec2 at{world.x / grid.cell.x - static_cast<float>(item.cell.x),
        world.y / grid.cell.y - static_cast<float>(item.cell.y)};
    const bool inside = item.shape ? item.shape->contains(at)
                                   : at.x >= 0.0f && at.y >= 0.0f && at.x <= 1.0f && at.y <= 1.0f;
    if (!view.side || inside) {
      if (z >= s.top - 0.01f)
        return 1;
      if (head <= s.bottom + 0.01f)
        return -1;
    }
    if (!item.shape) // a floor above its feet: in front unless it is past it
      return y > hi ? 1 : -1;
    const float base = item.z / grid.unit;
    if (inside && is_box(item)) // on a cell of it that can be walked on
      return 1;
    if (inside)
      if (const auto surface = surface_at(item, at); surface && z >= base + *surface - 0.26f)
        return crest_hides(view, item, at, z - base) ? -1 : 1;
    return y > (lo + hi) * 0.5f ? 1 : -1;
  };
  std::vector<size_t> met(solids.size(), 0);
  std::unordered_map<int32_t, std::vector<size_t>> objects_by_strip;
  std::vector<size_t> objects;
  for (size_t n = solids.size(); n < nodes.size(); ++n)
    objects.push_back(n);
  std::stable_sort(objects.begin(), objects.end(), [&](size_t a, size_t b) { return nodes[a].depth < nodes[b].depth; });
  for (const size_t n : objects) {
    const volume_item& object = items[nodes[n].item];
    const float reach = std::max(object.half_width, 0.1f * grid.cell.x) / view.depth(object.point.y);
    const float x = view.column(object.point) - corner;
    const auto [lo, hi] = strips(x - reach, x + reach);
    for (int32_t k = lo; k <= hi; ++k) {
      if (const strip_members* members = strip_at(k))
        for (const size_t i : members->all) {
          if (std::exchange(met[i], n + 1) == n + 1)
            continue;
          if (const int r = relation(object, solids[i]); r > 0)
            tie(i, n);
          else if (r < 0)
            tie(n, i);
        }
      std::vector<size_t>& chain = objects_by_strip[k];
      if (!chain.empty() && chain.back() != n && nodes[chain.back()].last != n)
        tie(chain.back(), n);
      chain.push_back(n);
    }
  }

  // ── Topological order ─────────────────────────────────────────────────────
  // The map's own items go first wherever nothing is tied, so what is in front
  // of an object's feet does not cut them.
  using ready_entry = std::tuple<bool, float, size_t>;
  const auto ready_node = [&](size_t i) {
    const bool object = i >= solids.size();
    return ready_entry{object, object ? nodes[i].depth : static_cast<float>(i), i};
  };
  std::priority_queue<ready_entry, std::vector<ready_entry>, std::greater<>> ready;
  // Who comes after each node: `after[from[i]..from[i + 1]]`.
  std::vector<uint32_t> from(nodes.size() + 1, 0), after(ties.size());
  for (const auto& [first, second] : ties)
    ++from[first + 1];
  for (size_t i = 0; i < nodes.size(); ++i)
    from[i + 1] += from[i];
  std::vector<uint32_t> at(from.begin(), from.end() - 1);
  for (const auto& [first, second] : ties)
    after[at[first]++] = second;
  size_t waiting = 0;
  for (size_t i = 0; i < nodes.size(); ++i)
    if (nodes[i].waits == 0)
      ready.push(ready_node(i));
    else
      ++waiting;
  std::vector<std::pair<float, size_t>> by_depth; ///< Only sorted when a tie cannot be kept.
  size_t next_waiting = 0;
  std::vector<size_t> order;
  order.reserve(items.size());
  while (!ready.empty() || waiting > 0) {
    size_t i;
    if (!ready.empty()) {
      i = std::get<2>(ready.top());
      ready.pop();
    } else {
      // A card that cuts into a block has no right order: the farthest goes.
      if (by_depth.empty()) {
        for (size_t n = 0; n < nodes.size(); ++n)
          if (nodes[n].waits > 0)
            by_depth.emplace_back(nodes[n].depth, n);
        std::sort(by_depth.begin(), by_depth.end());
      }
      while (nodes[by_depth[next_waiting].second].waits == 0)
        ++next_waiting;
      i = by_depth[next_waiting++].second;
      nodes[i].waits = 0;
      --waiting;
    }
    order.push_back(nodes[i].item);
    order.insert(order.end(), nodes[i].more.begin(), nodes[i].more.end());
    for (uint32_t k = from[i]; k < from[i + 1]; ++k)
      if (node& n = nodes[after[k]]; n.waits > 0 && --n.waits == 0) {
        --waiting;
        ready.push(ready_node(after[k]));
      }
  }
  return order;
}

} // namespace bdg::genie
