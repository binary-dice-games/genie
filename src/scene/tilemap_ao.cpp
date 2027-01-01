// MIT License © 2026 Binary Dice Games
/// @file tilemap_ao.cpp
/// @brief Tilemap ambient occlusion (spec/60_tilemap_ambient_occlusion/DESIGN.md).
#include "src/scene/tilemap_ao.hpp"

#include "src/assets/tileset_asset.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace bdg::genie {

namespace {

/// @brief A step to a neighbouring cell or level (+y is south).
struct step {
  int32_t x = 0, y = 0, level = 0;
  friend step operator+(step a, step b) { return {a.x + b.x, a.y + b.y, a.level + b.level}; }
};

constexpr step kNorth{0, -1, 0}, kEast{1, 0, 0}, kSouth{0, 1, 0}, kWest{-1, 0, 0}, kAbove{0, 0, 1}, kBelow{0, 0, -1};

/// @brief The cell a face looks into and its frame's directions, clockwise
///        from the image's top.
struct face_frame {
  step front;
  std::array<step, 4> around; ///< Up, right, down, left.
};

face_frame frame_of(tile_face face) {
  switch (face) {
  case tile_face::south:
    return {kSouth, {kAbove, kEast, kBelow, kWest}};
  case tile_face::west:
    return {kWest, {kAbove, kSouth, kBelow, kNorth}};
  case tile_face::north:
    return {kNorth, {kAbove, kWest, kBelow, kEast}};
  case tile_face::east:
    return {kEast, {kAbove, kNorth, kBelow, kSouth}};
  case tile_face::ramp_east:
    return {{}, {kEast, kSouth, kWest, kNorth}};
  case tile_face::ramp_south:
    return {{}, {kSouth, kWest, kNorth, kEast}};
  case tile_face::ramp_west:
    return {{}, {kWest, kNorth, kEast, kSouth}};
  default: // floor, ramp_north
    return {{}, {kNorth, kEast, kSouth, kWest}};
  }
}

/// @brief Answers DESIGN 3.1's `bounded()` for one map, remembering the chunks
///        and tile properties it looked up: use it within one pass.
class crease_finder {
 public:
  crease_finder(const tilemap_component& map, const tileset_asset* tileset)
      : map_(map), tileset_(tileset), blocks_(!map.block_levels().empty()) {}

  ao_mask mask(tile_coord cell, face_ref at) {
    const int32_t id = tile(cell, at);
    if (id ? at.face == tile_face::floor && traits_of(id).raised : !on_block(cell, at) && !shows_color(cell, at))
      return 0;
    const bool ground = at.face == tile_face::floor;
    const face_frame frame = frame_of(at.face);
    const step front = step{cell.x, cell.y, at.level} + frame.front;
    const auto& around = frame.around;
    std::array<bool, 4> edge{};
    ao_mask out = 0;
    for (size_t i = 0; i < 4; ++i) {
      // Only the sides of a ramp stay in line with its neighbours.
      if (is_ramp(at.face) && i % 2 == 0)
        continue;
      edge[i] = bounded(front, around[i], ground) && !(ground && blocks_ && fills_side(front, around[i]));
      if (edge[i])
        out |= static_cast<ao_mask>(kAoUp << i);
    }
    if (is_ramp(at.face))
      return out;
    for (size_t i = 0; i < 4; ++i) {
      const size_t j = (i + 1) % 4;
      if (!edge[i] && !edge[j] &&
          (bounded(front + around[i], around[j], ground) || bounded(front + around[j], around[i], ground)) &&
          !(ground && blocks_ &&
            (ring_ends_at(front + around[i], around[i], around[j]) ||
             ring_ends_at(front + around[j], around[j], around[i]))))
        out |= static_cast<ao_mask>(kAoUpRight << i);
    }
    return out;
  }

