// MIT License © 2026 Binary Dice Games
/// @file scene_path.cpp
/// @brief Implementation of resolve_object()/resolve_layer().
#include "src/editor/scene_path.hpp"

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

} // namespace bdg::genie
