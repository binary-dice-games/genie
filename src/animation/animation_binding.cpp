// MIT License © 2026 Binary Dice Games
/// @file animation_binding.cpp
#include "src/animation/animation_binding.hpp"

#include "src/animation/animatable.hpp"
#include "src/scene/component.hpp"
#include "src/scene/object.hpp"

#include <ui/ui_elements/object_inspector.hpp>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// @brief Whether a @p track value can drive a field of type @p field_type.
bool compatible(anim_type track, anim_type field_type) {
  return track == field_type || (field_type == anim_type::Float && track == anim_type::Int);
}

} // namespace

property_id property_ref::id() const {
  return {obj ? obj->id().id : 0, component_key.id, field.id};
}

std::optional<anim_value> property_ref::read() const {
  if (!obj)
    return std::nullopt;
  const dynamic& target = comp ? static_cast<const dynamic&>(*comp) : static_cast<const dynamic&>(*obj);
  if (const bison::field* f = target.findField(field))
    return anim_value_from_field(*f, type);
  if (auto info = find_animatable_field(target, field))
    return anim_value_from_field(*info->proto, type);
  return std::nullopt;
}

bool property_ref::write(const anim_value& value) const {
  if (!obj)
    return false;
  anim_value converted = value;
  if (type == anim_type::Float && std::holds_alternative<int32_t>(value))
    converted = static_cast<float>(std::get<int32_t>(value));
  if (!anim_value_matches(converted, type))
    return false;
  return write_animated_field(*obj, comp, field, anim_value_to_field(converted));
}

object* find_by_path(object& root, const std::vector<std::string>& path) {
  object* current = &root;
  for (const std::string& name : path) {
    object* best = nullptr;
    int32_t best_order = 0;
    key_t best_key{};
    if (auto* children = current->findField<dynamic_ptr>("children"_key); children && *children) {
      (*children)->forEachChild<object>([&](key_t key, object& child) {
        if (child.get_as<std::string>("name"_key, std::string{}) != name)
          return;
        const int32_t order = child.get_as<int32_t>("sibling_order"_key, 0);
        if (!best || order < best_order || (order == best_order && key.id < best_key.id)) {
          best = &child;
          best_order = order;
          best_key = key;
        }
      });
    }
    if (!best)
      return nullptr;
    current = best;
  }
  return current;
}

std::string describe_track(const anim_group& group, const std::string& field) {
  std::string out;
  for (const auto& name : group.target)
    out += (out.empty() ? "" : "/") + name;
  if (out.empty())
    out = ".";
  out += " " + (group.component.empty() ? std::string{"Object"} : group.component) + "." + field;
  return out;
}

std::vector<bound_track> bind_clip(object& root, const anim_clip& clip, std::vector<std::string>* problems) {
  std::vector<bound_track> out;
  auto report = [&](const anim_group& group, const std::string& field, const char* why) {
    if (problems)
      problems->push_back("animation \"" + clip.name + "\": " + describe_track(group, field) + ": " + why);
  };
  for (const anim_group& group : clip.groups) {
    object* obj = find_by_path(root, group.target);
    component* comp = nullptr;
    key_t component_key{};
    if (obj && !group.component.empty()) {
      component_key = key_t{group.component};
      comp = obj->find_component(component_key);
    }
    for (const anim_track& track : group.tracks) {
      if (!obj) {
        report(group, track.field, "no such object");
        continue;
      }
      if (!group.component.empty() && !comp) {
        report(group, track.field, "no such component");
        continue;
      }
      const dynamic& target = comp ? static_cast<const dynamic&>(*comp) : static_cast<const dynamic&>(*obj);
      const key_t field_key{track.field};
      const auto info = find_animatable_field(target, field_key);
      if (!info) {
        report(group, track.field, "no such animatable field");
        continue;
      }
      if (!compatible(track.type, info->type)) {
        report(group, track.field, "value type does not match the field");
        continue;
      }
      property_ref property{obj, comp, component_key, field_key, info->type,
          info->proto->findAttribute<bdg::wish::Angle>() != nullptr};
      out.push_back({property, &track});
    }
  }
  return out;
}

} // namespace bdg::genie
