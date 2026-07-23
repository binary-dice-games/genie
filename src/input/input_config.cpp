// MIT License © 2026 Binary Dice Games
/// @file input_config.cpp
/// @brief Implements parse_action_map()/parse_action_maps_json()/
///        parse_action_maps_yaml() -- pure parsing/validation, no file I/O.
#include "src/input/input_config.hpp"

#include "src/input/input_controls.hpp"

#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// @brief Parse one `bindings[i]` entry into an `input_binding`.
/// @param context  Human-readable "action 'X' in map 'Y'" prefix, reused
///                  across every error this action's parsing can throw.
dynamic_ptr parse_binding(const dynamic& raw, const std::string& context, std::size_t index) {
  std::string device_str = raw.get_as<std::string>("device"_key, std::string{"keyboard"});
  if (!input_controls::is_valid_device(device_str))
    throw std::runtime_error(
        "genie::input_manager: " + context + ": bindings[" + std::to_string(index) + "] has unknown \"device\" '" +
        device_str + "' (expected \"keyboard\", \"mouse\", or \"gamepad\")");

  auto* control_f = raw.findField<std::string>("control"_key);
  if (!control_f || control_f->empty())
    throw std::runtime_error(
        "genie::input_manager: " + context + ": bindings[" + std::to_string(index) +
        "] missing required non-empty \"control\" field");
  const std::string& control_str = *control_f;
  if (!input_controls::is_valid_control(device_str, control_str))
    throw std::runtime_error(
        "genie::input_manager: " + context + ": bindings[" + std::to_string(index) + "] has unknown \"control\" '" +
        control_str + "' for device '" + device_str + "'");

  std::string axis_role_str = raw.get_as<std::string>("axis_role"_key, std::string{"none"});
  if (!input_controls::is_valid_axis_role(axis_role_str))
    throw std::runtime_error(
        "genie::input_manager: " + context + ": bindings[" + std::to_string(index) +
        "] has unknown \"axis_role\" '" + axis_role_str + "'");

  float scale = raw.get_as<float>("scale"_key, 1.0f);

  auto binding = dynamic::instantiate<input_binding>("genie"_key, "InputBinding"_key);
  (*binding)["device"_key] = key_t{device_str};
  (*binding)["control"_key] = key_t{control_str};
  (*binding)["axis_role"_key] = key_t{axis_role_str};
  (*binding)["scale"_key] = scale;
  return binding;
}

/// @brief Parse one `actions[i]` entry into an `input_action`.
/// @param map_name  The owning map's name, for error-message context.
dynamic_ptr parse_action(const dynamic& raw, const std::string& map_name) {
  auto* name_f = raw.findField<std::string>("name"_key);
  if (!name_f || name_f->empty())
    throw std::runtime_error(
        "genie::input_manager: action map '" + map_name +
        "': an action is missing required non-empty \"name\" field");
  std::string action_name = *name_f;
  std::string context = "action '" + action_name + "' in map '" + map_name + "'";

  std::string kind_str = raw.get_as<std::string>("kind"_key, std::string{"button"});
  if (!input_controls::is_valid_action_kind(kind_str))
    throw std::runtime_error(
        "genie::input_manager: " + context + " has unknown \"kind\" '" + kind_str +
        "' (expected \"button\", \"axis1d\", or \"axis2d\")");

  auto action = dynamic::instantiate<input_action>("genie"_key, "InputAction"_key);
  (*action)["name"_key] = action_name;
  (*action)["kind"_key] = key_t{kind_str};
  (*action)["deadzone"_key] = raw.get_as<float>("deadzone"_key, 0.15f);

  if (auto* bindings_f = raw.findField<dynamic_ptr>("bindings"_key); bindings_f && *bindings_f) {
    const dynamic& bindings_arr = **bindings_f;
    for (std::size_t i = 0; i < bindings_arr.size(); ++i) {
      const field& entry = bindings_arr[i];
      if (!entry.is<dynamic_ptr>() || !entry.as<dynamic_ptr>())
        throw std::runtime_error(
            "genie::input_manager: " + context + ": bindings[" + std::to_string(i) + "] is not an object");
      action->add_binding(key_t{static_cast<hash_t>(i)}, parse_binding(*entry.as<dynamic_ptr>(), context, i));
    }
  }

  if (auto* channels_f = raw.findField<dynamic_ptr>("channels"_key); channels_f && *channels_f) {
    const dynamic& channels_arr = **channels_f;
    for (std::size_t i = 0; i < channels_arr.size(); ++i) {
      const field& entry = channels_arr[i];
      if (!entry.is<std::string>() || entry.as<std::string>().empty())
        throw std::runtime_error(
            "genie::input_manager: " + context + ": channels[" + std::to_string(i) +
            "] must be a non-empty string");
      action->add_channel(key_t{entry.as<std::string>()});
    }
  }

  return action;
}

