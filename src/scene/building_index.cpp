// MIT License © 2026 Binary Dice Games
/// @file building_index.cpp
#include "src/scene/building_index.hpp"

#include "src/assets/tileset_asset.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/tilemap_component.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <tuple>

namespace bdg::genie {

namespace {

constexpr const char* kFacings[] = {"South", "West", "North", "East"};

} // namespace

bool placed_building::solid_at(tile_coord cell, int32_t on_level) const {
  if (!group || group->solid.empty() || on_level > level)
    return true;
  const int32_t x = cell.x - at.x, y = cell.y - at.y;
  const int32_t w = group->box[0], d = group->box[1];
  // Back to the cell of the building as the tileset describes it.
  int32_t u = x, v = y;
  switch (turns & 3) {
  case 1:
    u = y, v = d - 1 - x;
    break;
  case 2:
    u = w - 1 - x, v = d - 1 - y;
    break;
  case 3:
    u = w - 1 - y, v = x;
    break;
  default:
    break;
  }
  return group->solid[static_cast<size_t>(v)][static_cast<size_t>(u)] == '#';
}

std::vector<std::array<int32_t, 4>> placed_building::solid_rects(int32_t on_level) const {
  std::vector<std::array<int32_t, 4>> out;
  if (on_level < level || on_level >= level + size[2])
    return out;
  const int32_t x1 = at.x + size[0], y1 = at.y + size[1];
  if (!group || group->solid.empty() || on_level > level)
    return {{at.x, at.y, x1, y1}};
  const auto taken = [&](int32_t x, int32_t y) {
    return std::any_of(out.begin(), out.end(),
        [&](const auto& r) { return x >= r[0] && y >= r[1] && x < r[2] && y < r[3]; });
  };
  const auto open = [&](int32_t x, int32_t y) { return !solid_at({x, y}, on_level) || taken(x, y); };
  for (int32_t y = at.y; y < y1; ++y)
    for (int32_t x = at.x; x < x1; ++x) {
      if (open(x, y))
        continue;
      int32_t end = x + 1, bottom = y + 1;
      while (end < x1 && !open(end, y))
        ++end;
      const auto whole = [&](int32_t row) {
        for (int32_t i = x; i < end; ++i)
          if (open(i, row))
            return false;
        return true;
      };
      while (bottom < y1 && whole(bottom))
        ++bottom;
      out.push_back({x, y, end, bottom});
    }
  return out;
}

int32_t placed_building::variant() const {
  for (size_t i = 0; group && i < group->variants.size(); ++i)
    if (group->variants[i][0] == tile)
      return static_cast<int32_t>(i);
  return -1;
}

placed_building make_building(const tile_group& group, tile_coord at, int32_t level, int turns, int32_t variant) {
  placed_building b{at, level, static_cast<uint8_t>(turns & 3)};
  b.group = &group;
  if (variant >= 0 && variant < static_cast<int32_t>(group.variants.size()))
    b.tile = group.variants[static_cast<size_t>(variant)][0];
  b.size = group.box;
  if (turns & 1)
    std::swap(b.size[0], b.size[1]);
  return b;
}

building_index::building_index(std::vector<wall_write> stored, const tileset_asset& tileset) {
  std::sort(stored.begin(), stored.end(), [](const wall_write& a, const wall_write& b) {
    return std::tie(a.at.level, a.cell.y, a.cell.x, a.at.face) < std::tie(b.at.level, b.cell.y, b.cell.x, b.at.face);
  });
  size_t overlapping = 0;
  for (const wall_write& w : stored) {
    const tile_def* tile = tileset.tile(w.value);
    const tile_group* group = tile ? tileset.group(tile->group) : nullptr;
    if (!group || group->kind != tile_group_kind::Building)
      continue;
    placed_building b = make_building(*group, w.cell, w.at.level, building_turns(w.at.face));
    b.tile = w.value;
    if (building_blocked(*this, b)) {
      ++overlapping;
      continue;
    }
    const auto index = static_cast<uint32_t>(all_.size());
    for (int32_t z = 0; z < b.size[2]; ++z)
      for (int32_t y = 0; y < b.size[1]; ++y)
        for (int32_t x = 0; x < b.size[0]; ++x)
          cells_[key({b.at.x + x, b.at.y + y}, b.level + z)] = index;
    all_.push_back(b);
    const tile_coord chunk = tile_grid::chunk_of(b.at), last{b.at.x + b.size[0] - 1, b.at.y + b.size[1] - 1};
    const auto [part, added] = chunks_.try_emplace({chunk.x, chunk.y}, chunk_part{{}, last});
    part->second.buildings.push_back(index);
    part->second.last = {std::max(part->second.last.x, last.x), std::max(part->second.last.y, last.y)};
    rise_ = std::max({rise_, std::abs(b.level), std::abs(b.level + b.size[2])});
  }
  if (overlapping)
    log_warning(kLogScene, "tilemap: " + std::to_string(overlapping) +
            " building(s) overlap another one and are not shown (spec/75_buildings)");
}

const placed_building* building_index::at(tile_coord cell, int32_t level) const {
  if (all_.empty())
    return nullptr;
  const auto it = cells_.find(key(cell, level));
  return it == cells_.end() ? nullptr : &all_[it->second];
}

const building_index::chunk_part* building_index::in_chunk(tile_coord chunk) const {
  const auto it = chunks_.find({chunk.x, chunk.y});
  return it == chunks_.end() ? nullptr : &it->second;
}

const tile_group* find_building(const tileset_asset& tileset, const std::string& name) {
  for (const tile_group& g : tileset.definition().groups)
    if (g.kind == tile_group_kind::Building && g.name == name)
      return &g;
  return nullptr;
}

std::optional<uint8_t> parse_building_facing(const std::string& name) {
  const auto same = [](char a, char b) {
    return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
  };
  for (uint8_t turns = 0; turns < 4; ++turns) {
    const std::string facing = kFacings[turns];
    if (std::equal(name.begin(), name.end(), facing.begin(), facing.end(), same))
      return turns;
  }
  return std::nullopt;
}

const char* building_facing_name(uint8_t turns) {
  return kFacings[turns & 3];
}

bool building_blocked(const building_index& placed, const placed_building& wanted) {
  if (placed.empty())
    return false;
  for (int32_t z = 0; z < wanted.size[2]; ++z)
    for (int32_t y = 0; y < wanted.size[1]; ++y)
      for (int32_t x = 0; x < wanted.size[0]; ++x)
        if (placed.at({wanted.at.x + x, wanted.at.y + y}, wanted.level + z))
          return true;
  return false;
}

std::vector<wall_write> building_writes(const tilemap_component& map, const placed_building& b) {
  std::vector<wall_write> out;
  const auto clear = [&](tile_coord cell, face_ref at) {
    if (map.get_tile(cell, std::nullopt, at))
      out.push_back({cell, at, 0});
  };
  for (int32_t z = b.level; z < b.level + b.size[2]; ++z)
    for (int32_t y = b.at.y; y < b.at.y + b.size[1]; ++y)
      for (int32_t x = b.at.x; x < b.at.x + b.size[0]; ++x) {
        clear({x, y}, {tile_face::block, z});
        for (int face = static_cast<int>(tile_face::south); face <= static_cast<int>(tile_face::ramp_east); ++face)
          clear({x, y}, {static_cast<tile_face>(face), z});
        if (z > b.level)
          clear({x, y}, {tile_face::floor, z});
      }
  out.push_back({b.at, b.face(), b.tile});
  return out;
}

void apply_writes(tilemap_component& map, const std::vector<wall_write>& writes) {
  for (size_t i = 0; i < writes.size();) {
    std::vector<tile_coord> cells;
    std::vector<int32_t> ids;
    const face_ref at = writes[i].at;
    for (; i < writes.size() && writes[i].at == at; ++i) {
      cells.push_back(writes[i].cell);
      ids.push_back(writes[i].value);
    }
    map.set_tiles(cells, ids, std::nullopt, at);
  }
}

} // namespace bdg::genie