  /// `tile_ao_rings()`.
  void rings(tile_coord cell, int32_t level, float radius, std::vector<ao_band>& out) {
    if (!blocks_ || radius <= 0.0f)
      return;
    const face_ref at{tile_face::floor, level};
    const int32_t id = tile(cell, at);
    if ((id ? traits_of(id).raised : !on_block(cell, at)) || stands(cell, level) == standing::full)
      return;
    for (int32_t dy = -1; dy <= 1; ++dy)
      for (int32_t dx = -1; dx <= 1; ++dx)
        if (const tile_coord from{cell.x + dx, cell.y + dy}; stands(from, level) == standing::part)
          ring_of(from, level, radius, {static_cast<float>(dx), static_cast<float>(dy)}, out);
  }

 private:
  struct traits {
    bool raised = false;
    bool occludes = true;
  };

  const traits& traits_of(int32_t id) {
    auto [it, inserted] = traits_.try_emplace(id);
    if (inserted && tileset_)
      it->second = {tileset_->ambient_raised(id), tileset_->ambient_occluder(id) != tile_ambient_occluder::None};
    return it->second;
  }

  int32_t tile(tile_coord cell, face_ref at) { return id_at(cell, at) & kTileIdMask; }

  int32_t id_at(tile_coord cell, face_ref at) {
    const tile_coord chunk = tile_grid::chunk_of(cell);
    const std::array<int32_t, 4> key{chunk.x, chunk.y, static_cast<int32_t>(at.face), at.level};
    slot& s = slots_[(static_cast<uint32_t>(chunk.x) * 3u + static_cast<uint32_t>(chunk.y) * 5u +
                         static_cast<uint32_t>(at.face) + static_cast<uint32_t>(at.level) * 11u) %
        slots_.size()];
    if (!s.used || s.key != key)
      s = {true, key, map_.chunk_tiles(chunk, at)};
    if (!s.ids)
      return 0;
    const int32_t x = cell.x - chunk.x * kTileChunkSize, y = cell.y - chunk.y * kTileChunkSize;
    return s.ids[y * kTileChunkSize + x];
  }

  /// Whether a colored block fills side @p side (`block_shape::covers`) of its
  /// cell; a painted side counts by its tile.
  bool block_covers(tile_coord cell, int32_t level, uint8_t side) {
    const int32_t id = blocks_ ? id_at(cell, {tile_face::block, level}) : 0;
    if (!id)
      return false;
    const block_ref b = unpack_block(id);
    if (!b.color)
      return false;
    return b.thin() ? side < kCoversTop && (map_.thin_wall_sides(cell, level) & side)
                    : b.shape != ramp_shape_id() && (shape_of(b).covers & side);
  }

  /// Whether face @p at with no tile shows the color of a block.
  bool on_block(tile_coord cell, face_ref at) {
    if (!blocks_ || is_ramp(at.face))
      return false;
    return at.face == tile_face::floor ? block_covers(cell, at.level - 1, kCoversTop)
                                       : block_covers(cell, at.level, block_side_bit(at.face));
  }

  /// Whether a side @p at without a tile shows the color of a block that does
  /// not fill that side.
  bool shows_color(tile_coord cell, face_ref at) {
    const block_shape* shape = at.face == tile_face::floor ? nullptr : shape_at(cell, at.level);
    return shape && (shape->shows & block_side_bit(at.face)) &&
        unpack_block(id_at(cell, {tile_face::block, at.level})).color;
  }

  /// The shape in @p cell; null for none, thin walls and ramps.
  const block_shape* shape_at(tile_coord cell, int32_t level) {
    const int32_t id = blocks_ ? id_at(cell, {tile_face::block, level}) : 0;
    if (!id)
      return nullptr;
    const block_ref b = unpack_block(id);
    return b.thin() || b.shape == ramp_shape_id() ? nullptr : &shape_of(b);
  }

  /// How the block of a cell meets the floor of its level.
  enum class standing {
    none, ///< No block, or one the grid rule handles: a thin wall, one upside down.
    part, ///< A shape with an outline of its own: `ring_of()`.
    full, ///< It fills the cell's sides.
  };
  standing stands(tile_coord cell, int32_t level) {
    const block_shape* shape = shape_at(cell, level);
    if (!shape || shape->flat || shape->flipped || shape->bottom > 1e-3f)
      return standing::none;
    constexpr uint8_t kSides = kCoversTop - 1;
    return (shape->covers & kSides) == kSides ? standing::full : standing::part;
  }

