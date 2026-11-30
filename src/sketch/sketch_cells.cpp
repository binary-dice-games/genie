// MIT License © 2026 Binary Dice Games
/// @file sketch_cells.cpp
/// @brief cell_set implementation (spec/32_sketch_layer/DESIGN.md section 3.2a).
#include "src/sketch/sketch_cells.hpp"

#include <algorithm>
#include <deque>
#include <unordered_set>

namespace bdg::genie {

namespace {

int floor_div(int a, int b) {
  int q = a / b;
  if ((a % b != 0) && ((a < 0) != (b < 0)))
    --q;
  return q;
}

int floor_mod(int a, int b) {
  return a - floor_div(a, b) * b;
}

std::uint64_t cell_key(int x, int y) {
  return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) | static_cast<std::uint32_t>(y);
}

struct edge {
  cell_coord from;
  cell_coord to;
  bool used = false;
};

int sign(int v) {
  return (v > 0) - (v < 0);
}

} // namespace

bool cell_set::get(int x, int y) const {
  auto it = chunks_.find(key(floor_div(x, kChunkSize), floor_div(y, kChunkSize)));
  if (it == chunks_.end())
    return false;
  return (it->second.rows[floor_mod(y, kChunkSize)] >> floor_mod(x, kChunkSize)) & 1u;
}

bool cell_set::set(int x, int y, bool on) {
  if (x < -kMaxCoord || x > kMaxCoord || y < -kMaxCoord || y > kMaxCoord)
    return false;
  int cx = floor_div(x, kChunkSize);
  int cy = floor_div(y, kChunkSize);
  auto k = key(cx, cy);
  std::uint16_t bit = static_cast<std::uint16_t>(1u << floor_mod(x, kChunkSize));
  int row = floor_mod(y, kChunkSize);
  auto it = chunks_.find(k);
  if (on) {
    if (it == chunks_.end())
      it = chunks_.emplace(k, chunk{}).first;
    auto& c = it->second;
    if (c.rows[row] & bit)
      return false;
    c.rows[row] |= bit;
    ++c.count;
    ++count_;
    return true;
  }
  if (it == chunks_.end() || !(it->second.rows[row] & bit))
    return false;
  auto& c = it->second;
  c.rows[row] = static_cast<std::uint16_t>(c.rows[row] & ~bit);
  --c.count;
  --count_;
  if (c.count == 0)
    chunks_.erase(it);
  return true;
}

void cell_set::clear() {
  chunks_.clear();
  count_ = 0;
}

std::optional<cell_set::cell_bounds> cell_set::bounds() const {
  if (count_ == 0)
    return std::nullopt;
  cell_bounds b{1 << 30, 1 << 30, -(1 << 30), -(1 << 30)};
  for (const auto& [k, c] : chunks_) {
    int cx = static_cast<int>(static_cast<std::int32_t>(k >> 32));
    int cy = static_cast<int>(static_cast<std::int32_t>(k & 0xffffffffu));
    for (int r = 0; r < kChunkSize; ++r) {
      std::uint16_t bits = c.rows[r];
      if (!bits)
        continue;
      int lo = 0;
      while (!((bits >> lo) & 1u))
        ++lo;
      int hi = 15;
      while (!((bits >> hi) & 1u))
        --hi;
      b.x0 = std::min(b.x0, cx * kChunkSize + lo);
      b.x1 = std::max(b.x1, cx * kChunkSize + hi);
      b.y0 = std::min(b.y0, cy * kChunkSize + r);
      b.y1 = std::max(b.y1, cy * kChunkSize + r);
    }
  }
  return b;
}

std::vector<cell_run> cell_set::runs() const {
  std::vector<cell_run> out;
  auto b = bounds();
  if (!b)
    return out;
  for (int y = b->y0; y <= b->y1; ++y) {
    int x = b->x0;
    while (x <= b->x1) {
      if (!get(x, y)) {
        ++x;
        continue;
      }
      int start = x;
      while (x + 1 <= b->x1 && get(x + 1, y))
        ++x;
      out.push_back({y, start, x});
      ++x;
    }
  }
  return out;
}