/// @brief Shared "extract and parse the \"action_maps\" array" tail for
///        `parse_action_maps_json()`/`parse_action_maps_yaml()`, once each
///        has produced @p root via its own `extensions::from_*()` call.
std::vector<input_action_map_ptr> parse_root(const dynamic_ptr& root, const char* format) {
  if (!root)
    throw std::runtime_error(std::string("genie::input_manager: failed to parse ") + format +
                              ": empty or invalid document");

  auto* maps_f = root->findField<dynamic_ptr>("action_maps"_key);
  if (!maps_f || !*maps_f)
    throw std::runtime_error("genie::input_manager: root object must have an \"action_maps\" array");

  std::vector<input_action_map_ptr> result;
  const dynamic& maps_arr = **maps_f;
  result.reserve(maps_arr.size());
  for (std::size_t i = 0; i < maps_arr.size(); ++i) {
    const field& entry = maps_arr[i];
    if (!entry.is<dynamic_ptr>() || !entry.as<dynamic_ptr>())
      throw std::runtime_error("genie::input_manager: action_maps[" + std::to_string(i) + "] is not an object");
    result.push_back(parse_action_map(*entry.as<dynamic_ptr>()));
  }
  return result;
}

} // namespace

input_action_map_ptr parse_action_map(const dynamic& raw) {
  auto* name_f = raw.findField<std::string>("name"_key);
  if (!name_f || name_f->empty())
    throw std::runtime_error("genie::input_manager: action map missing required non-empty \"name\" field");
  std::string map_name = *name_f;

  auto map = dynamic::instantiate<input_action_map>("genie"_key, "InputActionMap"_key);
  (*map)["name"_key] = map_name;

  if (auto* actions_f = raw.findField<dynamic_ptr>("actions"_key); actions_f && *actions_f) {
    const dynamic& actions_arr = **actions_f;
    for (std::size_t i = 0; i < actions_arr.size(); ++i) {
      const field& entry = actions_arr[i];
      if (!entry.is<dynamic_ptr>() || !entry.as<dynamic_ptr>())
        throw std::runtime_error(
            "genie::input_manager: action map '" + map_name + "': actions[" + std::to_string(i) +
            "] is not an object");
      map->add_action(parse_action(*entry.as<dynamic_ptr>(), map_name));
    }
  }

  return map;
}

std::vector<input_action_map_ptr> parse_action_maps_json(const std::string& json_text) {
  dynamic_ptr root;
  try {
    root = extensions::from_json(json_text);
  } catch (const std::exception& e) {
    throw std::runtime_error(std::string("genie::input_manager: failed to parse JSON: ") + e.what());
  }
  return parse_root(root, "JSON");
}

std::vector<input_action_map_ptr> parse_action_maps_yaml(const std::string& yaml_text) {
  dynamic_ptr root;
  try {
    root = extensions::from_yaml(yaml_text);
  } catch (const std::exception& e) {
    throw std::runtime_error(std::string("genie::input_manager: failed to parse YAML: ") + e.what());
  }
  return parse_root(root, "YAML");
}

} // namespace bdg::genie
