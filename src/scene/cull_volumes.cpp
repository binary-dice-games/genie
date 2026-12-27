// MIT License © 2026 Binary Dice Games
/// @file cull_volumes.cpp
#include "src/scene/cull_volumes.hpp"

#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/text_component.hpp"

#include <algorithm>
#include <cmath>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// @brief Sums the volumes at one point (DESIGN section 3.3).
class cull_sum {
 public:
  void add(bool include, float weight, bool inside) {
    if (include) {
      includes_ += weight;
      included_ += inside ? weight : 0.0f;
    } else if (inside) {
      excluded_ += weight;
    }
  }

  float alpha() const {
    const float shown = 1.0f - std::min(1.0f, includes_) + std::min(1.0f, included_);
    const float a = shown * (1.0f - std::min(1.0f, excluded_));
    // Weights handing over add up to 1 but for rounding: less than a step of
    // 8-bit colour is hidden, or fully shown.
    constexpr float kStep = 1.0f / 512.0f;
    return a < kStep ? 0.0f : a > 1.0f - kStep ? 1.0f : a;
  }

 private:
  float includes_ = 0.0f;
  float included_ = 0.0f;
  float excluded_ = 0.0f;
};

const cull_target_component* target_on(const object& obj) {
  return dynamic_cast<const cull_target_component*>(obj.find_component("CullTargetComponent"_key));
}

/// @brief The nearest object from @p obj up with a `CullTargetComponent`.
const object* cull_target_of(const object& obj) {
  for (const object* cur = &obj; cur; cur = cur->linked_parent())
    if (target_on(*cur))
      return cur;
  return nullptr;
}

/// @brief Whether what @p obj draws is part of the ground.
bool lies_flat(const object& obj) {
  if (const auto* map = obj.component_as<tilemap_component>())
    return !map->tile_sprite();
  if (const auto* sprite = obj.component_as<sprite_component>())
    return sprite->flat_on_ground();
  const auto* text = dynamic_cast<const text_component*>(obj.find_component("TextComponent"_key));
  return text && text->flat_on_ground();
}

vec3 own_point(const object& obj, float cell_size) {
  const transform2d world = obj.world_transform();
  return {world.tx, world.ty, height_of(obj) + (lies_flat(obj) ? 0.0f : cell_size * 0.5f)};
}

/// More cells, or levels, than any map has on one side.
constexpr int32_t kReach = 1 << 20;

/// @brief The integers whose @p at (rising or falling, but monotonic) lies
///        between @p lo and @p hi as `cull_box::within()` tells.
template <class At>
std::pair<int32_t, int32_t> indices_within(float lo, float hi, const At& at) {
  const bool rising = at(1) > at(0);
  // The first index past `bound` in the direction of the values.
  const auto first = [&](float bound, bool past) {
    int32_t a = -kReach, b = kReach;
    while (a < b) {
      const int32_t mid = a + (b - a) / 2;
      const bool reached = at(mid) >= bound - slice_cut::kSlack;
      if (reached == past)
        b = mid;
      else
        a = mid + 1;
    }
    return a;
  };
  return rising ? std::pair{first(lo, true), first(hi, true)} : std::pair{first(hi, false), first(lo, false)};
}

} // namespace

void cull_volume_set::add(cull_volume volume) {
  volume.weight = std::min(volume.weight, 1.0f);
  if (volume.weight > 0.0f)
    volumes_.push_back(volume);
}

cull_volume_set cull_volume_set::for_layer(const layer& lyr) const {
  cull_volume_set out(cell_size_);
  if (volumes_.empty() || lyr.screen_space())
    return out;
  for (const cull_volume& v : volumes_)
    if (!v.only || v.only == &lyr)
      out.volumes_.push_back(v);
  return out;
}

float cull_volume_set::alpha_at(const vec3& p) const {
  cull_sum sum;
  for (const cull_volume& v : volumes_)
    sum.add(v.include, v.weight, v.box.contains(p));
  return sum.alpha();
}

float cull_volume_set::alpha_of(const object& obj) const {
  if (volumes_.empty())
    return 1.0f;
  if (const auto* map = obj.component_as<tilemap_component>(); map && !map->tile_sprite())
    return 1.0f;
  const std::optional<vec3> p = cull_point(obj, cell_size_);
  return p ? alpha_at(*p) : 1.0f;
}