  /// Whether a shape that is not seen, or whose tiles darken nothing, stands in @p cell.
  bool ignored(tile_coord cell, int32_t level) {
    const bool color = unpack_block(id_at(cell, {tile_face::block, level})).color;
    const uint8_t shows = shape_at(cell, level)->shows;
    const auto darkens = [&](uint8_t bit, face_ref at) {
      if (!(shows & bit))
        return false;
      const int32_t id = tile(cell, at);
      return id ? traits_of(id).occludes : color;
    };
    for (const tile_face side : {tile_face::south, tile_face::west, tile_face::north, tile_face::east})
      if (darkens(block_side_bit(side), {side, level}))
        return false;
    return !darkens(kCoversTop, {tile_face::floor, level + 1});
  }

  /// Whether the block in @p cell stands on its cell's point @p at.
  bool reaches(tile_coord cell, int32_t level, vec2 at) {
    const standing how = stands(cell, level);
    return how == standing::full || (how == standing::part && shape_at(cell, level)->contains(at, 0.01f));
  }

  /// Whether the ring around the shape in cell @p in, which lies toward
  /// @p toward from a floor cell, ends on that cell's side @p beside: what goes
  /// on there has no corner of its own.
  bool ring_ends_at(step in, step toward, step beside) {
    if (stands({in.x, in.y}, in.level) != standing::part)
      return false;
    const step corner = toward + beside;
    const vec2 end{
        (corner.x > 0 ? 1.0f : 0.0f) - static_cast<float>(toward.x),
        (corner.y > 0 ? 1.0f : 0.0f) - static_cast<float>(toward.y)};
    const std::vector<vec2>& foot = shape_at({in.x, in.y}, in.level)->foot;
    for (size_t i = 0; i < foot.size(); ++i) {
      const vec2 a = foot[i], b = foot[(i + 1) % foot.size()], normal = outward(a, b);
      if (((a - end).length() < 1e-3f || (b - end).length() < 1e-3f) &&
          -normal.x * static_cast<float>(toward.x) - normal.y * static_cast<float>(toward.y) > kMeets)
        return true;
    }
    return false;
  }

  /// Whether the shape in cell @p in stands along that whole side of its cell:
  /// no floor is left there for the neighbour to darken.
  bool fills_side(step in, step side) {
    if (stands({in.x, in.y}, in.level) != standing::part)
      return false;
    const block_shape* shape = shape_at({in.x, in.y}, in.level);
    const float x = side.x > 0 ? 1.0f : 0.0f, y = side.y > 0 ? 1.0f : 0.0f;
    return side.x ? shape->contains({x, 0.0f}, 0.01f) && shape->contains({x, 1.0f}, 0.01f)
                  : shape->contains({0.0f, y}, 0.01f) && shape->contains({1.0f, y}, 0.01f);
  }

  /// How far an outline must lean along a side for its ring to end on it.
  static constexpr float kMeets = 0.3f;

  /// The outward normal of an outline's edge, which runs clockwise with y down.
  static vec2 outward(vec2 a, vec2 b) {
    const vec2 d = b - a;
    return vec2{d.y, -d.x} * (1.0f / std::max(d.length(), 1e-6f));
  }

  /// Whether the cell's point @p at is on its side toward @p side.
  static bool on_side(vec2 at, step side) {
    constexpr float kOn = 1e-3f;
    return side.x > 0 ? at.x > 1.0f - kOn : side.x < 0 ? at.x < kOn : side.y > 0 ? at.y > 1.0f - kOn : at.y < kOn;
  }

