// MIT License © 2026 Binary Dice Games
/// @file tilemap_ao.cpp
/// @brief Tilemap ambient occlusion (spec/60_tilemap_ambient_occlusion/DESIGN.md).
#include "src/scene/tilemap_ao.hpp"

#include "src/assets/tileset_asset.hpp"

#include <algorithm>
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
    if (id ? at.face == tile_face::floor && traits_of(id).raised : !on_block(cell, at))
      return 0;
    const face_frame frame = frame_of(at.face);
    const step front = step{cell.x, cell.y, at.level} + frame.front;
    const auto& around = frame.around;
    std::array<bool, 4> edge{};
    ao_mask out = 0;
    for (size_t i = 0; i < 4; ++i) {
      // Only the sides of a ramp stay in line with its neighbours.
      if (is_ramp(at.face) && i % 2 == 0)
        continue;
      edge[i] = bounded(front, around[i]);
      if (edge[i])
        out |= static_cast<ao_mask>(kAoUp << i);
    }
    if (is_ramp(at.face))
      return out;
    for (size_t i = 0; i < 4; ++i) {
      const size_t j = (i + 1) % 4;
      if (!edge[i] && !edge[j] &&
          (bounded(front + around[i], around[j]) || bounded(front + around[j], around[i])))
        out |= static_cast<ao_mask>(kAoUpRight << i);
    }
    return out;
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

  bool occludes(tile_coord cell, face_ref at) {
    const int32_t id = tile(cell, at);
    return (id && traits_of(id).occludes) || on_block(cell, at);
  }

  bool bounded(step from, step toward) {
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
    if (occludes(next, {face, from.level}))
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
  if (map_ == &map && tileset_ == tileset && map_revision_ == map.revision() &&
      tileset_revision_ == tileset_revision)
    return;
  if (tileset_ != tileset || tileset_revision_ != tileset_revision)
    chunks_.clear();
  map_ = &map;
  tileset_ = tileset;
  map_revision_ = map.revision();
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

ao_mask tilemap_ao_cache::mask(tile_coord cell, face_ref at) {
  if (!map_)
    return 0;
  const tile_coord chunk = tile_grid::chunk_of(cell);
  const std::array<int32_t, 4> key{chunk.x, chunk.y, static_cast<int32_t>(at.face), at.level};
  if (!last_ || last_key_ != key) {
    last_ = &chunks_[key];
    last_key_ = key;
  }
  chunk_entry& entry = *last_;
  const tile_coord first{chunk.x * kTileChunkSize, chunk.y * kTileChunkSize};
  if (entry.generation != generation_) {
    entry.generation = generation_;
    if (const uint64_t stamp = chunk_stamp(chunk); stamp != entry.stamp) {
      entry.stamp = stamp;
      ++rebuilt_;
      crease_finder finder(*map_, tileset_);
      for (int32_t i = 0; i < kTileChunkCells; ++i)
        entry.masks[static_cast<size_t>(i)] =
            finder.mask({first.x + i % kTileChunkSize, first.y + i / kTileChunkSize}, at);
    }
  }
  return entry.masks[static_cast<size_t>((cell.y - first.y) * kTileChunkSize + cell.x - first.x)];
}

uint64_t tilemap_ao_cache::memory_bytes() const {
  return chunks_.size() * sizeof(chunk_entry);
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
