// MIT License © 2026 Binary Dice Games
/// @file shown_image.cpp
#include "src/scene/shown_image.hpp"

#include "src/assets/tileset_asset.hpp"
#include "src/math/facing.hpp"
#include "src/math/view_2d.hpp"
#include "src/scene/block_shape.hpp"
#include "src/scene/building_index.hpp"
#include "src/scene/object.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// @p sprite's image for direction @p slot of @p source.
shown_sprite_image shown_at(const sprite_component& sprite, const atlas_ref& source, int slot) {
  shown_sprite_image out;
  out.atlas = source.atlas();
  if (!out.atlas)
    return out;
  out.atlas_path = &source.path();
  out.entry = source.image(sprite.frame(), slot);
  if (!out.entry)
    return out;
  // Any other image is the sprite's own: its size and pivot apply as they are.
  out.own_size = out.size = {sprite.width(), sprite.height()};
  out.own_pivot = out.pivot = sprite.pivot();
  const int32_t set = source.handle().set;
  if (set < 0)
    return out;
  out.set = &out.atlas->direction_set(set);
  out.mirrored = (out.set->mirrored >> slot & 1) != 0;
  out.size = sprite.sizes_from_image() ? out.entry->pixel_size : out.own_size;
  out.pivot = sprite.uses_image_pivot() ? out.entry->pivot : sprite.field_pivot();
  if (out.mirrored)
    out.pivot.x = 1.0f - out.pivot.x;
  return out;
}

} // namespace

rect shown_sprite_image::place(const rect& local) const {
  if (!set || own_size.x <= 0.0f || own_size.y <= 0.0f)
    return local;
  const auto at = [&](vec2 p) {
    vec2 t{p.x / own_size.x + own_pivot.x, p.y / own_size.y + own_pivot.y};
    if (mirrored)
      t.x = 1.0f - t.x;
    return vec2{(t.x - pivot.x) * size.x, (t.y - pivot.y) * size.y};
  };
  rect out{at(local.min), at(local.max)};
  if (mirrored)
    std::swap(out.min.x, out.max.x);
  return out;
}

mesh_piece shown_sprite_image::place(mesh_piece piece) const {
  if (!set)
    return piece;
  for (vec2& p : piece.p)
    p = place(rect{p, p}).min;
  if (mirrored) {
    // Left and right changed places: top-left is what was top-right.
    std::swap(piece.p[0], piece.p[1]);
    std::swap(piece.p[3], piece.p[2]);
    std::swap(piece.uv[0], piece.uv[1]);
    std::swap(piece.uv[3], piece.uv[2]);
  }
  return piece;
}

shown_sprite_image shown_image(
    const object& owner, sprite_component& sprite, asset_manager* assets, const view_2d* view) {
  const atlas_ref& source = assets ? sprite.source(*assets) : sprite.last_source();
  int slot = 0;
  if (source.handle().set >= 0) {
    const int turn = view && !sprite.flat_on_ground() ? view_turn(view->heading) : 0;
    bool mirrored = false;
    if (turn != 0) {
      const transform2d world = owner.world_transform();
      mirrored = world.m00 * world.m11 - world.m01 * world.m10 < 0.0f;
    }
    slot = direction_slot(owner.world_facing(), turn, mirrored);
  }
  return shown_at(sprite, source, slot);
}