  /// The ring around the outline of the block of @p from, on the floor of a
  /// cell that lies at minus @p offset from it.
  void ring_of(tile_coord from, int32_t level, float radius, vec2 offset, std::vector<ao_band>& out) {
    if (ignored(from, level))
      return;
    const block_shape& shape = *shape_at(from, level);
    const std::vector<vec2>& foot = shape.foot;
    const size_t n = foot.size();
    if (n < 3)
      return;
    vec2 middle{0.0f, 0.0f};
    for (const vec2 p : foot)
      middle = middle + p * (1.0f / static_cast<float>(n));
    // A low shape darkens less, and the foot of a slope hardly at all.
    const auto weight = [&](vec2 p) {
      return std::clamp(shape.height_at(p + (middle - p) * 0.1f).value_or(shape.top) / radius, 0.0f, 1.0f);
    };
    const auto normal_of = [&](size_t i) { return outward(foot[i], foot[(i + 1) % n]); };
    /// Where the neighbour on a side goes on with the outline.
    const auto goes_on = [&](vec2 p, step side) {
      return on_side(p, side) &&
          reaches(
                 {from.x + side.x, from.y + side.y},
                 level,
                 {p.x - static_cast<float>(side.x), p.y - static_cast<float>(side.y)});
    };
    constexpr std::array<step, 4> kSides{kNorth, kEast, kSouth, kWest};
    /// The ring's outer end at corner @p p of an edge with normal @p own, next
    /// to one with normal @p other. Mitred, as at the corner of a full block.
    bool round = false;
    const auto outer = [&](vec2 p, vec2 own, vec2 other) {
      round = false;
      bool joined = false;
      for (const step& side : kSides)
        if (goes_on(p, side)) {
          joined = true;
          const vec2 along = side.x ? vec2{0.0f, own.y < 0.0f ? -1.0f : 1.0f} : vec2{own.x < 0.0f ? -1.0f : 1.0f, 0.0f};
          if (const float lean = along.x * own.x + along.y * own.y; lean > kMeets)
            return p + along * radius; // as wide as the neighbour's, whatever its angle
        }
      if (joined) // the outline turns away from the side it meets there
        return p + own * radius;
      const float turn = own.x * other.x + own.y * other.y;
      round = turn < -0.01f; // a mitre would be long
      return round ? p + own * radius : p + (own + other) * (radius / (1.0f + turn));
    };
    for (size_t i = 0; i < n; ++i) {
      const vec2 a = foot[i], b = foot[(i + 1) % n];
      if (std::any_of(kSides.begin(), kSides.end(), [&](const step& s) { return goes_on(a, s) && goes_on(b, s); }))
        continue; // a shared side
      const vec2 before = normal_of((i + n - 1) % n), own = normal_of(i), after = normal_of((i + 1) % n);
      const vec2 far_a = outer(a, own, before);
      if (round) {
        const vec2 half = before + own;
        const vec2 tip = a + half * (radius / std::max(half.length(), 1e-6f));
        const float w = weight(a);
        append_triangle({a, a + before * radius, tip}, {w, 0.0f, 0.0f}, offset, out);
        append_triangle({a, tip, far_a}, {w, 0.0f, 0.0f}, offset, out);
      }
      const vec2 far_b = outer(b, own, after);
      constexpr size_t kPieces = 4;
      std::array<float, kPieces + 1> w{};
      for (size_t k = 0; k <= kPieces; ++k)
        w[k] = weight(a + (b - a) * (static_cast<float>(k) / kPieces));
      const auto [low, high] = std::minmax_element(w.begin(), w.end());
      const size_t step_by = *high - *low < 1e-3f ? kPieces : 1;
      for (size_t k = 0; k < kPieces; k += step_by) {
        const float from_t = static_cast<float>(k) / kPieces, to_t = static_cast<float>(k + step_by) / kPieces;
        if (w[k] < 0.02f && w[k + step_by] < 0.02f)
          continue;
        append_strip(
            {a + (b - a) * from_t,
             a + (b - a) * to_t,
             far_a + (far_b - far_a) * to_t,
             far_a + (far_b - far_a) * from_t},
            {w[k], w[k + step_by], 0.0f, 0.0f},
            offset,
            out);
      }
    }
  }

