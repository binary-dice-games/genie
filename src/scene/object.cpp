// MIT License © 2026 Binary Dice Games
/// @file object.cpp
/// @brief Registers the Object prototype and implements object's
///        component/child helpers, world_transform(), and link_parents().
#include "src/scene/object.hpp"

#include "src/scene/pose_component.hpp"

#include <functional>
#include <memory>

namespace bdg::genie {

using namespace bdg::bison;

void set_collection_entry(dynamic& owner, key_t field_name, key_t entry_key, dynamic_ptr entry) {
  auto* existing = owner.findField<dynamic_ptr>(field_name);
  dynamic_ptr fresh{key_t{0U}, {}};
  if (existing && *existing) {
    (*existing)->forEach([&](key_t k, const field& f) {
      if (f.is<dynamic_ptr>())
        fresh[k] = f.as<dynamic_ptr>();
    });
  }
  fresh[entry_key] = std::move(entry);
  owner[field_name] = fresh;
}

void object::set_component(key_t class_key, dynamic_ptr comp) {
  if (comp) {
    auto owner_ud = std::make_shared<component_owner>();
    owner_ud->owner = this;
    comp->setUserdata(std::move(owner_ud));
  }
  set_collection_entry(*this, "components"_key, class_key, std::move(comp));
}

component* object::find_component(key_t class_key) const {
  auto* comps = findField<dynamic_ptr>("components"_key);
  if (!comps || !*comps)
    return nullptr;
  auto* comp_field = (*comps)->findField<dynamic_ptr>(class_key);
  if (!comp_field || !*comp_field)
    return nullptr;
  return dynamic_cast<component*>(comp_field->get());
}

void object::add_child(key_t name, dynamic_ptr child) {
  set_collection_entry(*this, "children"_key, name, std::move(child));
}

transform2d object::world_transform() const {
  transform2d local;
  if (auto* pose = dynamic_cast<pose_component*>(find_component("PoseComponent"_key)))
    local = pose->local_transform();

  if (auto parent_ud = std::dynamic_pointer_cast<object_parent>(getUserdata()); parent_ud && parent_ud->parent)
    return transform2d::compose(parent_ud->parent->world_transform(), local);
  return local;
}

void link_parents(object& root) {
  auto root_ud = std::dynamic_pointer_cast<object_parent>(root.getUserdata());
  layer* owning_layer = root_ud ? root_ud->owning_layer : nullptr;

  std::function<void(object&)> recurse = [&](object& node) {
    auto* children = node.findField<dynamic_ptr>("children"_key);
    if (!children || !*children)
      return;
    (*children)->forEachChild<object>([&](key_t, object& child) {
      auto parent_ud = std::make_shared<object_parent>();
      parent_ud->parent = &node;
      parent_ud->owning_layer = owning_layer;
      child.setUserdata(std::move(parent_ud));
      recurse(child);
    });
  };
  recurse(root);
}

void register_object() {
  auto proto = dynamic_ptr{"Object"_key, {}};
  proto->addField(
      "components"_key,
      field{
          dynamic_ptr{key_t{0U}, {}},
          attr<DisplayName>("Components"),
          attr<Description>("Attached components, keyed by their registered class name."),
          attr<Category>("Content")});
  proto->addField(
      "children"_key,
      field{
          dynamic_ptr{key_t{0U}, {}},
          attr<DisplayName>("Children"),
          attr<Description>("Nested child objects."),
          attr<Category>("Content")});
  proto->addField(
      "name"_key,
      field{
          std::string{""},
          attr<DisplayName>("Name"),
          attr<Description>("Name for lookup/debugging."),
          attr<Category>("Identity")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Object"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("A scene graph entity: components plus nested children."));
  dynamic::addClass(
      "genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<object>("genie"_key, "Object"_key));
}

} // namespace bdg::genie
