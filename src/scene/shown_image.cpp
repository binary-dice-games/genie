// MIT License © 2026 Binary Dice Games
/// @file shown_image.cpp
#include "src/scene/shown_image.hpp"

#include "src/math/facing.hpp"
#include "src/math/view_2d.hpp"
#include "src/scene/object.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"

#include <algorithm>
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