  /// A quad of a ring, moved by @p offset: what lies in the unit square.
  static void
  append_strip(std::array<vec2, 4> p, const std::array<float, 4>& w, vec2 offset, std::vector<ao_band>& out) {
    if (std::all_of(p.begin(), p.end(), [&](vec2 c) {
          const vec2 q = c + offset;
          return q.x >= 0.0f && q.y >= 0.0f && q.x <= 1.0f && q.y <= 1.0f;
        })) {
      for (vec2& c : p)
        c = c + offset;
      out.push_back({p, w});
      return;
    }
    append_triangle({p[0], p[1], p[2]}, {w[0], w[1], w[2]}, offset, out);
    append_triangle({p[0], p[2], p[3]}, {w[0], w[2], w[3]}, offset, out);
  }

  /// Clipped triangles: both cells at a border cut the same one, so they agree there.
  static void
  append_triangle(const std::array<vec2, 3>& p, const std::array<float, 3>& w, vec2 offset, std::vector<ao_band>& out) {
    struct point {
      vec2 at;
      float w;
    };
    std::array<point, 8> shape{}, next{};
    size_t count = 3;
    for (size_t i = 0; i < 3; ++i)
      shape[i] = {p[i] + offset, w[i]};
    for (int side = 0; side < 4 && count; ++side) {
      const auto inside = [&](const point& q) {
        return side == 0 ? q.at.x : side == 1 ? 1.0f - q.at.x : side == 2 ? q.at.y : 1.0f - q.at.y;
      };
      size_t kept = 0;
      for (size_t i = 0; i < count; ++i) {
        const point &a = shape[i], &b = shape[(i + 1) % count];
        const float da = inside(a), db = inside(b);
        if (da >= 0.0f)
          next[kept++] = a;
        if ((da > 0.0f && db < 0.0f) || (da < 0.0f && db > 0.0f)) {
          const float t = da / (da - db);
          next[kept++] = {a.at + (b.at - a.at) * t, a.w + (b.w - a.w) * t};
        }
      }
      shape = next;
      count = kept;
    }
    for (size_t i = 1; i + 1 < count; i += 2) {
      const point &a = shape[0], &b = shape[i], &c = shape[i + 1], &d = shape[std::min(i + 2, count - 1)];
      out.push_back({{a.at, b.at, c.at, d.at}, {a.w, b.w, c.w, d.w}});
    }
  }

  /// Whether the tile of @p at lies on a side its block does not fill: it is
  /// then somewhere on the shape, not at the cell's border.
  bool on_shape(tile_coord cell, face_ref at) {
    if (!blocks_ || is_ramp(at.face))
      return false;
    const bool top = at.face == tile_face::floor;
    const block_shape* shape = shape_at(cell, top ? at.level - 1 : at.level);
    return shape && !(shape->covers & (top ? kCoversTop : block_side_bit(at.face)));
  }

  bool occludes(tile_coord cell, face_ref at) {
    const int32_t id = tile(cell, at);
    return (id && traits_of(id).occludes && !on_shape(cell, at)) || on_block(cell, at);
  }

  /// @param ground  For a floor: shapes with a ring do not bound it.
  bool bounded(step from, step toward, bool ground) {
    const tile_coord cell{from.x, from.y};
    if (toward.level != 0)
      return occludes(cell, {tile_face::floor, toward.level > 0 ? from.level + 1 : from.level}) ||
          (toward.level > 0 && block_covers(cell, from.level + 1, kCoversBottom));
    const tile_coord next{cell.x + toward.x, cell.y + toward.y};
    // The side of the neighbour turned toward this cell.
    const tile_face face = toward.y < 0 ? tile_face::south
        : toward.y > 0                  ? tile_face::north
        : toward.x < 0                  ? tile_face::east
                                        : tile_face::west;
    if (occludes(next, {face, from.level}) && !(ground && stands(next, from.level) == standing::part))
      return true;
    const int32_t floor = tile(next, {tile_face::floor, from.level});
    return floor && traits_of(floor).raised;
  }