map_cull cull_volume_set::for_map(const tilemap_component& map) const {
  map_cull out;
  const object* owner = map.owner();
  if (volumes_.empty()) {
    out.whole_ = 1.0f;
    return out;
  }
  if (owner && (map.tile_sprite() || cull_target_of(*owner))) {
    const std::optional<vec3> p = cull_point(*owner, cell_size_);
    out.whole_ = p ? alpha_at(*p) : 1.0f;
    return out;
  }
  out.grid_ = map.grid(map.cached_tileset());
  out.world_ = map.world_transform();
  out.base_ = owner ? placed_height(*owner) : 0.0f;
  out.unit_ = map.level_unit();
  const transform2d& w = out.world_;
  if (w.m01 != 0.0f || w.m10 != 0.0f || w.m00 == 0.0f || w.m11 == 0.0f || !(out.unit_ > 0.0f)) {
    out.points_ = this;
    return out;
  }
  const auto to_range = [](std::pair<int32_t, int32_t> r) { return map_cull::range{r.first, r.second}; };
  out.volumes_.reserve(volumes_.size());
  for (const cull_volume& v : volumes_) {
    map_cull::cells c;
    c.include = v.include;
    c.weight = v.weight;
    c.x = to_range(indices_within(
        v.box.min.x, v.box.max.x, [&](int32_t i) { return w.apply(out.grid_.cell_centre({i, 0})).x; }));
    c.y = to_range(indices_within(
        v.box.min.y, v.box.max.y, [&](int32_t i) { return w.apply(out.grid_.cell_centre({0, i})).y; }));
    const auto level = [&](float above) {
      return to_range(indices_within(v.box.min.z, v.box.max.z,
          [&](int32_t i) { return out.base_ + (static_cast<float>(i) + above) * out.unit_; }));
    };
    c.floors = level(0.0f);
    c.walls = level(0.5f);
    out.volumes_.push_back(c);
  }
  return out;
}

float map_cull::alpha(tile_coord cell, face_ref at) const {
  if (whole_)
    return *whole_;
  const bool floor = is_floor_like(at.face);
  if (points_) {
    const vec2 p = world_.apply(grid_.cell_centre(cell));
    return points_->alpha_at({p.x, p.y, base_ + (static_cast<float>(at.level) + (floor ? 0.0f : 0.5f)) * unit_});
  }
  cull_sum sum;
  for (const cells& v : volumes_)
    sum.add(v.include, v.weight,
        (floor ? v.floors : v.walls).has(at.level) && v.x.has(cell.x) && v.y.has(cell.y));
  return sum.alpha();
}

std::optional<float> map_cull::alpha_over(tile_coord chunk, face_ref at) const {
  if (whole_)
    return whole_;
  if (points_)
    return std::nullopt;
  const bool floor = is_floor_like(at.face);
  const int32_t x0 = chunk.x * kTileChunkSize, y0 = chunk.y * kTileChunkSize;
  const auto misses = [](const range& r, int32_t lo) { return r.hi <= lo || r.lo >= lo + kTileChunkSize || r.lo >= r.hi; };
  const auto covers = [](const range& r, int32_t lo) { return r.lo <= lo && r.hi >= lo + kTileChunkSize; };
  cull_sum sum;
  for (const cells& v : volumes_) {
    const bool outside = !(floor ? v.floors : v.walls).has(at.level) || misses(v.x, x0) || misses(v.y, y0);
    if (!outside && !(covers(v.x, x0) && covers(v.y, y0)))
      return std::nullopt;
    sum.add(v.include, v.weight, !outside);
  }
  return sum.alpha();
}

cull_volume_set gather_cull_volumes(const scene& sc, bool settled) {
  cull_volume_set out(sc.cell_size());
  // Not scene::for_each_component(): a volume counts on a hidden layer too.
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    lyr.for_each_component<cull_volume_component>(
        "CullVolumeComponent"_key, [&](object&, cull_volume_component& v) {
          const float weight = settled ? (v.in_effect() ? 1.0f : 0.0f) : v.weight();
          if (weight > 0.0f)
            out.add({v.box(), v.includes(), weight, v.layer_only() ? &lyr : nullptr});
        });
  });
  return out;
}

std::optional<vec3> cull_point(const object& obj, float cell_size) {
  const object* target = cull_target_of(obj);
  if (target && target_on(*target)->ignores())
    return std::nullopt;
  return own_point(target ? *target : obj, cell_size);
}

} // namespace bdg::genie
