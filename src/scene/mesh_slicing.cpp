// MIT License © 2026 Binary Dice Games
/// @file mesh_slicing.cpp
/// @brief Nine-slice, tiling and fill geometry (spec/44_game_ui/DESIGN.md
///        sections 9.1 and 9.2).
#include "src/scene/mesh_slicing.hpp"

#include <algorithm>
#include <cmath>

namespace bdg::genie {

rect mesh_piece::bounds() const {
  rect r{p[0], p[0]};
  for (const vec2& q : p) {
    r.min.x = std::min(r.min.x, q.x);
    r.min.y = std::min(r.min.y, q.y);
    r.max.x = std::max(r.max.x, q.x);
    r.max.y = std::max(r.max.y, q.y);
  }
  return r;
}

namespace {

constexpr float kPi = 3.14159265358979f;

/// One span along an axis: local [p0, p1], image UV [t0, t1].
struct span {
  float p0, p1, t0, t1;
};

/// The three bands of a sliced axis: low border, middle (one or more
/// pieces), high border. Empty when of zero size.
struct axis_bands {
  std::vector<span> lo, mid, hi;
};

/// Splits [p0, p1] (UV [t0, t1]) into repeats of @p tile local units, the
/// last one cropped. A non-positive tile, or too many repeats, stretches.
std::vector<span> repeat(float p0, float p1, float t0, float t1, float tile, size_t max_count) {
  const float len = p1 - p0;
  if (len <= 0.0f)
    return {};
  if (tile <= 0.0f || std::ceil(len / tile) > static_cast<float>(max_count))
    return {{p0, p1, t0, t1}};
  std::vector<span> out;
  for (float at = p0; at < p1 - 1e-4f; at += tile) {
    const float end = std::min(at + tile, p1);
    out.push_back({at, end, t0, t0 + (t1 - t0) * (end - at) / tile});
  }
  return out;
}

/// The bands of one axis of @p total local units over an image of
/// @p source pixels with borders @p b0/@p b1 (pixels).
axis_bands bands(float origin, float total, float source, float b0, float b1, float scale, bool tile_mid,
    size_t max_count) {
  axis_bands out;
  float l0 = b0 * scale;
  float l1 = b1 * scale;
  if (l0 + l1 > total && l0 + l1 > 0.0f) {
    const float f = total / (l0 + l1);
    l0 *= f;
    l1 *= f;
  }
  const float u0 = b0 / source;
  const float u1 = 1.0f - b1 / source;
  if (l0 > 0.0f)
    out.lo.push_back({origin, origin + l0, 0.0f, u0});
  const float mid_tile = tile_mid ? (source - b0 - b1) * scale : 0.0f;
  out.mid = repeat(origin + l0, origin + total - l1, u0, u1, mid_tile, max_count);
  if (l1 > 0.0f)
    out.hi.push_back({origin + total - l1, origin + total, u1, 1.0f});
  return out;
}

mesh_piece piece(const span& x, const span& y) {
  mesh_piece q;
  q.p = {vec2{x.p0, y.p0}, vec2{x.p1, y.p0}, vec2{x.p1, y.p1}, vec2{x.p0, y.p1}};
  q.uv = {vec2{x.t0, y.t0}, vec2{x.t1, y.t0}, vec2{x.t1, y.t1}, vec2{x.t0, y.t1}};
  return q;
}

std::vector<span> concat(const axis_bands& b) {
  std::vector<span> out = b.lo;
  out.insert(out.end(), b.mid.begin(), b.mid.end());
  out.insert(out.end(), b.hi.begin(), b.hi.end());
  return out;
}

/// The sliced (or tiled) pieces; empty when too many.
std::vector<mesh_piece> sliced(const mesh_slice_params& m, vec2 origin, bool tile_edges, bool tile_center,
    bool hide_center, size_t max_count) {
  const auto& b = m.border;
  const float s = m.border_scale > 0.0f ? m.border_scale : 1.0f;
  const axis_bands xe = bands(origin.x, m.width, m.image_size.x, b[0], b[2], s, tile_edges, max_count);
  const axis_bands ye = bands(origin.y, m.height, m.image_size.y, b[1], b[3], s, tile_edges, max_count);
  const axis_bands xc = bands(origin.x, m.width, m.image_size.x, b[0], b[2], s, tile_center, max_count);
  const axis_bands yc = bands(origin.y, m.height, m.image_size.y, b[1], b[3], s, tile_center, max_count);
  std::vector<mesh_piece> out;
  // Top and bottom bands: corners and the horizontal edges.
  for (const std::vector<span>* row : {&ye.lo, &ye.hi}) {
    for (const span& y : *row)
      for (const span& x : concat(xe))
        out.push_back(piece(x, y));
  }
  // Middle band: the vertical edges and the centre.
  for (const span& y : ye.mid) {
    for (const span& x : xe.lo)
      out.push_back(piece(x, y));
    for (const span& x : xe.hi)
      out.push_back(piece(x, y));
  }
  if (!hide_center)
    for (const span& y : yc.mid)
      for (const span& x : xc.mid)
        out.push_back(piece(x, y));
  if (out.size() > max_count)
    return {};
  return out;
}

/// Crops axis-aligned @p q to [lo, hi] along x (@p axis 0) or y (1),
/// interpolating its UVs; false when nothing remains.
bool crop(mesh_piece& q, int axis, float lo, float hi) {
  auto coord = [axis](vec2& v) -> float& { return axis == 0 ? v.x : v.y; };
  const float a = coord(q.p[0]);
  const float b = coord(q.p[2]);
  const float c0 = std::max(a, lo);
  const float c1 = std::min(b, hi);
  if (c1 - c0 <= 1e-6f)
    return false;
  const float ta = coord(q.uv[0]);
  const float tb = coord(q.uv[2]);
  auto lerp_t = [&](float p) { return b != a ? ta + (tb - ta) * (p - a) / (b - a) : ta; };
  for (int k = 0; k < 4; ++k) {
    float& p = coord(q.p[static_cast<size_t>(k)]);
    float& t = coord(q.uv[static_cast<size_t>(k)]);
    const float np = std::abs(p - a) < std::abs(p - b) ? c0 : c1;
    p = np;
    t = lerp_t(np);
  }
  return true;
}

/// Where a ray from @p c at @p angle (radians, +y down) leaves @p r.
vec2 ray_exit(const rect& r, vec2 c, float angle) {
  const float dx = std::cos(angle);
  const float dy = std::sin(angle);
  float t = 1e30f;
  if (dx > 1e-6f)
    t = std::min(t, (r.max.x - c.x) / dx);
  else if (dx < -1e-6f)
    t = std::min(t, (r.min.x - c.x) / dx);
  if (dy > 1e-6f)
    t = std::min(t, (r.max.y - c.y) / dy);
  else if (dy < -1e-6f)
    t = std::min(t, (r.min.y - c.y) / dy);
  t = std::max(t, 0.0f);
  return {c.x + dx * t, c.y + dy * t};
}

std::vector<mesh_piece> radial(const mesh_slice_params& m, const rect& r) {
  const float deg = kPi / 180.0f;
  vec2 c{(r.min.x + r.max.x) * 0.5f, (r.min.y + r.max.y) * 0.5f};
  float start = -90.0f; // up
  float sweep = 360.0f;
  if (m.fill == fill_method::radial360) {
    start = m.origin == fill_origin::right ? 0.0f
        : m.origin == fill_origin::bottom  ? 90.0f
        : m.origin == fill_origin::left    ? 180.0f
                                           : -90.0f;
  } else if (m.fill == fill_method::radial180) {
    sweep = 180.0f;
    // Centre on the origin side; sweep from one end of it to the other.
    switch (m.origin) {
    case fill_origin::top:
      c = {c.x, r.min.y};
      start = 0.0f; // right, then down, then left
      break;
    case fill_origin::left:
      c = {r.min.x, c.y};
      start = -90.0f;
      break;
    case fill_origin::right:
      c = {r.max.x, c.y};
      start = 90.0f;
      break;
    default: // bottom
      c = {c.x, r.max.y};
      start = 180.0f;
      break;
    }
  } else {
    sweep = 90.0f;
    switch (m.origin) {
    case fill_origin::top_left:
      c = r.min;
      start = 0.0f;
      break;
    case fill_origin::top_right:
      c = {r.max.x, r.min.y};
      start = 90.0f;
      break;
    case fill_origin::bottom_right:
      c = r.max;
      start = 180.0f;
      break;
    default: // bottom-left
      c = {r.min.x, r.max.y};
      start = -90.0f;
      break;
    }
  }
  float dir = 1.0f;
  if (!m.clockwise) {
    start += sweep;
    dir = -1.0f;
  }
  const float filled = sweep * std::clamp(m.amount, 0.0f, 1.0f);

  // Boundary points: the start, the corners inside the sweep, the end.
  struct mark {
    float rel;
    vec2 p;
  };
  std::vector<mark> marks{{0.0f, ray_exit(r, c, start * deg)}};
  const vec2 corners[4] = {r.min, {r.max.x, r.min.y}, r.max, {r.min.x, r.max.y}};
  for (const vec2& k : corners) {
    const vec2 d = k - c;
    if (std::abs(d.x) < 1e-6f && std::abs(d.y) < 1e-6f)
      continue;
    float a = std::atan2(d.y, d.x) / deg;
    float rel = std::fmod((a - start) * dir, 360.0f);
    if (rel < 0.0f)
      rel += 360.0f;
    if (rel > 1e-4f && rel < filled - 1e-4f)
      marks.push_back({rel, k});
  }
  marks.push_back({filled, ray_exit(r, c, (start + dir * filled) * deg)});
  std::sort(marks.begin(), marks.end(), [](const mark& a, const mark& b) { return a.rel < b.rel; });

  const float w = r.max.x - r.min.x;
  const float h = r.max.y - r.min.y;
  auto uv = [&](vec2 p) {
    return vec2{w != 0.0f ? (p.x - r.min.x) / w : 0.0f, h != 0.0f ? (p.y - r.min.y) / h : 0.0f};
  };
  std::vector<mesh_piece> out;
  for (size_t i = 0; i + 1 < marks.size(); ++i) {
    const vec2 a = marks[i].p;
    const vec2 b = marks[i + 1].p;
    const float area = (a.x - c.x) * (b.y - c.y) - (a.y - c.y) * (b.x - c.x);
    if (std::abs(area) < 1e-8f)
      continue;
    mesh_piece q;
    q.p = {c, a, b, b};
    q.uv = {uv(c), uv(a), uv(b), uv(b)};
    out.push_back(q);
  }
  return out;
}

} // namespace

std::vector<mesh_piece> build_mesh_pieces(const mesh_slice_params& m) {
  if (m.fill != fill_method::none && m.amount <= 0.0f)
    return {};
  const vec2 origin{-m.width * m.pivot.x, -m.height * m.pivot.y};
  const rect full{origin, {origin.x + m.width, origin.y + m.height}};
  const bool known_image = m.image_size.x > 0.0f && m.image_size.y > 0.0f;
  const bool radial_fill =
      m.fill == fill_method::radial90 || m.fill == fill_method::radial180 || m.fill == fill_method::radial360;

  if (radial_fill && m.amount < 1.0f)
    return radial(m, full); // Simple only: the grid and slicing are ignored

  std::vector<mesh_piece> out;
  if (m.mode != mesh_draw_mode::simple && known_image) {
    const bool has_border = m.border[0] > 0.0f || m.border[1] > 0.0f || m.border[2] > 0.0f || m.border[3] > 0.0f;
    const bool tiled = m.mode == mesh_draw_mode::tiled;
    const bool tile_edges = tiled || m.edges == slice_span::tile;
    const bool tile_center = tiled || m.center == slice_span::tile;
    const bool hide_center = !tiled && m.center == slice_span::hidden && has_border;
    out = sliced(m, origin, tile_edges, tile_center, hide_center, kMaxMeshPieces);
    if (out.empty() && (tile_edges || tile_center)) // too many tiles: stretch
      out = sliced(m, origin, false, false, hide_center, kMaxMeshPieces);
  } else {
    const int cols = std::max(1, m.grid_cols);
    const int rows = std::max(1, m.grid_rows);
    const float cw = m.width / static_cast<float>(cols);
    const float ch = m.height / static_cast<float>(rows);
    for (int row = 0; row < rows; ++row) {
      for (int col = 0; col < cols; ++col) {
        const span x{origin.x + static_cast<float>(col) * cw, origin.x + static_cast<float>(col + 1) * cw,
            static_cast<float>(col) / static_cast<float>(cols), static_cast<float>(col + 1) / static_cast<float>(cols)};
        const span y{origin.y + static_cast<float>(row) * ch, origin.y + static_cast<float>(row + 1) * ch,
            static_cast<float>(row) / static_cast<float>(rows), static_cast<float>(row + 1) / static_cast<float>(rows)};
        out.push_back(piece(x, y));
      }
    }
  }

  if ((m.fill == fill_method::horizontal || m.fill == fill_method::vertical) && m.amount < 1.0f) {
    const int axis = m.fill == fill_method::horizontal ? 0 : 1;
    const float lo = axis == 0 ? full.min.x : full.min.y;
    const float hi = axis == 0 ? full.max.x : full.max.y;
    const float len = (hi - lo) * std::clamp(m.amount, 0.0f, 1.0f);
    const bool from_high = axis == 0 ? m.origin == fill_origin::right : m.origin == fill_origin::bottom;
    const float c0 = from_high ? hi - len : lo;
    const float c1 = from_high ? hi : lo + len;
    std::vector<mesh_piece> kept;
    for (mesh_piece& q : out)
      if (crop(q, axis, c0, c1))
        kept.push_back(q);
    out = std::move(kept);
  }
  return out;
}

} // namespace bdg::genie
