// MIT License © 2026 Binary Dice Games
/// @file baked_postfx.cpp
#include "src/baked/baked_postfx.hpp"
#include "src/baked/baked_tree.hpp"

#include <nlohmann/json.hpp>

namespace bdg::genie::baked {

using namespace bdg::bison;
using json = nlohmann::json;

namespace {

constexpr format kPostfxFormat{{'G', 'P', 'F', 'X'}, kPostfxFormatVersion, "post effect"};

std::string str(const json& j, const char* key, const std::string& fallback = {}) {
  auto it = j.find(key);
  return it != j.end() && it->is_string() ? it->get<std::string>() : fallback;
}

std::vector<float> floats(const json& j) {
  std::vector<float> out;
  if (j.is_number()) {
    out.push_back(j.get<float>());
  } else if (j.is_array()) {
    for (const json& v : j)
      if (v.is_number())
        out.push_back(v.get<float>());
  }
  return out;
}

json member(const json& j, const char* key, json fallback) {
  auto it = j.find(key);
  return it != j.end() ? *it : fallback;
}

} // namespace

std::vector<uint8_t> encode_postfx(const postfx_data& data) {
  auto root = node();
  (*root)[key_t{"prelude_version"}] = data.prelude_version;
  (*root)[key_t{"display_name"}] = data.display_name;
  (*root)[key_t{"description"}] = data.description;
  (*root)[key_t{"category"}] = data.category;
  (*root)[key_t{"stage"}] = data.stage;
  (*root)[key_t{"history"}] = data.history;
  (*root)[key_t{"feedback"}] = data.feedback;
  (*root)[key_t{"params"}] = make_list(data.params, [](const postfx_param_record& p) {
    auto n = node();
    (*n)[key_t{"name"}] = p.name;
    (*n)[key_t{"component_count"}] = p.component_count;
    (*n)[key_t{"default_value"}] = p.default_value;
    (*n)[key_t{"display_name"}] = p.display_name;
    (*n)[key_t{"description"}] = p.description;
    (*n)[key_t{"kind"}] = p.kind;
    (*n)[key_t{"has_range"}] = p.has_range;
    (*n)[key_t{"range"}] = std::vector<float>{p.min, p.max};
    (*n)[key_t{"options"}] = make_string_list(p.options);
    return n;
  });
  (*root)[key_t{"textures"}] = make_list(data.textures, [](const postfx_texture_record& t) {
    auto n = node();
    (*n)[key_t{"name"}] = t.name;
    (*n)[key_t{"default"}] = t.default_path;
    (*n)[key_t{"filter"}] = t.filter;
    (*n)[key_t{"wrap"}] = t.wrap;
    (*n)[key_t{"display_name"}] = t.display_name;
    (*n)[key_t{"description"}] = t.description;
    return n;
  });
  (*root)[key_t{"passes"}] = make_list(data.passes, [](const postfx_pass_record& p) {
    auto n = node();
    (*n)[key_t{"name"}] = p.name;
    (*n)[key_t{"viewport_scale"}] = p.viewport_scale;
    (*n)[key_t{"scale"}] = p.scale;
    (*n)[key_t{"format"}] = p.format;
    (*n)[key_t{"inputs"}] = make_string_list(p.inputs);
    (*n)[key_t{"fragment_spv"}] = p.fragment_spv;
    (*n)[key_t{"fragment_glsl"}] = p.fragment_glsl;
    return n;
  });
  (*root)[key_t{"base"}] = data.base;
  std::vector<std::pair<std::string, std::vector<float>>> params(data.param_values.begin(), data.param_values.end());
  (*root)[key_t{"param_values"}] = make_list(params, [](const auto& item) {
    auto n = node();
    (*n)[key_t{"name"}] = item.first;
    (*n)[key_t{"value"}] = item.second;
    return n;
  });
  std::vector<std::pair<std::string, std::string>> textures(data.texture_values.begin(), data.texture_values.end());
  (*root)[key_t{"texture_values"}] = make_list(textures, [](const auto& item) {
    auto n = node();
    (*n)[key_t{"name"}] = item.first;
    (*n)[key_t{"value"}] = item.second;
    return n;
  });
  return write(kPostfxFormat, *root);
}

postfx_data decode_postfx(const uint8_t* bytes, size_t size) {
  return decode(kPostfxFormat, bytes, size, [](const dynamic& root) {
    postfx_data d;
    d.prelude_version = get<int32_t>(root, "prelude_version");
    d.display_name = get<std::string>(root, "display_name");
    d.description = get<std::string>(root, "description");
    d.category = get<std::string>(root, "category");
    d.stage = get<std::string>(root, "stage");
    d.history = get<int32_t>(root, "history");
    d.feedback = get<bool>(root, "feedback");
    read_list(root, "params", [&](const dynamic& n) {
      postfx_param_record p;
      p.name = get<std::string>(n, "name");
      p.component_count = get<int32_t>(n, "component_count");
      p.default_value = get<std::vector<float>>(n, "default_value");
      p.display_name = get<std::string>(n, "display_name");
      p.description = get<std::string>(n, "description");
      p.kind = get<std::string>(n, "kind");
      p.has_range = get<bool>(n, "has_range");
      const auto range = get<std::vector<float>>(n, "range");
      if (range.size() != 2)
        malformed("parameter range");
      p.min = range[0];
      p.max = range[1];
      p.options = read_string_list(n, "options");
      d.params.push_back(std::move(p));
    });
    read_list(root, "textures", [&](const dynamic& n) {
      postfx_texture_record t;
      t.name = get<std::string>(n, "name");
      t.default_path = get<std::string>(n, "default");
      t.filter = get<std::string>(n, "filter");
      t.wrap = get<std::string>(n, "wrap");
      t.display_name = get<std::string>(n, "display_name");
      t.description = get<std::string>(n, "description");
      d.textures.push_back(std::move(t));
    });
    read_list(root, "passes", [&](const dynamic& n) {
      postfx_pass_record p;
      p.name = get<std::string>(n, "name");
      p.viewport_scale = get<bool>(n, "viewport_scale");
      p.scale = get<float>(n, "scale");
      p.format = get<std::string>(n, "format");
      p.inputs = read_string_list(n, "inputs");
      p.fragment_spv = get<std::string>(n, "fragment_spv");
      p.fragment_glsl = get<std::string>(n, "fragment_glsl");
      d.passes.push_back(std::move(p));
    });
    d.base = get<std::string>(root, "base");
    read_list(root, "param_values", [&](const dynamic& n) {
      d.param_values[get<std::string>(n, "name")] = get<std::vector<float>>(n, "value");
    });
    read_list(root, "texture_values", [&](const dynamic& n) {
      d.texture_values[get<std::string>(n, "name")] = get<std::string>(n, "value");
    });
    return d;
  });
}

postfx_data postfx_from_json(const std::string& text) {
  json m;
  try {
    m = json::parse(text);
  } catch (const std::exception& e) {
    throw std::runtime_error(std::string{"invalid JSON ("} + e.what() + ")");
  }
  if (!m.is_object())
    throw std::runtime_error("a post-effect manifest must be a JSON object");
  postfx_data d;
  d.prelude_version = m.value("prelude_version", -1);
  d.display_name = str(m, "display_name");
  d.description = str(m, "description");
  d.category = str(m, "category");
  if (m.contains("base")) {
    d.base = str(m, "base");
    // Named locals: items() refers to its object, so it must outlive the loop.
    const json param_values = member(m, "param_values", json::object());
    const json texture_values = member(m, "texture_values", json::object());
    for (auto& [name, value] : param_values.items())
      d.param_values[name] = floats(value);
    for (auto& [name, value] : texture_values.items())
      if (value.is_string())
        d.texture_values[name] = value.get<std::string>();
    return d;
  }
  if (d.category.empty())
    d.category = "Effects";
  d.stage = str(m, "stage", "Final");
  d.history = m.value("history", 0);
  d.feedback = m.value("feedback", false);
  for (const json& p : member(m, "params", json::array())) {
    postfx_param_record r;
    r.name = str(p, "name");
    r.component_count = p.value("component_count", 1);
    r.default_value = floats(member(p, "default_value", json::array()));
    r.display_name = str(p, "display_name", r.name);
    r.description = str(p, "description");
    r.kind = str(p, "kind", "Float");
    if (p.contains("min") || p.contains("max")) {
      r.has_range = true;
      r.min = p.value("min", 0.0f);
      r.max = p.value("max", 1.0f);
    }
    for (const json& o : member(p, "options", json::array()))
      if (o.is_string())
        r.options.push_back(o.get<std::string>());
    d.params.push_back(std::move(r));
  }
  for (const json& t : member(m, "textures", json::array())) {
    postfx_texture_record r;
    r.name = str(t, "name");
    r.default_path = str(t, "default");
    r.filter = str(t, "filter", "Linear");
    r.wrap = str(t, "wrap", "Clamp");
    r.display_name = str(t, "display_name");
    r.description = str(t, "description");
    d.textures.push_back(std::move(r));
  }
  for (const json& p : member(m, "passes", json::array())) {
    postfx_pass_record r;
    r.name = str(p, "name");
    const json scale = member(p, "scale", json(1.0));
    if (scale.is_string()) {
      r.viewport_scale = scale.get<std::string>() == "viewport";
      r.scale = r.viewport_scale ? 1.0f : -1.0f;  // -1: rejected by the loader
    } else {
      r.scale = scale.is_number() ? scale.get<float>() : -1.0f;
    }
    r.format = str(p, "format", "Auto");
    for (const json& in : member(p, "inputs", json::array()))
      r.inputs.push_back(in.is_string() ? in.get<std::string>() : std::string{});
    r.fragment_spv = str(p, "fragment_spv");
    r.fragment_glsl = str(p, "fragment_glsl");
    d.passes.push_back(std::move(r));
  }
  return d;
}

} // namespace bdg::genie::baked
