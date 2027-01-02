// MIT License © 2026 Binary Dice Games
/**
 * @file block_shape.cpp
 * @brief The block shape catalogue (spec/71_block_shapes/DESIGN.md 3.2, 3.3).
 *        `prototypes/block_shapes.py` there holds the same shapes.
 */
#include "src/scene/block_shape.hpp"

#include "src/bison/bison_sync.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <numbers>
#include <string_view>
#include <utility>

namespace bdg::genie {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kEps = 1e-5f;
/// Thickness of a thin wall, in cells.
constexpr float kThin = 1.0f / 16.0f;

using outline = std::vector<vec2>;
using face_list = std::vector<block_face>;

vec3 cross(const vec3& a, const vec3& b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

// ── Faces ────────────────────────────────────────────────────────────────────

/// The normal by corner order: outward when they run clockwise from outside.
vec3 newell(const std::array<vec3, 4>& p) {
  const vec3 n = cross(p[1] - p[0], p[2] - p[0]) + cross(p[2] - p[0], p[3] - p[0]);
  const float length = n.length();
  return length > 0.0f ? n * (1.0f / length) : n;
}

block_face make_face(std::optional<tile_face> side, const std::array<vec3, 4>& p) {
  block_face f{side, p, {}, newell(p)};
  for (size_t i = 0; i < 4; ++i)
    f.uv[i] = planar_block_uv(side.value_or(tile_face::floor), p[i]);
  return f;
}

block_face make_face(std::optional<tile_face> side, const std::array<vec3, 4>& p, const std::array<vec2, 4>& uv) {
  return {side, p, uv, newell(p)};
}

/// Runs the corners the other way round.
void reverse(block_face& f) {
  std::reverse(f.p.begin(), f.p.end());
  std::reverse(f.uv.begin(), f.uv.end());
  f.normal = newell(f.p);
}

/// A convex cap as quads; a triangle doubles its last corner.
void add_fan(face_list& out, std::optional<tile_face> side, const std::vector<vec3>& pts) {
  for (size_t i = 1; i + 1 < pts.size(); i += 2)
    out.push_back(make_face(side, {pts[0], pts[i], pts[i + 1], pts[std::min(i + 2, pts.size() - 1)]}));
}

std::vector<vec3> at_height(const outline& foot, float z) {
  std::vector<vec3> out;
  for (const vec2 p : foot)
    out.push_back({p.x, p.y, z});
  return out;
}

/// The side of the cell a ground direction points at.
tile_face side_toward(float nx, float ny) {
  if (std::abs(ny) >= std::abs(nx) - 1e-6f)
    return ny > 0.0f ? tile_face::south : tile_face::north;
  return nx > 0.0f ? tile_face::east : tile_face::west;
}

/// Upright walls on an outline that runs clockwise seen from above, y down:
/// (0,0), (1,0), (1,1), (0,1).
void add_walls(face_list& out, const outline& foot, float z0, float z1) {
  for (size_t i = 0; i < foot.size(); ++i) {
    const vec2 a = foot[i], b = foot[(i + 1) % foot.size()];
    // From outside, the end reached last is on the left.
    out.push_back(make_face(
        side_toward(b.y - a.y, a.x - b.x), {vec3{b.x, b.y, z1}, {a.x, a.y, z1}, {a.x, a.y, z0}, {b.x, b.y, z0}}));
  }
}

const outline& square() {
  static const outline s{{0, 0}, {1, 0}, {1, 1}, {0, 1}};
  return s;
}

/// A prism with its bottom and top caps.
face_list prism(const outline& foot, float height) {
  face_list out;
  add_walls(out, foot, 0.0f, height);
  add_fan(out, tile_face::floor, at_height(foot, height));
  return out;
}

/// The bottom of a part standing on @p foot: only the color shows there.
void add_bottom(face_list& out, const outline& foot, float z = 0.0f) {
  std::vector<vec3> pts = at_height(foot, z);
  std::reverse(pts.begin(), pts.end());
  add_fan(out, std::nullopt, pts);
}

/// Points of an arc: azimuth 0 is south, turning to the east.
outline ring(vec2 center, float r, float from, float to, int segments) {
  outline out;
  for (int i = 0; i <= segments; ++i) {
    const float t = from + (to - from) * static_cast<float>(i) / static_cast<float>(segments);
    out.push_back({center.x + r * std::sin(t), center.y + r * std::cos(t)});
  }
  return out;
}

outline circle(float r, int segments) {
  outline out = ring({0.5f, 0.5f}, r, 0.0f, 2.0f * kPi, segments);
  out.pop_back();
  std::reverse(out.begin(), out.end()); // clockwise from above
  return out;
}

/// A curved upright surface through @p profile ((radius, z) from the bottom
/// up). A quarter turn shows one whole tile, cropped to its middle @p crop, and
/// less of it where the shape is narrower.
void add_lathe(face_list& out, const std::vector<vec2>& profile, int segments, vec2 center, float from, float to,
    float crop) {
  constexpr tile_face kAround[] = {tile_face::south, tile_face::east, tile_face::north, tile_face::west};
  constexpr float kQuarter = kPi / 2.0f;
  float widest = 0.0f;
  for (const vec2 p : profile)
    widest = std::max(widest, p.x);
  const float step = (to - from) / static_cast<float>(segments);
  for (int i = 0; i < segments; ++i) {
    const float a = from + step * static_cast<float>(i), b = a + step;
    const float turn = (a + b) * 0.5f / kQuarter;
    const float quarter = std::floor(turn + 0.5f + 1e-4f);
    const float middle = turn - quarter + 0.5f, half = step / kQuarter * 0.5f;
    const tile_face side = kAround[static_cast<int>(quarter) % 4];
    const auto across = [&](float u, float r) { return 0.5f + (u - 0.5f) * crop * r / widest; };
    const auto at = [&](float t, vec2 p) {
      return vec3{center.x + p.x * std::sin(t), center.y + p.x * std::cos(t), p.y};
    };
    for (size_t k = 0; k + 1 < profile.size(); ++k) {
      const vec2 lo = profile[k], hi = profile[k + 1];
      out.push_back(make_face(side, {at(a, hi), at(b, hi), at(b, lo), at(a, lo)},
          {vec2{across(middle - half, hi.x), 1.0f - hi.y}, {across(middle + half, hi.x), 1.0f - hi.y},
              {across(middle + half, lo.x), 1.0f - lo.y}, {across(middle - half, lo.x), 1.0f - lo.y}}));
    }
  }
}

// ── The catalogue ────────────────────────────────────────────────────────────

using part_list = std::vector<face_list>;

struct form {
  part_list parts;
  outline foot = square();
  float radius = 0.0f;
  bool walkable = true; ///< Whether a surface that shows the top can be stood on.
};

form solid(face_list faces, outline foot = square(), float radius = 0.0f) {
  add_bottom(faces, foot);
  return {{std::move(faces)}, std::move(foot), radius};
}

form box(float height, outline foot = square()) {
  return solid(prism(foot, height), foot);
}

form box_form(int32_t w, int32_t d, int32_t h) {
  const auto x = static_cast<float>(w), y = static_cast<float>(d);
  return box(static_cast<float>(h), {{0, 0}, {x, 0}, {x, y}, {0, y}});
}

form upright_cylinder(float r, int segments, float crop) {
  const outline foot = circle(r, segments);
  face_list faces;
  add_lathe(faces, {{r, 0.0f}, {r, 1.0f}}, segments, {0.5f, 0.5f}, 0.0f, 2.0f * kPi, crop);
  add_fan(faces, tile_face::floor, at_height(foot, 1.0f));
  return solid(std::move(faces), foot, r);
}

/// Rises to the north.
face_list wedge_faces(float low, float high) {
  constexpr tile_face kTop = tile_face::floor;
  face_list out{make_face(kTop, {vec3{0, 0, high}, {1, 0, high}, {1, 1, low}, {0, 1, low}},
                    {vec2{0, 0}, {1, 0}, {1, 1}, {0, 1}}),
      make_face(tile_face::north, {vec3{1, 0, high}, {0, 0, high}, {0, 0, 0}, {1, 0, 0}}),
      make_face(tile_face::east, {vec3{1, 1, low}, {1, 0, high}, {1, 0, 0}, {1, 1, 0}}),
      make_face(tile_face::west, {vec3{0, 0, high}, {0, 1, low}, {0, 1, 0}, {0, 0, 0}})};
  if (low > 0.0f)
    out.push_back(make_face(tile_face::south, {vec3{0, 1, low}, {1, 1, low}, {1, 1, 0}, {0, 1, 0}}));
  return out;
}

block_face triangle(tile_face side, vec3 a, vec3 b, vec3 c) {
  return make_face(side, {a, a, b, c});
}

form outer_corner() {
  const vec3 top{0, 0, 1};
  return solid({triangle(tile_face::floor, top, {1, 1, 0}, {0, 1, 0}),
      triangle(tile_face::floor, top, {1, 0, 0}, {1, 1, 0}), triangle(tile_face::north, top, {0, 0, 0}, {1, 0, 0}),
      triangle(tile_face::west, top, {0, 1, 0}, {0, 0, 0})});
}

form inner_corner() {
  const vec3 a{0, 0, 1}, low{1, 1, 0};
  face_list east{triangle(tile_face::floor, a, {1, 0, 1}, low), triangle(tile_face::east, {1, 0, 1}, {1, 0, 0}, low),
      make_face(tile_face::north, {vec3{1, 0, 1}, a, {0, 0, 0}, {1, 0, 0}})};
  face_list south{triangle(tile_face::floor, a, low, {0, 1, 1}), triangle(tile_face::south, {0, 1, 1}, low, {0, 1, 0}),
      make_face(tile_face::west, {a, {0, 1, 1}, {0, 1, 0}, {0, 0, 0}})};
  add_bottom(east, {{0, 0}, {1, 0}, {1, 1}});
  add_bottom(south, {{0, 0}, {1, 1}, {0, 1}});
  return {{std::move(east), std::move(south)}};
}

form stairs() {
  constexpr int kSteps = 4;
  constexpr float kRise = 1.0f / kSteps;
  form out;
  for (int i = 0; i < kSteps; ++i) {
    const float y1 = 1.0f - static_cast<float>(i) * kRise, y0 = y1 - kRise;
    const float z0 = static_cast<float>(i) * kRise, z1 = z0 + kRise;
    face_list step{make_face(tile_face::floor, {vec3{0, y0, z1}, {1, y0, z1}, {1, y1, z1}, {0, y1, z1}}),
        make_face(tile_face::south, {vec3{0, y1, z1}, {1, y1, z1}, {1, y1, z0}, {0, y1, z0}}),
        make_face(tile_face::east, {vec3{1, y1, z1}, {1, y0, z1}, {1, y0, 0}, {1, y1, 0}}),
        make_face(tile_face::west, {vec3{0, y0, z1}, {0, y1, z1}, {0, y1, 0}, {0, y0, 0}})};
    if (i == kSteps - 1)
      step.push_back(make_face(tile_face::north, {vec3{1, y0, 1}, {0, y0, 1}, {0, y0, 0}, {1, y0, 0}}));
    add_bottom(step, {{0, y0}, {1, y0}, {1, y1}, {0, y1}});
    out.parts.push_back(std::move(step));
  }
  return out;
}

form gable() {
  constexpr tile_face kTop = tile_face::floor;
  return solid({make_face(kTop, {vec3{0, 0.5f, 1}, {1, 0.5f, 1}, {1, 1, 0}, {0, 1, 0}}),
      make_face(kTop, {vec3{1, 0.5f, 1}, {0, 0.5f, 1}, {0, 0, 0}, {1, 0, 0}}),
      triangle(tile_face::east, {1, 0.5f, 1}, {1, 0, 0}, {1, 1, 0}),
      triangle(tile_face::west, {0, 0.5f, 1}, {0, 1, 0}, {0, 0, 0})});
}

form pyramid() {
  const vec3 c{0.5f, 0.5f, 1};
  return solid({triangle(tile_face::south, c, {1, 1, 0}, {0, 1, 0}), triangle(tile_face::east, c, {1, 0, 0}, {1, 1, 0}),
      triangle(tile_face::north, c, {0, 0, 0}, {1, 0, 0}), triangle(tile_face::west, c, {0, 1, 0}, {0, 0, 0})});
}

/// The south-east edge is rounded, radius half a cell.
form rounded_corner() {
  outline foot = ring({0.5f, 0.5f}, 0.5f, 0.0f, kPi / 2.0f, 4); // south point to east point
  std::reverse(foot.begin(), foot.end());
  foot.insert(foot.begin(), {{0, 0}, {1, 0}});
  foot.push_back({0, 1});
  face_list faces;
  add_lathe(faces, {{0.5f, 0.0f}, {0.5f, 1.0f}}, 4, {0.5f, 0.5f}, 0.0f, kPi / 2.0f, 1.0f);
  faces.push_back(make_face(tile_face::south, {vec3{0, 1, 1}, {0.5f, 1, 1}, {0.5f, 1, 0}, {0, 1, 0}}));
  faces.push_back(make_face(tile_face::east, {vec3{1, 0.5f, 1}, {1, 0, 1}, {1, 0, 0}, {1, 0.5f, 0}}));
  faces.push_back(make_face(tile_face::north, {vec3{1, 0, 1}, {0, 0, 1}, {0, 0, 0}, {1, 0, 0}}));
  faces.push_back(make_face(tile_face::west, {vec3{0, 0, 1}, {0, 1, 1}, {0, 1, 0}, {0, 0, 0}}));
  add_fan(faces, tile_face::floor, at_height(foot, 1.0f));
  return solid(std::move(faces), foot);
}

/// A quarter of a cylinder two cells wide, about the north-west corner.
form quarter_round() {
  constexpr int kSegments = 6;
  outline foot = ring({0, 0}, 1.0f, 0.0f, kPi / 2.0f, kSegments);
  std::reverse(foot.begin(), foot.end());
  foot.insert(foot.begin(), {0, 0});
  face_list faces;
  // Its arc stands for two sides of the cell: each eighth of a turn is a tile.
  for (int i = 0; i < kSegments; ++i) {
    const float a = static_cast<float>(i) / kSegments * 2.0f, b = static_cast<float>(i + 1) / kSegments * 2.0f;
    const bool south = i < kSegments / 2;
    const auto at = [&](float t, float z) {
      return vec3{std::sin(t * kPi / 4.0f), std::cos(t * kPi / 4.0f), z};
    };
    const float ua = south ? a : a - 1.0f, ub = south ? b : b - 1.0f;
    faces.push_back(make_face(south ? tile_face::south : tile_face::east, {at(a, 1), at(b, 1), at(b, 0), at(a, 0)},
        {vec2{ua, 0}, {ub, 0}, {ub, 1}, {ua, 1}}));
  }
  faces.push_back(make_face(tile_face::north, {vec3{1, 0, 1}, {0, 0, 1}, {0, 0, 0}, {1, 0, 0}}));
  faces.push_back(make_face(tile_face::west, {vec3{0, 0, 1}, {0, 1, 1}, {0, 1, 0}, {0, 0, 0}}));
  add_fan(faces, tile_face::floor, at_height(foot, 1.0f));
  return solid(std::move(faces), foot);
}

form turned_solid(const std::vector<vec2>& profile) {
  constexpr int kSegments = 16;
  face_list faces;
  add_lathe(faces, profile, kSegments, {0.5f, 0.5f}, 0.0f, 2.0f * kPi, 1.0f);
  return solid(std::move(faces), circle(profile[0].x, kSegments), profile[0].x);
}

/// A convex outline in (y, z), listed from the south over the top to the
/// north, drawn out from west to east. Steep faces show a side.
form extruded(const std::vector<vec2>& profile) {
  face_list faces;
  for (size_t i = 0; i + 1 < profile.size(); ++i) {
    const vec2 a = profile[i], b = profile[i + 1];
    if (std::abs(a.y) < kEps && std::abs(b.y) < kEps)
      continue; // the ground: added with the bottom
    const bool steep = std::abs(b.x - a.x) < std::abs(b.y - a.y);
    const tile_face side = !steep ? tile_face::floor : a.x > 0.5f ? tile_face::south : tile_face::north;
    // Seen from outside, up is toward the ridge on the south, away on the north.
    faces.push_back(make_face(side, {vec3{0, b.x, b.y}, {1, b.x, b.y}, {1, a.x, a.y}, {0, a.x, a.y}}));
  }
  std::vector<vec3> east, west;
  for (const vec2 p : profile)
    east.push_back({1, p.x, p.y});
  for (auto it = profile.rbegin(); it != profile.rend(); ++it)
    west.push_back({0, it->x, it->y});
  add_fan(faces, tile_face::east, east);
  add_fan(faces, tile_face::west, west);
  return solid(std::move(faces));
}

form barrel() {
  constexpr int kSegments = 8;
  std::vector<vec2> profile;
  for (int i = 0; i <= kSegments; ++i) {
    const float a = kPi * static_cast<float>(i) / kSegments;
    profile.push_back({0.5f + 0.5f * std::cos(a), std::max(0.0f, 0.5f * std::sin(a))});
  }
  return extruded(profile);
}

form rounded_edge() {
  constexpr int kSegments = 4;
  std::vector<vec2> profile{{1, 0}};
  for (int i = 0; i <= kSegments; ++i) {
    const float a = kPi / 2.0f * static_cast<float>(i) / kSegments;
    profile.push_back({0.5f + 0.5f * std::cos(a), 0.5f + 0.5f * std::sin(a)});
  }
  profile.push_back({0, 1});
  profile.push_back({0, 0});
  return extruded(profile);
}

/// Its flatter cap shows the top's tile from straight above: sides reaching the
/// middle would squeeze theirs into a star.
form dome() {
  constexpr int kSegments = 16;
  std::vector<vec2> profile;
  for (int i = 0; i < 3; ++i) {
    const float a = kPi / 6.0f * static_cast<float>(i);
    profile.push_back({0.5f * std::cos(a), 0.5f * std::sin(a)});
  }
  form out = turned_solid(profile);
  const std::vector<vec3> rim = at_height(circle(profile.back().x, kSegments), profile.back().y);
  for (size_t i = 0; i < rim.size(); ++i)
    out.parts[0].push_back(triangle(tile_face::floor, {0.5f, 0.5f, 0.5f}, rim[i], rim[(i + 1) % rim.size()]));
  out.walkable = false; // its edge is low, and nobody should climb it from there
  return out;
}

/// The front of an upright surface through the middle of the cell.
block_face middle_face() {
  return make_face(tile_face::south, {vec3{0, 0.5f, 1}, {1, 0.5f, 1}, {1, 0.5f, 0}, {0, 0.5f, 0}});
}

/// The ground under it: a strip as thick as a thin wall.
outline middle_strip() {
  const float h = kThin * 0.5f;
  return {{0, 0.5f - h}, {1, 0.5f - h}, {1, 0.5f + h}, {0, 0.5f + h}};
}

/// Bodies go round it as round a barrel; `shape_seen()` gives what is drawn.
form card() {
  constexpr float kRadius = 0.375f;
  outline foot;
  for (int i = 0; i < 8; ++i) {
    const float a = kPi * (2.0f * static_cast<float>(i) + 1.0f) / 8.0f;
    foot.push_back({0.5f + kRadius * std::cos(a), 0.5f + kRadius * std::sin(a)});
  }
  form out{{{middle_face()}}, foot};
  out.radius = kRadius;
  return out;
}

form sheet() {
  return {{{middle_face(),
              make_face(tile_face::north, {vec3{1, 0.5f, 1}, {0, 0.5f, 1}, {0, 0.5f, 0}, {1, 0.5f, 0}})}},
      middle_strip()};
}

struct entry {
  block_shape_info info;
  form (*make)();
};

/// Ids are stored in maps: never reuse or renumber one.
const std::vector<entry>& entries() {
  static const std::vector<entry> all{
      {{16, "cube", "Cube", "Full"}, [] { return box(1.0f); }},
      {{17, "slab_low", "Slab 1/4", "Full"}, [] { return box(0.25f); }},
      {{18, "slab", "Slab 1/2", "Full"}, [] { return box(0.5f); }},
      {{19, "slab_high", "Slab 3/4", "Full"}, [] { return box(0.75f); }},
      {{20, "ramp", "Ramp", "Slopes"}, [] { return solid(wedge_faces(0.0f, 1.0f)); }},
      {{21, "wedge", "Wedge", "Slopes"}, [] { return solid(wedge_faces(0.0f, 1.0f)); }},
      {{22, "wedge_low", "Low wedge", "Slopes"}, [] { return solid(wedge_faces(0.0f, 0.5f)); }},
      {{23, "wedge_high", "High wedge", "Slopes"}, [] { return solid(wedge_faces(0.5f, 1.0f)); }},
      {{24, "outer_corner", "Outer corner", "Slopes"}, outer_corner},
      {{25, "inner_corner", "Inner corner", "Slopes"}, inner_corner},
      {{26, "stairs", "Stairs", "Slopes"}, stairs},
      {{27, "gable", "Gable", "Slopes"}, gable},
      {{28, "pyramid", "Pyramid", "Slopes"}, pyramid},
      {{29, "diagonal", "Diagonal", "Cut"}, [] { return box(1.0f, {{0, 0}, {1, 0}, {0, 1}}); }},
      {{30, "half", "Half", "Cut"}, [] { return box(1.0f, {{0, 0.5f}, {1, 0.5f}, {1, 1}, {0, 1}}); }},
      {{31, "panel", "Panel", "Cut"}, [] { return box(1.0f, {{0, 0.75f}, {1, 0.75f}, {1, 1}, {0, 1}}); }},
      {{32, "cylinder", "Cylinder", "Round"}, [] { return upright_cylinder(0.5f, 16, 1.0f); }},
      {{33, "column", "Column", "Round"}, [] { return upright_cylinder(0.25f, 12, 0.5f); }},
      {{34, "pole", "Pole", "Round"}, [] { return upright_cylinder(0.125f, 8, 0.25f); }},
      {{35, "rounded", "Rounded corner", "Round"}, rounded_corner},
      {{36, "quarter", "Quarter round", "Round"}, quarter_round},
      {{37, "cone", "Cone", "Round"}, [] { return turned_solid({{0.5f, 0.0f}, {0.0f, 1.0f}}); }},
      {{38, "dome", "Dome", "Round"}, dome},
      {{39, "barrel", "Barrel", "Round"}, barrel},
      {{40, "rounded_edge", "Rounded edge", "Round"}, rounded_edge},
      {{41, "card", "Card", "Flat"}, card},
      {{42, "sheet", "Sheet", "Flat"}, sheet},
  };
  return all;
}

// ── Turning, flipping, measuring ─────────────────────────────────────────────

vec2 turn_right(vec2 p, int turns) {
  for (int i = 0; i < turns; ++i)
    p = {1.0f - p.y, p.x};
  return p;
}

/// Turns a face with its shape. Its tile stays on its side of the cell: a
/// face turned from south to west shows the west tile.
block_face turned(block_face f, int turns) {
  if (turns == 0)
    return f;
  const bool level = std::abs(f.normal.z) > 0.999f;
  for (vec3& p : f.p) {
    const vec2 q = turn_right(p.xy(), turns);
    p = {q.x, q.y, p.z};
  }
  f.normal = newell(f.p);
  if (f.side && *f.side != tile_face::floor)
    f.side = static_cast<tile_face>((static_cast<int>(*f.side) - 1 + turns) % 4 + 1);
  else if (level) // a slope keeps the tile's top uphill, a level top the map's
    for (size_t i = 0; i < 4; ++i)
      f.uv[i] = planar_block_uv(tile_face::floor, f.p[i]);
  return f;
}

block_face flipped(block_face f) {
  for (vec3& p : f.p)
    p.z = 1.0f - p.z;
  const bool was_bottom = !f.side && f.normal.z < -0.999f;
  if (f.side && *f.side != tile_face::floor) {
    for (vec2& uv : f.uv)
      uv.y = 1.0f - uv.y;
  } else if (was_bottom) {
    f.side = tile_face::floor;
  } else {
    f.side.reset(); // its top is now the underside, which has no slot
  }
  reverse(f);
  return f;
}

/// Fills in the cell sides @p f looks toward and lies on.
void judge(block_face& f) {
  struct axis {
    uint8_t bit;
    float lean;
    float (*off)(const vec3&);
  };
  const axis axes[] = {
      {block_side_bit(tile_face::south), f.normal.y, [](const vec3& p) { return 1.0f - p.y; }},
      {block_side_bit(tile_face::west), -f.normal.x, [](const vec3& p) { return p.x; }},
      {block_side_bit(tile_face::north), -f.normal.y, [](const vec3& p) { return p.y; }},
      {block_side_bit(tile_face::east), f.normal.x, [](const vec3& p) { return 1.0f - p.x; }},
      {kCoversTop, f.normal.z, [](const vec3& p) { return 1.0f - p.z; }},
      {kCoversBottom, -f.normal.z, [](const vec3& p) { return p.z; }},
  };
  f.toward = f.on = 0;
  for (const axis& a : axes) {
    if (a.lean > 1e-5f)
      f.toward |= a.bit;
    if (std::all_of(f.p.begin(), f.p.end(), [&](const vec3& p) { return std::abs(a.off(p)) < kEps; }))
      f.on |= a.bit;
  }
}

/// Area of the faces lying on the plane where @p on_plane holds.
template <typename OnPlane>
bool fills(const block_shape& s, const OnPlane& on_plane) {
  float area = 0.0f;
  for (const auto& part : s.parts)
    for (const block_face& f : part)
      if (std::all_of(f.p.begin(), f.p.end(), on_plane))
        area += 0.5f * (cross(f.p[1] - f.p[0], f.p[2] - f.p[0]) + cross(f.p[2] - f.p[0], f.p[3] - f.p[0])).length();
  return area > 1.0f - 1e-3f;
}

void measure(block_shape& s) {
  s.bottom = 1.0f;
  s.top = 0.0f;
  s.shows = 0;
  for (auto& part : s.parts)
    for (block_face& f : part) {
      judge(f);
      for (const vec3& p : f.p) {
        s.bottom = std::min(s.bottom, p.z);
        s.top = std::max(s.top, p.z);
      }
      if (f.side)
        s.shows |= *f.side == tile_face::floor ? kCoversTop : block_side_bit(*f.side);
      if (f.side == tile_face::floor && f.normal.z > 0.5f)
        s.walkable = true;
    }
  const auto near = [](float a, float b) { return std::abs(a - b) < kEps; };
  s.covers = 0;
  if (fills(s, [&](const vec3& p) { return near(p.y, 1.0f); }))
    s.covers |= block_side_bit(tile_face::south);
  if (fills(s, [&](const vec3& p) { return near(p.x, 0.0f); }))
    s.covers |= block_side_bit(tile_face::west);
  if (fills(s, [&](const vec3& p) { return near(p.y, 0.0f); }))
    s.covers |= block_side_bit(tile_face::north);
  if (fills(s, [&](const vec3& p) { return near(p.x, 1.0f); }))
    s.covers |= block_side_bit(tile_face::east);
  if (fills(s, [&](const vec3& p) { return near(p.z, 1.0f); }))
    s.covers |= kCoversTop;
  if (fills(s, [&](const vec3& p) { return near(p.z, 0.0f); }))
    s.covers |= kCoversBottom;
}

/// The order of @p parts from far to near looking @p heading, in a cell of
/// proportions @p cell: by the depth of their middles, else as listed.
std::vector<uint8_t> order_of(const part_list& parts, view_heading heading, vec2 cell) {
  view_2d turned;
  turned.heading = heading;
  std::vector<std::pair<float, uint8_t>> depths;
  for (const face_list& part : parts) {
    outline corners;
    for (const block_face& f : part)
      for (const vec3& p : f.p)
        if (std::none_of(corners.begin(), corners.end(), [&](vec2 c) { return (c - p.xy()).length() < kEps; }))
          corners.push_back(p.xy());
    vec2 sum;
    for (const vec2 c : corners)
      sum = sum + c;
    const vec2 middle = sum / static_cast<float>(corners.size());
    depths.emplace_back(
        turned.turn_vector({middle.x * cell.x, middle.y * cell.y}).y, static_cast<uint8_t>(depths.size()));
  }
  std::stable_sort(
      depths.begin(), depths.end(), [](const auto& a, const auto& b) { return a.first < b.first - 1e-3f; });
  std::vector<uint8_t> out;
  for (const auto& [depth, part] : depths)
    out.push_back(part);
  return out;
}

block_shape finished(const block_shape_info& info, form made, int turns, bool flip) {
  block_shape s;
  s.name = info.name;
  s.id = info.id;
  s.radius = made.radius;
  for (vec2 p : made.foot)
    s.foot.push_back(turn_right(p, turns));
  for (const face_list& part : made.parts) {
    face_list& out = s.parts.emplace_back();
    for (const block_face& f : part)
      out.push_back(turned(flip ? flipped(f) : f, turns));
    if (s.radius > 0.0f) // a round top has no uphill: its tile keeps to the map
      for (block_face& f : out)
        if (f.side == tile_face::floor)
          for (size_t i = 0; i < 4; ++i)
            f.uv[i] = planar_block_uv(tile_face::floor, f.p[i]);
  }
  // Two parts can be equally deep in a square cell only: then its longer side
  // decides, whatever the exact proportions.
  if (s.parts.size() > 1)
    for (const vec2 cell : {vec2{1, 1}, {2, 1}, {1, 2}})
      for (int h = 0; h < 8; ++h)
        s.part_orders.push_back(order_of(s.parts, static_cast<view_heading>(h), cell));
  measure(s);
  s.walkable = s.walkable && (made.walkable || flip);
  s.flipped = flip;
  s.flat = std::string_view{info.group} == "Flat";
  s.faces_view = s.flat && s.radius > 0.0f;
  if (s.faces_view)
    s.shows = 15; // the side toward the viewer, or the one that has a tile
  return s;
}

constexpr size_t kVariants = 8; ///< Four turns, upright and flipped.

const std::vector<block_shape>& variants() {
  static const std::vector<block_shape> all = [] {
    std::vector<block_shape> out;
    for (const entry& e : entries())
      for (size_t v = 0; v < kVariants; ++v)
        out.push_back(finished(e.info, e.make(), static_cast<int>(v % 4), v >= 4));
    return out;
  }();
  return all;
}

std::optional<size_t> entry_index(uint16_t id) {
  const size_t index = static_cast<size_t>(id) - kFirstBlockShape;
  return id >= kFirstBlockShape && index < entries().size() ? std::optional{index} : std::nullopt;
}

/// One panel built on the south side: x runs from the west end to the east.
form thin_panel(bool before, bool after) {
  const float a = before ? kThin : 0.0f, b = after ? 1.0f - kThin : 1.0f, y = 1.0f - kThin;
  const outline foot{{a, y}, {b, y}, {1, 1}, {0, 1}};
  face_list faces{make_face(tile_face::south, {vec3{0, 1, 1}, {1, 1, 1}, {1, 1, 0}, {0, 1, 0}}),
      make_face(std::nullopt, {vec3{b, y, 1}, {a, y, 1}, {a, y, 0}, {b, y, 0}})};
  add_fan(faces, std::nullopt, at_height(foot, 1.0f));
  if (!before)
    faces.push_back(make_face(std::nullopt, {vec3{0, y, 1}, {0, 1, 1}, {0, 1, 0}, {0, y, 0}}));
  if (!after)
    faces.push_back(make_face(std::nullopt, {vec3{1, 1, 1}, {1, y, 1}, {1, y, 0}, {1, 1, 0}}));
  add_bottom(faces, foot);
  return {{std::move(faces)}, foot};
}

} // namespace

// ── block_shape ──────────────────────────────────────────────────────────────

std::optional<float> block_shape::height_at(vec2 at) const {
  std::optional<float> out;
  for (const auto& part : parts)
    for (const block_face& f : part) {
      if (f.normal.z <= 1e-4f)
        continue;
      for (const auto& [i, k] : {std::pair{1, 2}, std::pair{2, 3}}) {
        const vec2 a = f.p[0].xy(), b = f.p[static_cast<size_t>(i)].xy(), c = f.p[static_cast<size_t>(k)].xy();
        const float area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
        if (std::abs(area) < 1e-7f)
          continue;
        const float u = ((at.x - a.x) * (c.y - a.y) - (c.x - a.x) * (at.y - a.y)) / area;
        const float v = ((b.x - a.x) * (at.y - a.y) - (at.x - a.x) * (b.y - a.y)) / area;
        if (u < -1e-4f || v < -1e-4f || u + v > 1.0f + 1e-4f)
          continue;
        const float z = f.p[0].z + u * (f.p[static_cast<size_t>(i)].z - f.p[0].z) +
            v * (f.p[static_cast<size_t>(k)].z - f.p[0].z);
        out = std::max(out.value_or(z), z);
      }
    }
  return out;
}

bool block_shape::contains(vec2 at, float grow) const {
  if (radius > 0.0f)
    return (at - vec2{0.5f, 0.5f}).length() <= radius + grow;
  for (size_t i = 0; i < foot.size(); ++i) {
    const vec2 a = foot[i], d = foot[(i + 1) % foot.size()] - a, to = at - a;
    // Clockwise from above with y down: inside is on the right.
    if (d.x * to.y - d.y * to.x < -grow * d.length())
      return false;
  }
  return true;
}

std::vector<vec2> block_shape::silhouette(bool from_east) const {
  std::vector<vec2> pts;
  if (faces_view)
    return {{0, 0}, {1, 0}, {1, 1}, {0, 1}}; // from either side
  if (flat) // edge on it keeps the thickness of its strip
    for (const vec2 p : foot)
      for (const float z : {bottom, top})
        pts.push_back({from_east ? 1.0f - p.y : p.x, z});
  for (const auto& part : parts)
    for (const block_face& f : part)
      for (const vec3& p : f.p)
        pts.push_back({from_east ? 1.0f - p.y : p.x, p.z});
  std::sort(pts.begin(), pts.end(), [](vec2 a, vec2 b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
  // Convex hull: along the bottom, then back along the top.
  std::vector<vec2> hull;
  const auto turn = [](vec2 o, vec2 a, vec2 b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
  for (int pass = 0; pass < 2; ++pass) {
    const size_t start = hull.size();
    for (const vec2 p : pts) {
      while (hull.size() >= start + 2 && turn(hull[hull.size() - 2], hull.back(), p) <= kEps)
        hull.pop_back();
      hull.push_back(p);
    }
    hull.pop_back();
    std::reverse(pts.begin(), pts.end());
  }
  // Physics takes at most 8 corners: drop the ones that matter least.
  while (hull.size() > 8) {
    size_t least = 0;
    float smallest = 1e9f;
    for (size_t i = 0; i < hull.size(); ++i) {
      const float area = turn(hull[(i + hull.size() - 1) % hull.size()], hull[i], hull[(i + 1) % hull.size()]);
      if (area < smallest) {
        smallest = area;
        least = i;
      }
    }
    hull.erase(hull.begin() + static_cast<std::ptrdiff_t>(least));
  }
  return hull;
}

// ── Free functions ───────────────────────────────────────────────────────────

int32_t pack_block(const block_ref& block) {
  return static_cast<int32_t>(block.shape & 0x3FFu) | (block.turns & 3) << 10 | (block.flipped ? 1 << 12 : 0) |
      static_cast<int32_t>(block.collision) << 13 | (block.color & 63) << 15;
}

block_ref unpack_block(int32_t id) {
  return {static_cast<uint16_t>(id & 0x3FF), static_cast<uint8_t>(id >> 10 & 3), (id >> 12 & 1) != 0,
      static_cast<block_collision>(id >> 13 & 3), static_cast<uint8_t>(id >> 15 & 63)};
}

const char* block_collision_name(block_collision mode) {
  constexpr const char* kNames[] = {"standard", "solid", "from_tiles", "none"};
  return kNames[static_cast<size_t>(mode) & 3];
}

std::optional<block_collision> parse_block_collision(std::string_view name) {
  for (int i = 0; i < 4; ++i)
    if (const auto mode = static_cast<block_collision>(i); name == block_collision_name(mode))
      return mode;
  return std::nullopt;
}

vec2 planar_block_uv(tile_face side, vec3 p) {
  switch (side) {
  case tile_face::south:
    return {p.x, 1.0f - p.z};
  case tile_face::north:
    return {1.0f - p.x, 1.0f - p.z};
  case tile_face::west:
    return {p.y, 1.0f - p.z};
  case tile_face::east:
    return {1.0f - p.y, 1.0f - p.z};
  default:
    return {p.x, p.y};
  }
}

const std::vector<block_shape_info>& block_shape_catalogue() {
  static const std::vector<block_shape_info> all = [] {
    std::vector<block_shape_info> out;
    for (const entry& e : entries())
      out.push_back(e.info);
    return out;
  }();
  return all;
}

const block_shape* find_block_shape(uint16_t id) {
  const auto index = entry_index(id);
  return index ? &variants()[*index * kVariants] : nullptr;
}

std::optional<uint16_t> parse_block_shape(std::string_view name) {
  if (name == "thin_wall")
    return uint16_t{0};
  for (const block_shape_info& info : block_shape_catalogue())
    if (name == info.name)
      return info.id;
  return std::nullopt;
}

const char* block_shape_name(uint16_t id) {
  if (id < kFirstBlockShape)
    return "thin_wall";
  return entries()[entry_index(id).value_or(0)].info.name;
}

const std::vector<uint8_t>& block_shape::parts_order(view_heading heading, vec2 cell) const {
  const float slack = 1e-3f * std::max(cell.x, cell.y);
  const size_t proportions = cell.x > cell.y + slack ? 1 : cell.y > cell.x + slack ? 2 : 0;
  return part_orders[proportions * 8 + static_cast<size_t>(heading)];
}

const block_shape& shape_of(const block_ref& block) {
  const size_t index = entry_index(block.shape).value_or(0);
  return variants()[index * kVariants + (block.flipped ? 4 : 0) + (block.turns & 3)];
}

const block_shape& shape_seen(const block_shape& shape, view_heading heading) {
  if (!shape.faces_view)
    return shape;
  // By heading, then upside down.
  static const std::vector<block_shape> all = [] {
    std::vector<block_shape> out;
    for (const bool flip : {false, true})
      for (int h = 0; h < 8; ++h) {
        view_2d view;
        view.heading = static_cast<view_heading>(h);
        const vec2 right = view.unturn_vector({1.0f, 0.0f}), near = view.unturn_vector({0.0f, 1.0f});
        const auto stand = [&](vec2 p) { return vec2{0.5f, 0.5f} + right * (p.x - 0.5f) + near * (p.y - 0.5f); };
        constexpr tile_face kFront[] = {tile_face::south, tile_face::west, tile_face::north, tile_face::east};
        block_shape s = shape_of({*parse_block_shape("card"), 0, flip});
        block_face& f = s.parts[0][0];
        for (vec3& p : f.p) {
          const vec2 q = stand(p.xy());
          p = {q.x, q.y, p.z};
        }
        f.normal = newell(f.p);
        f.side = kFront[h % 4];
        judge(f);
        s.radius = 0.0f;
        s.foot.clear();
        for (const vec2 p : middle_strip())
          s.foot.push_back(stand(p));
        out.push_back(std::move(s));
      }
    return out;
  }();
  return all[static_cast<size_t>(heading) % 8 + (shape.flipped ? 8 : 0)];
}

const block_shape& thin_wall_panel(uint8_t sides, tile_face side) {
  // Its form depends on which neighbours around the cell it meets.
  static const std::vector<block_shape> all = [] {
    std::vector<block_shape> out;
    for (int turn = 0; turn < 4; ++turn)
      for (int ends = 0; ends < 4; ++ends)
        out.push_back(finished({0, "thin_wall", "Thin wall", "Basic"}, thin_panel(ends & 1, ends & 2), turn, false));
    return out;
  }();
  const int turn = std::clamp(static_cast<int>(side) - 1, 0, 3);
  const bool before = sides >> ((turn + 1) % 4) & 1, after = sides >> ((turn + 3) % 4) & 1;
  return all[static_cast<size_t>(turn * 4 + (before ? 1 : 0) + (after ? 2 : 0))];
}

const block_shape& building_shape(int32_t w, int32_t d, int32_t h) {
  using box = std::array<int32_t, 3>;
  static bison::synchronized<std::map<box, std::unique_ptr<const block_shape>>> known;
  auto shapes = known.wlock();
  std::unique_ptr<const block_shape>& kept = (*shapes)[{w, d, h}];
  if (!kept) {
    auto s = std::make_unique<block_shape>(finished({kBuildingShape, "building", "Building", ""}, box_form(w, d, h), 0, false));
    for (block_face& f : s->parts[0]) {
      f.side.reset();
      f.on = 0;
    }
    s->covers = s->shows = 0;
    s->cells = {w, d};
    s->walkable = false;
    kept = std::move(s);
  }
  return *kept;
}

uint16_t ramp_shape_id() {
  static const uint16_t id = *parse_block_shape("ramp");
  return id;
}

tile_face ramp_face_of(uint8_t turns) {
  return static_cast<tile_face>(static_cast<int>(tile_face::ramp_south) + (2 + turns) % 4);
}

uint8_t ramp_turns_of(tile_face ramp) {
  return static_cast<uint8_t>((static_cast<int>(ramp) - static_cast<int>(tile_face::ramp_south) + 2) % 4);
}

std::vector<block_face> ramp_faces(uint8_t turns, float low, float high) {
  face_list faces = wedge_faces(low, high);
  add_bottom(faces, square());
  for (block_face& f : faces) {
    f = turned(f, turns & 3);
    judge(f);
  }
  return faces;
}

// ── Reference tiles ──────────────────────────────────────────────────────────

std::vector<std::array<vec2, 2>> block_guide_lines(const block_ref& block, tile_face side) {
  struct edge {
    vec2 a, b;
    size_t face;
    vec3 normal;
    float plane;
  };
  std::vector<edge> edges;
  const auto add = [&](const block_shape& shape) {
    size_t count = edges.empty() ? 0 : edges.back().face + 1;
    for (const auto& part : shape.parts)
      for (const block_face& f : part) {
        // A Card shows whichever side faces the viewer, whole.
        if (f.side != side && !(shape.faces_view && side != tile_face::floor))
          continue;
        for (size_t i = 0; i < 4; ++i)
          if ((f.uv[(i + 1) % 4] - f.uv[i]).length() > 1e-4f)
            edges.push_back({f.uv[i], f.uv[(i + 1) % 4], count, f.normal, f.normal.dot(f.p[0])});
        ++count;
      }
  };
  if (block.thin()) {
    const uint8_t sides = block.shape ? static_cast<uint8_t>(block.shape) : uint8_t{15};
    if (sides & block_side_bit(side))
      add(thin_wall_panel(sides, side));
  } else {
    add(shape_of(block));
  }

  std::vector<std::array<vec2, 2>> out;
  for (size_t i = 0; i < edges.size(); ++i) {
    const edge& e = edges[i];
    const vec2 d = e.b - e.a;
    const float length = d.length();
    const vec2 u = d / length;
    // What is left of it: spans that another face of its surface shares are
    // no edge, and one that another surface shares is drawn once.
    std::vector<vec2> spans{{0.0f, length}};
    for (size_t k = 0; k < edges.size(); ++k) {
      const edge& o = edges[k];
      const bool same_surface = (o.normal - e.normal).length() < 1e-3f && std::abs(o.plane - e.plane) < 1e-3f;
      if (o.face == e.face || (!same_surface && k > i))
        continue;
      const vec2 p = o.a - e.a, q = o.b - e.a;
      if (std::abs(p.x * u.y - p.y * u.x) > 1e-3f || std::abs(q.x * u.y - q.y * u.x) > 1e-3f)
        continue;
      const float from = std::min(p.dot(u), q.dot(u)), to = std::max(p.dot(u), q.dot(u));
      std::vector<vec2> kept;
      for (const vec2 s : spans) {
        if (std::min(s.y, from) - s.x > 1e-3f)
          kept.push_back({s.x, std::min(s.y, from)});
        if (s.y - std::max(s.x, to) > 1e-3f)
          kept.push_back({std::max(s.x, to), s.y});
      }
      spans = std::move(kept);
    }
    for (const vec2 s : spans)
      out.push_back({e.a + u * s.x, e.a + u * s.y});
  }
  return out;
}

std::vector<uint8_t> block_guide_pixels(const block_ref& block, tile_face side, int32_t size) {
  std::vector<uint8_t> px(static_cast<size_t>(std::max(size, 0)) * static_cast<size_t>(std::max(size, 0)) * 4, 0);
  if (size <= 0)
    return px;
  const float half = std::max(1.0f, static_cast<float>(size / 128)) * 0.5f;
  const float limit = static_cast<float>(size);
  for (const auto& line : block_guide_lines(block, side)) {
    // Kept inside the tile, so that its border shows whole.
    const auto inside = [&](vec2 p) {
      return vec2{std::clamp(p.x * limit, half, limit - half), std::clamp(p.y * limit, half, limit - half)};
    };
    const vec2 a = inside(line[0]), b = inside(line[1]), d = b - a;
    const float steps = std::max(std::ceil(std::max(std::abs(d.x), std::abs(d.y))), 1.0f);
    const auto plot = [&](float x, float y) {
      const auto cx = static_cast<int32_t>(std::floor(x)), cy = static_cast<int32_t>(std::floor(y));
      if (cx < 0 || cy < 0 || cx >= size || cy >= size)
        return;
      const size_t at = (static_cast<size_t>(cy) * static_cast<size_t>(size) + static_cast<size_t>(cx)) * 4;
      px[at] = 214;
      px[at + 1] = 20;
      px[at + 2] = 90;
      px[at + 3] = 255;
    };
    for (float i = 0.0f; i <= steps; i += 1.0f) {
      const vec2 p = a + d * (i / steps);
      for (float oy = -half + 0.5f; oy <= half; oy += 1.0f)
        for (float ox = -half + 0.5f; ox <= half; ox += 1.0f)
          plot(p.x + ox - 1e-3f, p.y + oy - 1e-3f);
    }
  }
  return px;
}

// ── Color ────────────────────────────────────────────────────────────────────

const std::vector<color3>& default_block_colors() {
  static const std::vector<color3> all = [] {
    std::vector<color3> out;
    for (const uint32_t rgb : {0xE6E6EA, 0xB2B2BA, 0x7C7F8C, 0x4A4D5C, 0x7EB25C, 0x4C8046, 0xC4A266, 0xE4CF94,
             0xC49258, 0x86603E, 0xCE5C4A, 0xE09048, 0xECC850, 0x589CCE, 0x3E62A6, 0x9268B4})
      out.push_back({static_cast<float>(rgb >> 16 & 255) / 255.0f, static_cast<float>(rgb >> 8 & 255) / 255.0f,
          static_cast<float>(rgb & 255) / 255.0f});
    return out;
  }();
  return all;
}

float block_form_shade(vec3 normal) {
  return 0.42f + 0.62f * std::max(0.0f, normal.dot({-0.42f, 0.30f, 0.857f}));
}

} // namespace bdg::genie
