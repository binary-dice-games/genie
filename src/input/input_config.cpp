// MIT License © 2026 Binary Dice Games
/// @file input_config.cpp
/// @brief Builds input_action_map objects from validated input-map records.
#include "src/input/input_config.hpp"

namespace bdg::genie {

using namespace bdg::bison;

namespace {

std::vector<input_action_map_ptr> build_all(const std::vector<baked::input_map_record>& records) {
  std::vector<input_action_map_ptr> maps;
  maps.reserve(records.size());
  for (const auto& r : records)
    maps.push_back(build_action_map(r));
  return maps;
}

} // namespace

input_action_map_ptr build_action_map(const baked::input_map_record& record) {
  auto map = dynamic::instantiate<input_action_map>("genie"_key, "InputActionMap"_key);
  (*map)["name"_key] = record.name;
  for (const auto& a : record.actions) {
    auto action = dynamic::instantiate<input_action>("genie"_key, "InputAction"_key);
    (*action)["name"_key] = a.name;
    (*action)["kind"_key] = key_t{a.kind};
    (*action)["deadzone"_key] = a.deadzone;
    for (size_t i = 0; i < a.bindings.size(); ++i) {
      const auto& b = a.bindings[i];
      auto binding = dynamic::instantiate<input_binding>("genie"_key, "InputBinding"_key);
      (*binding)["device"_key] = key_t{b.device};
      (*binding)["control"_key] = key_t{b.control};
      (*binding)["axis_role"_key] = key_t{b.axis_role};
      (*binding)["scale"_key] = b.scale;
      (*binding)["scheme"_key] = b.scheme;
      action->add_binding(key_t{static_cast<hash_t>(i)}, binding);
    }
    for (const auto& channel : a.channels) {
      register_key_name(hash(channel.c_str()), channel); // scripts read event['channel']
      action->add_channel(key_t{channel});
    }
    map->add_action(action);
  }
  return map;
}

std::vector<input_action_map_ptr> parse_action_maps_json(const std::string& json_text) {
  return build_all(baked::input_maps_from_json(json_text));
}

std::vector<input_action_map_ptr> parse_action_maps_yaml(const std::string& yaml_text) {
  return build_all(baked::input_maps_from_yaml(yaml_text));
}

std::vector<input_action_map_ptr> load_baked_action_maps(const uint8_t* bytes, size_t size) {
  return build_all(baked::decode_input_maps(bytes, size));
}

} // namespace bdg::genie