  struct slot {
    bool used = false;
    std::array<int32_t, 4> key{};
    const int32_t* ids = nullptr;
  };
  const tilemap_component& map_;
  const tileset_asset* tileset_; ///< Null: the map only has blocks.
  const bool blocks_;
  std::array<slot, 64> slots_{};
  std::unordered_map<int32_t, traits> traits_;
};

} // namespace

ao_mask tile_ao_mask(const tilemap_component& map, const tileset_asset& tileset, tile_coord cell, face_ref at) {
  return crease_finder(map, &tileset).mask(cell, at);
}

void tile_ao_rings(
    const tilemap_component& map,
    const tileset_asset* tileset,
    tile_coord cell,
    int32_t level,
    float radius,
    std::vector<ao_band>& out) {
  crease_finder(map, tileset).rings(cell, level, std::clamp(radius, 0.0f, 0.5f), out);
}

size_t ao_bands(ao_mask mask, float radius, float strength, std::array<ao_band, 8>& out) {
  const float r = std::clamp(radius, 0.0f, 0.5f);
  const float s = std::clamp(strength, 0.0f, 1.0f);
  if (!mask || r <= 0.0f || s <= 0.0f)
    return 0;
  const bool up = mask & kAoUp, right = mask & kAoRight, down = mask & kAoDown, left = mask & kAoLeft;
  size_t count = 0;
  // Starting at the corner, so the quad is split from the corner inward.
  auto corner = [&](bool a, bool b, ao_mask outer, float x, float y) {
    const bool inner = a && b;
    if (!inner && !(mask & outer))
      return;
    const float ix = x > 0.5f ? 1.0f - r : r, iy = y > 0.5f ? 1.0f - r : r;
    const float edge = inner ? s : 0.0f;
    out[count++] = {{{{x, y}, {ix, y}, {ix, iy}, {x, iy}}}, {inner ? 1.0f - (1.0f - s) * (1.0f - s) : s, edge, 0.0f, edge}};
  };
  corner(up, left, kAoUpLeft, 0.0f, 0.0f);
  corner(up, right, kAoUpRight, 1.0f, 0.0f);
  corner(down, right, kAoDownRight, 1.0f, 1.0f);
  corner(down, left, kAoDownLeft, 0.0f, 1.0f);

  // An edge band stops where an inner corner begins.
  auto edge = [&](bool on, bool before, bool after, auto place) {
    const float a = before ? r : 0.0f, b = after ? 1.0f - r : 1.0f;
    if (on && b - a > 1e-4f)
      out[count++] = {{place(a, 0.0f), place(b, 0.0f), place(b, r), place(a, r)}, {s, s, 0.0f, 0.0f}};
  };
  edge(up, left, right, [](float along, float in) { return vec2{along, in}; });
  edge(down, left, right, [](float along, float in) { return vec2{along, 1.0f - in}; });
  edge(left, up, down, [](float along, float in) { return vec2{in, along}; });
  edge(right, up, down, [](float along, float in) { return vec2{1.0f - in, along}; });
  return count;
}

// ── Cache ────────────────────────────────────────────────────────────────────

void tilemap_ao_cache::sync(const tilemap_component& map, const tileset_asset* tileset) {
  const int32_t tileset_revision = tileset ? tileset->revision() : 0;
  map.faces(); // indexes a replaced page, which moves the revision
  if (map_ == &map && tileset_ == tileset && map_revision_ == map.revision() && tileset_revision_ == tileset_revision &&
      radius_ == map.ao_radius())
    return;
  if (tileset_ != tileset || tileset_revision_ != tileset_revision || radius_ != map.ao_radius())
    chunks_.clear();
  map_ = &map;
  tileset_ = tileset;
  map_revision_ = map.revision();
  radius_ = map.ao_radius();
  tileset_revision_ = tileset_revision;
  ++generation_;
  last_ = nullptr;
  std::erase_if(chunks_, [&](const auto& entry) {
    const auto& [cx, cy, face, level] = entry.first;
    const auto at = static_cast<tile_face>(face);
    return !map.chunk_tiles({cx, cy}, {at, level}) &&
        !map.chunk_tiles({cx, cy}, {tile_face::block, at == tile_face::floor ? level - 1 : level});
  });
}