shown_building building_image(const tilemap_component& map, const wall_draw& w, const view_2d& view) {
  shown_building out;
  const tileset_asset* ts = map.cached_tileset();
  const atlas_asset* atlas = map.cached_atlas();
  const tile_def* tile = ts && w.building ? ts->tile(w.building->tile) : nullptr;
  if (!atlas || !tile || (tile->image.empty() && tile->image_top.empty() && tile->image_side.empty()))
    return out;
  if (atlas->state() != "loaded"_key) {
    if (atlas->state() != "failed"_key)
      out.shows = shown_building::what::nothing;
    return out;
  }
  // On a mirrored map the front looks the other way.
  int front = static_cast<int>(w.building->front());
  const transform2d world = map.draw_transform();
  if (world.m00 < 0.0f && front % 8 == 4)
    front = (front + 8) % kDirectionSlots;
  if (world.m11 < 0.0f && front % 8 == 0)
    front = (front + 8) % kDirectionSlots;
  const auto slot = static_cast<size_t>(direction_slot(static_cast<facing>(front), view_turn(view.heading)));
  const tileset_asset::building_pictures* pictures = &ts->pictures_of(*tile, *atlas, view.pitch);
  // From the side, a top picture's lower part is the front.
  const bool lower_part = view.pitch == view_pitch::side && pictures->first[slot] < 0;
  if (lower_part)
    pictures = &ts->pictures_of(*tile, *atlas, view_pitch::top);
  if (pictures->first[slot] < 0)
    return out;
  out.shows = shown_building::what::picture;
  out.image = pictures->first[slot] + tile_frame_at(*tile, pictures->count, w.time, map.loop());
  out.entry = &atlas->image(out.image);
  out.mirrored = (pictures->mirrored >> slot & 1) != 0;
  out.height = w.bottom;

  // The ground under the box, in view space.
  const vec2 far_corner{w.origin.x + w.size.x * static_cast<float>(w.shape->cells[0]),
      w.origin.y + w.size.y * static_cast<float>(w.shape->cells[1])};
  rect ground;
  vec2 near_corner{0.0f, -INFINITY};
  for (const vec2 corner : {w.origin, vec2{far_corner.x, w.origin.y}, far_corner, vec2{w.origin.x, far_corner.y}}) {
    const vec2 p = view.turn_vector(corner);
    ground.min = near_corner.y == -INFINITY ? p : vec2{std::min(ground.min.x, p.x), std::min(ground.min.y, p.y)};
    ground.max = near_corner.y == -INFINITY ? p : vec2{std::max(ground.max.x, p.x), std::max(ground.max.y, p.y)};
    if (p.y > near_corner.y)
      near_corner = p;
  }
  const float middle = (ground.min.x + ground.max.x) * 0.5f;
  const tileset_grid& grid = ts->definition().grid;
  const bool isometric = view.pitch == view_pitch::isometric;
  const vec2 foot{isometric ? near_corner.x : middle, near_corner.y};
  out.foot = view.unturn_vector(foot);
  const float cell = std::abs(w.size.x);
  const float unit = isometric ? cell * std::sqrt(2.0f) / static_cast<float>(grid.isometric_width)
                               : cell / std::max(grid.tile_size.x, 1.0f);

  const vec2 size = out.entry->pixel_size;
  vec2 pivot{out.entry->pivot.x * size.x, out.entry->pivot.y * size.y};
  if (out.mirrored)
    pivot.x = size.x - pivot.x;
  if (out.entry->pivot == vec2{0.5f, 0.5f}) // it has none: it fills its box
    pivot = {std::floor(size.x * 0.5f + (foot.x - middle) / unit + 0.01f), size.y};
  float top = 0.0f, bottom = size.y;
  if (lower_part) {
    top = std::max(pivot.y - static_cast<float>(w.building->size[2]) * cell / unit, 0.0f);
    bottom = std::clamp(pivot.y, top, size.y);
  }
  out.card = {{-pivot.x * unit, (top - pivot.y) * unit}, {(size.x - pivot.x) * unit, (bottom - pivot.y) * unit}};
  out.uv = out.entry->uv;
  const float rows = size.y > 0.0f ? (out.uv.max.y - out.uv.min.y) / size.y : 0.0f;
  out.uv.max.y = out.uv.min.y + rows * bottom;
  out.uv.min.y += rows * top;
  if (out.mirrored)
    std::swap(out.uv.min.x, out.uv.max.x);
  return out;
}

std::optional<rect> shown_bounds(sprite_component& sprite) {
  const atlas_ref& source = sprite.last_source();
  const int32_t set = source.handle().set;
  if (set < 0 || source.atlas()->direction_set(set).same_box)
    return std::nullopt;
  std::optional<rect> out;
  for (int slot = 0; slot < kDirectionSlots; ++slot) {
    const shown_sprite_image shown = shown_at(sprite, source, slot);
    const rect quad{{-shown.pivot.x * shown.size.x, -shown.pivot.y * shown.size.y},
        {(1.0f - shown.pivot.x) * shown.size.x, (1.0f - shown.pivot.y) * shown.size.y}};
    if (!out) {
      out = quad;
      continue;
    }
    out->min = {std::min(out->min.x, quad.min.x), std::min(out->min.y, quad.min.y)};
    out->max = {std::max(out->max.x, quad.max.x), std::max(out->max.y, quad.max.y)};
  }
  return out;
}

int directions_shown(const object& obj) {
  int most = 0;
  if (auto* sprite = obj.component_as<sprite_component>()) {
    const atlas_ref& source = sprite->last_source();
    if (const int32_t set = source.handle().set; set >= 0)
      most = source.atlas()->direction_set(set).directions;
  }
  if (const auto* map = dynamic_cast<const tilemap_component*>(obj.find_component("TileSpriteComponent"_key)))
    most = std::max(most, map->directions_shown());
  if (const auto* children = obj.findField<bison::dynamic_ptr>("children"_key); children && *children)
    (*children)->forEachChild<object>(
        [&](bison::key_t, object& child) { most = std::max(most, directions_shown(child)); });
  return most;
}

} // namespace bdg::genie
