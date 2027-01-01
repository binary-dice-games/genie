// MIT License © 2026 Binary Dice Games
/// @file baked_input_map.cpp
#include "src/baked/baked_input_map.hpp"
#include "src/baked/baked_tree.hpp"
#include "src/input/input_controls.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <stdexcept>

namespace bdg::genie::baked {

using namespace bdg::bison;

namespace {

constexpr format kInputMapFormat{{'G', 'I', 'N', 'P'}, kInputMapFormatVersion, "input map"};

[[noreturn]] void fail(const std::string& what) {
  throw std::runtime_error("genie::input_manager: " + what);
}

input_binding_record parse_binding(const dynamic& raw, const std::string& context, std::size_t index) {
  const std::string at = context + ": bindings[" + std::to_string(index) + "]";
  input_binding_record b;
  b.device = raw.get_as<std::string>("device"_key, std::string{"keyboard"});
  if (!input_controls::is_valid_device(b.device))
    fail(at + " has unknown \"device\" '" + b.device + "' (expected \"keyboard\", \"mouse\", or \"gamepad\")");
  const auto* control = raw.findField<std::string>("control"_key);
  if (!control || control->empty())
    fail(at + " missing required non-empty \"control\" field");
  b.control = *control;
  if (!input_controls::is_valid_control(b.device, b.control))
    fail(at + " has unknown \"control\" '" + b.control + "' for device '" + b.device + "'");
  b.axis_role = raw.get_as<std::string>("axis_role"_key, std::string{"none"});
  if (!input_controls::is_valid_axis_role(b.axis_role))
    fail(at + " has unknown \"axis_role\" '" + b.axis_role + "'");
  b.scale = raw.get_as<float>("scale"_key, 1.0f);
  b.scheme = raw.get_as<std::string>("scheme"_key, std::string{});
  if (!b.scheme.empty() && b.device != "keyboard" && b.device != "mouse")
    fail(at + " has a \"scheme\", which only keyboard and mouse bindings take");
  return b;
}

input_action_record parse_action(const dynamic& raw, const std::string& map_name) {
  const auto* name = raw.findField<std::string>("name"_key);
  if (!name || name->empty())
    fail("action map '" + map_name + "': an action is missing required non-empty \"name\" field");
  input_action_record a;
  a.name = *name;
  const std::string context = "action '" + a.name + "' in map '" + map_name + "'";
  a.kind = raw.get_as<std::string>("kind"_key, std::string{"button"});
  if (!input_controls::is_valid_action_kind(a.kind))
    fail(context + " has unknown \"kind\" '" + a.kind + "' (expected \"button\", \"axis1d\", or \"axis2d\")");
  a.deadzone = raw.get_as<float>("deadzone"_key, 0.15f);
  if (const auto* bindings = raw.findField<dynamic_ptr>("bindings"_key); bindings && *bindings) {
    for (std::size_t i = 0; i < (*bindings)->size(); ++i) {
      const field& entry = (**bindings)[i];
      if (!entry.is<dynamic_ptr>() || !entry.as<dynamic_ptr>())
        fail(context + ": bindings[" + std::to_string(i) + "] is not an object");
      a.bindings.push_back(parse_binding(*entry.as<dynamic_ptr>(), context, i));
    }
  }
  if (const auto* channels = raw.findField<dynamic_ptr>("channels"_key); channels && *channels) {
    for (std::size_t i = 0; i < (*channels)->size(); ++i) {
      const field& entry = (**channels)[i];
      if (!entry.is<std::string>() || entry.as<std::string>().empty())
        fail(context + ": channels[" + std::to_string(i) + "] must be a non-empty string");
      a.channels.push_back(entry.as<std::string>());
    }
  }
  return a;
}

std::vector<input_map_record> parse_root(const dynamic_ptr& root, const char* format_name) {
  if (!root)
    fail(std::string("failed to parse ") + format_name + ": empty or invalid document");
  const auto* maps = root->findField<dynamic_ptr>("action_maps"_key);
  if (!maps || !*maps)
    fail("root object must have an \"action_maps\" array");
  std::vector<input_map_record> result;
  for (std::size_t i = 0; i < (*maps)->size(); ++i) {
    const field& entry = (**maps)[i];
    if (!entry.is<dynamic_ptr>() || !entry.as<dynamic_ptr>())
      fail("action_maps[" + std::to_string(i) + "] is not an object");
    result.push_back(input_map_from_dynamic(*entry.as<dynamic_ptr>()));
  }
  return result;
}

} // namespace

input_map_record input_map_from_dynamic(const dynamic& raw) {
  const auto* name = raw.findField<std::string>("name"_key);
  if (!name || name->empty())
    fail("action map missing required non-empty \"name\" field");
  input_map_record map;
  map.name = *name;
  if (const auto* actions = raw.findField<dynamic_ptr>("actions"_key); actions && *actions) {
    for (std::size_t i = 0; i < (*actions)->size(); ++i) {
      const field& entry = (**actions)[i];
      if (!entry.is<dynamic_ptr>() || !entry.as<dynamic_ptr>())
        fail("action map '" + map.name + "': actions[" + std::to_string(i) + "] is not an object");
      map.actions.push_back(parse_action(*entry.as<dynamic_ptr>(), map.name));
    }
  }
  return map;
}

std::vector<input_map_record> input_maps_from_json(const std::string& text) {
  dynamic_ptr root;
  try {
    root = extensions::from_json(text);
  } catch (const std::exception& e) {
    fail(std::string("failed to parse JSON: ") + e.what());
  }
  return parse_root(root, "JSON");
}

std::vector<input_map_record> input_maps_from_yaml(const std::string& text) {
  dynamic_ptr root;
  try {
    root = extensions::from_yaml(text);
  } catch (const std::exception& e) {
    fail(std::string("failed to parse YAML: ") + e.what());
  }
  return parse_root(root, "YAML");
}

std::string input_maps_to_json(const std::vector<input_map_record>& maps) {
  using json = nlohmann::ordered_json;
  // Six decimals, so that 0.2f is written as 0.2 and not 0.20000000298.
  const auto number = [](float v) { return std::round(static_cast<double>(v) * 1e6) / 1e6; };
  json out_maps = json::array();
  for (const auto& m : maps) {
    json actions = json::array();
    for (const auto& a : m.actions) {
      json bindings = json::array();
      for (const auto& b : a.bindings) {
        json binding{{"device", b.device}, {"control", b.control}};
        if (b.axis_role != "none")
          binding["axis_role"] = b.axis_role;
        if (b.scale != 1.0f)
          binding["scale"] = number(b.scale);
        if (!b.scheme.empty())
          binding["scheme"] = b.scheme;
        bindings.push_back(std::move(binding));
      }
      actions.push_back(json{{"name", a.name}, {"kind", a.kind}, {"deadzone", number(a.deadzone)},
          {"channels", a.channels}, {"bindings", std::move(bindings)}});
    }
    out_maps.push_back(json{{"name", m.name}, {"actions", std::move(actions)}});
  }
  json root;
  root["action_maps"] = std::move(out_maps);
  return root.dump(2) + "\n";
}

std::vector<uint8_t> encode_input_maps(const std::vector<input_map_record>& maps) {
  auto root = node();
  (*root)[key_t{"maps"}] = make_list(maps, [](const input_map_record& m) {
    auto n = node();
    (*n)[key_t{"name"}] = m.name;
    (*n)[key_t{"actions"}] = make_list(m.actions, [](const input_action_record& a) {
      auto an = node();
      (*an)[key_t{"name"}] = a.name;
      (*an)[key_t{"kind"}] = a.kind;
      (*an)[key_t{"deadzone"}] = a.deadzone;
      (*an)[key_t{"channels"}] = make_string_list(a.channels);
      (*an)[key_t{"bindings"}] = make_list(a.bindings, [](const input_binding_record& b) {
        auto bn = node();
        (*bn)[key_t{"device"}] = b.device;
        (*bn)[key_t{"control"}] = b.control;
        (*bn)[key_t{"axis_role"}] = b.axis_role;
        (*bn)[key_t{"scale"}] = b.scale;
        (*bn)[key_t{"scheme"}] = b.scheme;
        return bn;
      });
      return an;
    });
    return n;
  });
  return write(kInputMapFormat, *root);
}

std::vector<input_map_record> decode_input_maps(const uint8_t* bytes, size_t size) {
  return decode(kInputMapFormat, bytes, size, [](const dynamic& root) {
    std::vector<input_map_record> maps;
    read_list(root, "maps", [&](const dynamic& n) {
      input_map_record m;
      m.name = get<std::string>(n, "name");
      read_list(n, "actions", [&](const dynamic& an) {
        input_action_record a;
        a.name = get<std::string>(an, "name");
        a.kind = get<std::string>(an, "kind");
        a.deadzone = get<float>(an, "deadzone");
        a.channels = read_string_list(an, "channels");
        read_list(an, "bindings", [&](const dynamic& bn) {
          input_binding_record b;
          b.device = get<std::string>(bn, "device");
          b.control = get<std::string>(bn, "control");
          b.axis_role = get<std::string>(bn, "axis_role");
          b.scale = get<float>(bn, "scale");
          b.scheme = get<std::string>(bn, "scheme");
          a.bindings.push_back(std::move(b));
        });
        m.actions.push_back(std::move(a));
      });
      maps.push_back(std::move(m));
    });
    return maps;
  });
}

} // namespace bdg::genie::baked