uint64_t tilemap_ao_cache::chunk_stamp(tile_coord chunk) const {
  uint64_t h = 1;
  for (const face_ref& at : map_->filled())
    for (int32_t dy = -1; dy <= 1; ++dy)
      for (int32_t dx = -1; dx <= 1; ++dx) {
        // Absent chunks do not count, so a new face or level elsewhere in the
        // map changes nothing here. Revisions are unique in the map.
        if (const uint64_t revision = map_->chunk_revision({chunk.x + dx, chunk.y + dy}, at))
          h ^= revision + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
      }
  return h;
}

tilemap_ao_cache::chunk_entry& tilemap_ao_cache::entry_of(tile_coord cell, face_ref at, int32_t& index) {
  const tile_coord chunk = tile_grid::chunk_of(cell);
  const std::array<int32_t, 4> key{chunk.x, chunk.y, static_cast<int32_t>(at.face), at.level};
  if (!last_ || last_key_ != key) {
    last_ = &chunks_[key];
    last_key_ = key;
  }
  chunk_entry& entry = *last_;
  const tile_coord first{chunk.x * kTileChunkSize, chunk.y * kTileChunkSize};
  index = (cell.y - first.y) * kTileChunkSize + cell.x - first.x;
  if (entry.generation != generation_) {
    entry.generation = generation_;
    if (const uint64_t stamp = chunk_stamp(chunk); stamp != entry.stamp) {
      entry.stamp = stamp;
      entry.rings.clear();
      ++rebuilt_;
      crease_finder finder(*map_, tileset_);
      std::vector<ao_band> bands;
      for (int32_t i = 0; i < kTileChunkCells; ++i) {
        const tile_coord c{first.x + i % kTileChunkSize, first.y + i / kTileChunkSize};
        entry.masks[static_cast<size_t>(i)] = finder.mask(c, at);
        if (at.face != tile_face::floor)
          continue;
        bands.clear();
        finder.rings(c, at.level, radius_, bands);
        if (!bands.empty())
          entry.rings.emplace(i, bands);
      }
    }
  }
  return entry;
}

ao_mask tilemap_ao_cache::mask(tile_coord cell, face_ref at) {
  int32_t index = 0;
  return map_ ? entry_of(cell, at, index).masks[static_cast<size_t>(index)] : ao_mask{0};
}

const std::vector<ao_band>& tilemap_ao_cache::rings(tile_coord cell, int32_t level) {
  static const std::vector<ao_band> kNone;
  if (!map_)
    return kNone;
  int32_t index = 0;
  const chunk_entry& entry = entry_of(cell, {tile_face::floor, level}, index);
  const auto it = entry.rings.find(index);
  return it == entry.rings.end() ? kNone : it->second;
}

uint64_t tilemap_ao_cache::memory_bytes() const {
  uint64_t bytes = chunks_.size() * sizeof(chunk_entry);
  for (const auto& [key, entry] : chunks_)
    for (const auto& [index, bands] : entry.rings)
      bytes += bands.capacity() * sizeof(ao_band);
  return bytes;
}

tilemap_ao_cache* prepare_tilemap_ao(const tilemap_component& map, const tileset_asset* tileset, bool enabled) {
  std::shared_ptr<tilemap_ao_cache>& cache = map.ao_cache();
  const bool draws = enabled && map.ambient_occlusion() && !map.tile_sprite() && map.ao_strength() > 0.0f;
  if (!draws) {
    cache.reset();
    return nullptr;
  }
  if (!cache)
    cache = std::make_shared<tilemap_ao_cache>();
  cache->sync(map, tileset);
  return cache.get();
}

} // namespace bdg::genie
