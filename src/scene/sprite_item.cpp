// MIT License © 2026 Binary Dice Games
/// @file sprite_item.cpp
#include "src/scene/sprite_item.hpp"

#include "src/scene/object.hpp"
#include "src/scene/occluder_component.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/sort_order.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/video_component.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>

namespace bdg::genie {

using namespace bdg::bison;

item_placement read_placement(object& obj) {
  item_placement out;
  out.obj = &obj;
  out.root = &group_root(obj);
  out.draw = obj.draw_transform();
  if (const auto* pose = obj.pose())
    out.floor = pose->sort_offset();
  out.height = placed_height(obj);
  out.root_id = out.root->id().id;
  out.root_turns = out.root->component_as<tilemap_component>() != nullptr;
  if (!out.root_turns)
    out.root_point = sort_point(*out.root);
  return out;
}

void read_order(item_placement& at) {
  const auto* pose = at.root->pose();
  at.root_order = pose ? pose->sort_order() : 0;
  at.ordered = true;
}

item_surface read_surface(object& obj, asset_manager& assets, const view_2d& view) {
  item_surface out;
  out.sprite = obj.component_as<sprite_component>();
  if (!out.sprite)
    return out;
  sprite_component& sprite = *out.sprite;
  out.tint = sprite.color();
  out.emissive = std::clamp(sprite.emissive(), 0.0f, 1.0f);
  out.cells = sprite.cell_count();
  out.flat = sprite.flat_on_ground();
  out.depth = sprite.ground_depth();
  out.casts = sprite.casts_shadows();
  out.receives = sprite.receives_shadows();
  out.has_video = obj.component_as<video_component>() != nullptr;
  out.has_occluder = obj.component_as<occluder_component>() != nullptr;
  if (!out.has_video) {
    out.shown = shown_image(obj, sprite, &assets, &view);
    out.custom_shader = !sprite.shader_name().empty();
    out.plain = !out.shown && !obj.find_component("AnimatedSpriteComponent"_key) && sprite.current_image().empty();
  }
  out.width = out.shown.set ? out.shown.size.x : sprite.width();
  if (out.cells == 1)
    out.piece = out.shown.place(sprite.cell_piece(0));
  return out;
}

std::string difference(const item_placement& kept, const item_placement& now) {
  const auto same = [](const transform2d& a, const transform2d& b) {
    return a.m00 == b.m00 && a.m01 == b.m01 && a.m10 == b.m10 && a.m11 == b.m11 && a.tx == b.tx && a.ty == b.ty;
  };
  if (kept.obj != now.obj || kept.root != now.root || kept.root_id != now.root_id)
    return "its place in the hierarchy";
  if (!same(kept.draw, now.draw))
    return "its transform";
  if (kept.height != now.height)
    return "its height";
  if (!(kept.floor == now.floor) || !(kept.root_point == now.root_point))
    return "\"sort_offset\"";
  if (kept.root_order != now.root_order)
    return "\"sort_order\"";
  if (kept.root_turns != now.root_turns)
    return "its components";
  return {};
}

std::string difference(const item_surface& kept, const item_surface& now) {
  if (kept.sprite != now.sprite || kept.has_video != now.has_video || kept.has_occluder != now.has_occluder)
    return "its components";
  const shown_sprite_image &a = kept.shown, &b = now.shown;
  if (a.entry != b.entry || a.atlas != b.atlas || a.set != b.set || a.mirrored != b.mirrored)
    return "its image";
  if (kept.plain != now.plain)
    return "whether it has an image";
  if (!(kept.tint == now.tint))
    return "\"color\"";
  if (kept.emissive != now.emissive)
    return "\"emissive\"";
  if (kept.flat != now.flat || kept.depth != now.depth || kept.casts != now.casts || kept.receives != now.receives)
    return "how it stands or takes part in shadows";
  if (kept.custom_shader != now.custom_shader)
    return "\"shader_name\"";
  if (kept.cells != now.cells || kept.width != now.width || kept.piece.p != now.piece.p ||
      kept.piece.uv != now.piece.uv || !(a.size == b.size) || !(a.pivot == b.pivot) || !(a.own_size == b.own_size) ||
      !(a.own_pivot == b.own_pivot))
    return "its size, pivot or pieces";
  return {};
}

namespace {

std::atomic<bool>& checks() {
  static std::atomic<bool> on{[] {
    const char* set = std::getenv("GENIE_CHECK_SPRITE_ITEMS");
    return set && *set && *set != '0';
  }()};
  return on;
}

} // namespace

bool checks_sprite_items() {
  return checks().load(std::memory_order_relaxed);
}

void set_checks_sprite_items(bool on) {
  checks().store(on, std::memory_order_relaxed);
}

} // namespace bdg::genie