std::vector<cell_contour> cell_set::contours() const {
  // Directed boundary edges, interior on the left (y up, counter-clockwise).
  std::vector<edge> edges;
  for (const auto& run : runs()) {
    for (int x = run.x0; x <= run.x1; ++x) {
      int y = run.y;
      if (!get(x, y - 1))
        edges.push_back({{x, y}, {x + 1, y}});
      if (!get(x + 1, y))
        edges.push_back({{x + 1, y}, {x + 1, y + 1}});
      if (!get(x, y + 1))
        edges.push_back({{x + 1, y + 1}, {x, y + 1}});
      if (!get(x - 1, y))
        edges.push_back({{x, y + 1}, {x, y}});
    }
  }

  std::unordered_map<std::uint64_t, std::vector<int>> outgoing;
  for (int i = 0; i < static_cast<int>(edges.size()); ++i)
    outgoing[cell_key(edges[i].from.x, edges[i].from.y)].push_back(i);

  std::vector<cell_contour> result;
  for (int start = 0; start < static_cast<int>(edges.size()); ++start) {
    if (edges[start].used)
      continue;
    std::vector<cell_coord> ring;
    int cur = start;
    while (true) {
      edges[cur].used = true;
      ring.push_back(edges[cur].from);
      cell_coord end = edges[cur].to;
      int dx = end.x - edges[cur].from.x;
      int dy = end.y - edges[cur].from.y;
      // Prefer the sharpest left turn so corner-touching cells stay in
      // separate rings (cells connect through edges only).
      int next = -1;
      int best_score = -1;
      for (int cand : outgoing[cell_key(end.x, end.y)]) {
        if (edges[cand].used)
          continue;
        int cdx = edges[cand].to.x - end.x;
        int cdy = edges[cand].to.y - end.y;
        int cross = dx * cdy - dy * cdx; // > 0 left turn
        int score = sign(cross) > 0 ? 2 : (cross == 0 ? 1 : 0);
        if (score > best_score) {
          best_score = score;
          next = cand;
        }
      }
      if (next < 0)
        break;
      cur = next;
    }

    // Drop collinear vertices.
    std::vector<cell_coord> simple;
    std::size_t n = ring.size();
    for (std::size_t i = 0; i < n; ++i) {
      const auto& prev = ring[(i + n - 1) % n];
      const auto& v = ring[i];
      const auto& nxt = ring[(i + 1) % n];
      int cross = (v.x - prev.x) * (nxt.y - v.y) - (v.y - prev.y) * (nxt.x - v.x);
      if (cross != 0)
        simple.push_back(v);
    }
    cell_contour c;
    c.hole = contour_signed_area2(simple) < 0;
    c.vertices = std::move(simple);
    result.push_back(std::move(c));
  }
  return result;
}

std::optional<std::vector<cell_coord>> cell_set::flood_fill(int x, int y, std::size_t limit) const {
  auto b = bounds();
  if (!b)
    return std::nullopt;
  if (get(x, y))
    return std::vector<cell_coord>{};
  if (x < b->x0 || x > b->x1 || y < b->y0 || y > b->y1)
    return std::nullopt;
  std::vector<cell_coord> out;
  std::unordered_set<std::uint64_t> seen;
  std::deque<cell_coord> queue;
  queue.push_back({x, y});
  seen.insert(cell_key(x, y));
  while (!queue.empty()) {
    cell_coord c = queue.front();
    queue.pop_front();
    out.push_back(c);
    if (out.size() > limit)
      return std::nullopt;
    const int nx[4] = {c.x + 1, c.x - 1, c.x, c.x};
    const int ny[4] = {c.y, c.y, c.y + 1, c.y - 1};
    for (int i = 0; i < 4; ++i) {
      if (nx[i] < b->x0 || nx[i] > b->x1 || ny[i] < b->y0 || ny[i] > b->y1)
        return std::nullopt; // leaked out of the painted bounds: not enclosed
      if (get(nx[i], ny[i]))
        continue;
      if (seen.insert(cell_key(nx[i], ny[i])).second)
        queue.push_back({nx[i], ny[i]});
    }
  }
  return out;
}

std::vector<cell_chunk_data> cell_set::chunks() const {
  std::vector<cell_chunk_data> out;
  out.reserve(chunks_.size());
  for (const auto& [k, c] : chunks_) {
    cell_chunk_data d;
    d.cx = static_cast<int>(static_cast<std::int32_t>(k >> 32));
    d.cy = static_cast<int>(static_cast<std::int32_t>(k & 0xffffffffu));
    for (int r = 0; r < 16; ++r)
      d.rows[r] = c.rows[r];
    out.push_back(d);
  }
  std::sort(out.begin(), out.end(), [](const cell_chunk_data& a, const cell_chunk_data& b) {
    return a.cy != b.cy ? a.cy < b.cy : a.cx < b.cx;
  });
  return out;
}

void cell_set::set_chunk(const cell_chunk_data& d) {
  auto k = key(d.cx, d.cy);
  if (auto it = chunks_.find(k); it != chunks_.end()) {
    count_ -= it->second.count;
    chunks_.erase(it);
  }
  chunk c;
  for (int r = 0; r < 16; ++r) {
    c.rows[r] = d.rows[r];
    for (std::uint16_t bits = d.rows[r]; bits; bits = static_cast<std::uint16_t>(bits & (bits - 1)))
      ++c.count;
  }
  if (c.count == 0)
    return;
  count_ += c.count;
  chunks_.emplace(k, c);
}

bool cell_set::chunks_equal(const cell_set& o) const {
  if (count_ != o.count_ || chunks_.size() != o.chunks_.size())
    return false;
  for (const auto& [k, c] : chunks_) {
    auto it = o.chunks_.find(k);
    if (it == o.chunks_.end())
      return false;
    for (int r = 0; r < 16; ++r)
      if (c.rows[r] != it->second.rows[r])
        return false;
  }
  return true;
}

long long contour_signed_area2(const std::vector<cell_coord>& ring) {
  long long sum = 0;
  std::size_t n = ring.size();
  for (std::size_t i = 0; i < n; ++i) {
    const auto& a = ring[i];
    const auto& b = ring[(i + 1) % n];
    sum += static_cast<long long>(a.x) * b.y - static_cast<long long>(b.x) * a.y;
  }
  return sum;
}

} // namespace bdg::genie
