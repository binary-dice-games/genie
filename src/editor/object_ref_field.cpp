// MIT License © 2026 Binary Dice Games
/// @file object_ref_field.cpp
/// @brief Implementation of the editor's object reference field.
#include "src/editor/object_ref_field.hpp"

#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"

#include <string>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr const char* kEmptyText = "None - drop object here";

} // namespace

void object_ref_field::bind(const wish::ui_element_ptr& slot) {
  slot_ = slot;
  (*slot_)["selected"_key] = false;
  (*slot_)["drag_type"_key] = std::string{};
  (*slot_)["drop_type"_key] = std::string{"HierarchyObject"};
  (*slot_)["tooltip"_key] = std::string{"Drag an object from the Hierarchy and drop it here to reference it."};
  show(kEmptyText);
}

key_t object_ref_field::widget_id() const {
  return slot_ ? slot_->as<key_t>("__wish_id"_key) : key_t{};
}

bool object_ref_field::drop(context& ctx, key_t scene_name, const dynamic& payload) {
  if (payload.get_as<std::string>("type"_key, std::string{}) != "HierarchyObject")
    return false;
  const std::string text = payload.get_as<std::string>("payload"_key, std::string{});
  // A layer row's payload is "layer:<key>": only objects are digits.
  if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos)
    return false;
  const object_ref dropped{scene_name, key_t{static_cast<hash_t>(std::stoull(text))}};
  if (!resolve_object(ctx, dropped))
    return false;
  ref_ = dropped;
  resolve(ctx);
  return true;
}

object* object_ref_field::resolve(context& ctx) {
  if (!ref_)
    return nullptr;
  object* obj = resolve_object(ctx, *ref_);
  show(obj ? obj->get_as<std::string>("name"_key, std::string{}) : std::string{"Missing object"});
  return obj;
}

void object_ref_field::clear() {
  ref_.reset();
  show(kEmptyText);
}

void object_ref_field::show(const std::string& text) {
  if (slot_)
    (*slot_)["label"_key] = text;
}

} // namespace bdg::genie
