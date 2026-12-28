// MIT License © 2026 Binary Dice Games
/// @file script_component.cpp
/// @brief Registers the ScriptComponent prototype and its slot methods.
#include "src/scene/script_component.hpp"
#include "src/animation/animatable.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/scene/nested_data.hpp"
#include "src/scene/ref_param.hpp"
#include "src/scripting/script_attributes.hpp"

namespace bdg::genie {

using namespace bdg::bison;

namespace {

key_t slot_key(int32_t index) {
  return key_t{std::to_string(index)};
}

dynamic_ptr& slots_field(dynamic& self) {
  auto& slots = self.as<dynamic_ptr>("slots"_key);
  if (!slots)
    slots = dynamic_ptr{std::make_shared<dynamic>()};
  return slots;
}

} // namespace

int32_t script_component::slot_count() const {
  // Slots are the consecutive non-null entries "0", "1", ... (no separate
  // count field, so replacing "slots" alone is one complete, undoable edit).
  const auto* slots = findField<dynamic_ptr>("slots"_key);
  if (!slots || !*slots)
    return 0;
  int32_t n = 0;
  while (true) {
    const auto* s = (*slots)->findField<dynamic_ptr>(slot_key(n));
    if (!s || !*s)
      return n;
    ++n;
  }
}

dynamic_ptr script_component::slot(int32_t index) const {
  if (index < 0 || index >= slot_count())
    return dynamic_ptr{nullptr};
  const auto* slots = findField<dynamic_ptr>("slots"_key);
  if (!slots || !*slots)
    return dynamic_ptr{nullptr};
  const auto* s = (*slots)->findField<dynamic_ptr>(slot_key(index));
  return s ? *s : dynamic_ptr{nullptr};
}

dynamic_ptr script_component::clone_slots() const {
  const auto* slots = findField<dynamic_ptr>("slots"_key);
  auto copy = std::make_shared<dynamic>();
  if (slots && *slots) {
    for (int32_t i = 0; i < slot_count(); ++i)
      (*copy)[slot_key(i)] =
          dynamic_ptr{std::make_shared<dynamic>(slot(i)->clone())};
  }
  return dynamic_ptr{copy};
}

int32_t script_component::add_slot(
    const std::string& script,
    const std::string& class_name) {
  int32_t index = slot_count();
  auto entry = std::make_shared<dynamic>();
  (*entry)["script"_key] = script;
  (*entry)["class_name"_key] = class_name;
  (*entry)["enabled"_key] = true;
  (*entry)["params"_key] = dynamic_ptr{std::make_shared<dynamic>()};
  (*slots_field(*this))[slot_key(index)] = dynamic_ptr{entry};
  return index;
}

void script_component::remove_slot(int32_t index) {
  int32_t count = slot_count();
  if (index < 0 || index >= count)
    return;
  dynamic& slots = *slots_field(*this);
  for (int32_t i = index; i + 1 < count; ++i)
    slots[slot_key(i)] = slot(i + 1);
  slots[slot_key(count - 1)] = dynamic_ptr{nullptr};
}

void script_component::set_enabled(int32_t index, bool enabled) {
  if (auto s = slot(index))
    (*s)["enabled"_key] = enabled;
}

void script_component::set_param(int32_t index, key_t name, field value) {
  auto s = slot(index);
  if (!s)
    return;
  auto& params = s->as<dynamic_ptr>("params"_key);
  if (!params)
    params = dynamic_ptr{std::make_shared<dynamic>()};
  (*params)[name] = std::move(value);
}

void register_script_component() {
  // The slot entries are plain nested data: name their keys, so scene and
  // prefab sources spell them out instead of writing hashes.
  for (const char* name : {"script", "class_name", "enabled", "params"})
    register_key_name(hash(name), name);
  for (int32_t i = 0; i < 16; ++i)
    register_key_name(slot_key(i).id, std::to_string(i));
  auto proto = dynamic_ptr{"ScriptComponent"_rkey, {}};
  proto->addField(
      "slots"_rkey,
      field{
          dynamic_ptr{std::make_shared<dynamic>()},
          attr<DisplayName>("Scripts"),
          attr<Description>(
              "Script slots: \"<index>\" -> {script, class_name, enabled, params}."),
          attr<Category>("Scripts"),
          attr<Hidden>(),
          attr<NestedData>(NestedData::shape::named_list)});
  proto->addMethod(
      "add_slot"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["index"_key] = static_cast<script_component&>(self).add_slot(
                p.get_as<std::string>("script"_key),
                p.get_as<std::string>("class_name"_key));
            return result;
          },
          attr<DisplayName>("add_slot"),
          attr<ScriptArgs>(
              std::vector<std::string>{"script:str", "class_name:str"}),
          attr<Description>(
              "Append a script slot. Params: \"script\" (asset path), optional \"class_name\". "
              "Returns \"index\".")});
  proto->addMethod(
      "slot_count"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            dynamic result;
            result["count"_key] =
                static_cast<script_component&>(self).slot_count();
            return result;
          },
          attr<DisplayName>("slot_count"),
          attr<Description>("Number of script slots, as \"count\".")});
  proto->addMethod(
      "remove_slot"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<script_component&>(self).remove_slot(
                p.get_as<int32_t>("index"_key));
            return dynamic{};
          },
          attr<DisplayName>("remove_slot"),
          attr<ScriptArgs>(std::vector<std::string>{"index:int"}),
          attr<Description>("Remove a script slot. Params: \"index\" (int).")});
  proto->addMethod(
      "set_enabled"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<script_component&>(self).set_enabled(
                p.get_as<int32_t>("index"_key),
                p.get_as<bool>("enabled"_key, true));
            return dynamic{};
          },
          attr<DisplayName>("set_enabled"),
          attr<ScriptArgs>(std::vector<std::string>{"index:int", "enabled"}),
          attr<Description>(
              "Enable/disable a script slot. Params: \"index\" (int), \"enabled\" (bool).")});
  proto->addMethod(
      "set_param"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            const field* value = p.findField("value"_key);
            static_cast<script_component&>(self).set_param(
                p.get_as<int32_t>("index"_key),
                key_param(p, "name"_key),
                value ? *value : field{});
            return dynamic{};
          },
          attr<DisplayName>("set_param"),
          attr<ScriptArgs>(
              std::vector<std::string>{"index:int", "name:key", "value"}),
          attr<Description>(
              "Set a declared script parameter (saved with the scene). Params: \"index\" (int), "
              "\"name\" (str), \"value\".")});
  (*proto)[dynamic::CLASS].addAttribute(attr<NotAnimatable>());
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Script"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<EditorIcon>(wish_icon("document")));
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("scripts"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Attaches sandboxed Python scripts (ScriptAsset) that react to engine events."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<script_component>(
          "genie"_key, "ScriptComponent"_key));
}

} // namespace bdg::genie
