// MIT License © 2026 Binary Dice Games
/// @file scene_path.cpp
/// @brief Implementation of resolve_object()/resolve_layer().
#include "src/editor/scene_path.hpp"
#include "src/scene/sketch_layer.hpp"

#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"

namespace bdg::genie {

using namespace bdg::bison;

bool operator==(const object_ref& a, const object_ref& b) {
  return a.scene_name.id == b.scene_name.id && a.object_id.id == b.object_id.id;
}

object* resolve_object(context& ctx, const object_ref& ref) {
  if (!ctx.scene_manager)
    return nullptr;
  auto sc = ctx.scene_manager->find(ref.scene_name);
  if (!sc)
    return nullptr;
  return sc->find_object(ref.object_id);
}

layer* resolve_layer(context& ctx, key_t scene_name, key_t layer_key) {
  if (!ctx.scene_manager)
    return nullptr;
  auto sc = ctx.scene_manager->find(scene_name);
  if (!sc)
    return nullptr;
  auto* layers = sc->findField<dynamic_ptr>("layers"_key);
  if (!layers || !*layers)
    return nullptr;
  auto* layer_field = (*layers)->findField<dynamic_ptr>(layer_key);
  if (!layer_field || !*layer_field)
    return nullptr;
  return dynamic_cast<layer*>(layer_field->get());
}

namespace {

/// @brief DFS over @p parent's `"children"` collection for @p target_id.
bool find_in_children(dynamic& parent, key_t scene_name, key_t target_id, std::optional<object_ref> parent_ref,
                      key_t layer_key, std::optional<object_location>& out, key_t field_name) {
  auto* coll = parent.findField<dynamic_ptr>(field_name);
  if (!coll || !*coll)
    return false;
  bool found = false;
  (*coll)->forEachChild<object>([&](key_t key, object& child) {
    if (found)
      return;
    if (child.id() == target_id) {
      out = object_location{layer_key, parent_ref, key};
      found = true;
      return;
    }
    found = find_in_children(child, scene_name, target_id, object_ref{scene_name, child.id()}, layer_key, out,
                             "children"_key);
  });
  return found;
}

} // namespace

std::optional<object_location> locate_object(context& ctx, const object_ref& ref) {
  if (!ctx.scene_manager)
    return std::nullopt;
  auto sc = ctx.scene_manager->find(ref.scene_name);
  if (!sc)
    return std::nullopt;
  std::optional<object_location> out;
  sc->for_each_layer_ordered([&](key_t layer_key, layer& lyr) {
    if (!out)
      find_in_children(lyr, ref.scene_name, ref.object_id, std::nullopt, layer_key, out, "objects"_key);
  });
  return out;
}

bool is_sketch_layer(context& ctx, key_t scene_name, key_t layer_key) {
  return dynamic_cast<sketch_layer*>(resolve_layer(ctx, scene_name, layer_key)) != nullptr;
}

bool is_layer_locked(context& ctx, key_t scene_name, key_t layer_key) {
  auto* lyr = resolve_layer(ctx, scene_name, layer_key);
  return lyr && lyr->locked();
}

bool is_object_locked(context& ctx, const object_ref& ref) {
  auto* obj = resolve_object(ctx, ref);
  if (!obj)
    return false;
  auto ud = std::dynamic_pointer_cast<object_parent>(obj->getUserdata());
  if (ud && ud->owning_layer)
    return ud->owning_layer->locked();
  auto loc = locate_object(ctx, ref);
  return loc && is_layer_locked(ctx, ref.scene_name, loc->layer_key);
}

} // namespace bdg::genie
