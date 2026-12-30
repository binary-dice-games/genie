// MIT License © 2026 Binary Dice Games
/// @file baked_shader.cpp
#include "src/baked/baked_shader.hpp"
#include "src/baked/baked_tree.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <set>
#include <stdexcept>

namespace bdg::genie::baked {

using namespace bdg::bison;
using json = nlohmann::json;

namespace {

constexpr format kShaderFormat{{'G', 'S', 'H', 'D'}, kShaderFormatVersion, "shader"};

} // namespace

const std::vector<std::string>& shader_param_usages() {
  static const std::vector<std::string> names{"Custom", "Time", "CameraPosition", "ViewportSize",
      "PrimaryLightPosition", "PrimaryLightColor", "PrimaryLightIntensity", "ImageRect"};
  return names;
}

void validate_shader(const shader_data& data) {
  if (data.fragment_spv.empty())
    throw std::runtime_error("no fragment SPIR-V");
  std::set<std::string> names;
  for (const auto& p : data.params) {
    if (p.name.empty())
      throw std::runtime_error("a shader parameter has no name");
    if (!names.insert(p.name).second)
      throw std::runtime_error("duplicate shader parameter \"" + p.name + "\"");
    if (p.component_count < 1 || p.component_count > 4)
      throw std::runtime_error("parameter \"" + p.name + "\": component_count must be 1-4");
    if (!p.default_value.empty() && p.default_value.size() != static_cast<size_t>(p.component_count))
      throw std::runtime_error("parameter \"" + p.name + "\": default_value must have component_count values");
    const auto& usages = shader_param_usages();
    if (std::find(usages.begin(), usages.end(), p.usage) == usages.end())
      throw std::runtime_error("parameter \"" + p.name + "\": unknown usage \"" + p.usage + "\"");
  }
  std::set<std::string> textures;
  for (const auto& t : data.textures) {
    if (t.empty())
      throw std::runtime_error("a shader texture has no name");
    if (!textures.insert(t).second)
      throw std::runtime_error("duplicate shader texture \"" + t + "\"");
  }
}

std::vector<uint8_t> encode_shader(const shader_data& data) {
  auto root = node();
  (*root)[key_t{"fragment_spv"}] = data.fragment_spv;
  (*root)[key_t{"params"}] = make_list(data.params, [](const shader_param_record& p) {
    auto n = node();
    (*n)[key_t{"name"}] = p.name;
    (*n)[key_t{"component_count"}] = p.component_count;
    (*n)[key_t{"default_value"}] = p.default_value;
    (*n)[key_t{"usage"}] = p.usage;
    return n;
  });
  (*root)[key_t{"textures"}] = make_string_list(data.textures);
  (*root)[key_t{"fragment_glsl"}] = data.fragment_glsl;
  (*root)[key_t{"prelude_version"}] = data.prelude_version;
  return write(kShaderFormat, *root);
}

shader_data decode_shader(const uint8_t* bytes, size_t size) {
  return decode(kShaderFormat, bytes, size, [](const dynamic& root) {
    shader_data data;
    data.fragment_spv = get<std::string>(root, "fragment_spv");
    read_list(root, "params", [&](const dynamic& n) {
      shader_param_record p;
      p.name = get<std::string>(n, "name");
      p.component_count = get<int32_t>(n, "component_count");
      p.default_value = get<std::vector<float>>(n, "default_value");
      p.usage = get<std::string>(n, "usage");
      data.params.push_back(std::move(p));
    });
    data.textures = read_string_list(root, "textures");
    data.fragment_glsl = get<std::string>(root, "fragment_glsl");
    data.prelude_version = get<int32_t>(root, "prelude_version");
    return data;
  });
}

shader_data shader_from_json(const std::string& text) {
  json doc;
  try {
    doc = json::parse(text);
  } catch (const std::exception& e) {
    throw std::runtime_error(std::string{"invalid JSON ("} + e.what() + ")");
  }
  if (!doc.is_object())
    throw std::runtime_error("a shader manifest must be a JSON object");
  shader_data data;
  data.fragment_spv = doc.value("fragment_spv", std::string{});
  data.fragment_glsl = doc.value("fragment_glsl", std::string{});
  data.prelude_version = doc.value("prelude_version", 0);
  if (auto params = doc.find("params"); params != doc.end() && params->is_array()) {
    for (const auto& e : *params) {
      if (!e.is_object())
        continue;
      shader_param_record p;
      p.name = e.value("name", std::string{});
      p.component_count = e.value("component_count", 1);
      if (auto d = e.find("default_value"); d != e.end() && d->is_array())
        for (const auto& v : *d)
          if (v.is_number())
            p.default_value.push_back(v.get<float>());
      p.usage = e.value("usage", std::string{"Custom"});
      data.params.push_back(std::move(p));
    }
  }
  if (auto textures = doc.find("textures"); textures != doc.end() && textures->is_array())
    for (const auto& e : *textures)
      if (e.is_object())
        data.textures.push_back(e.value("name", std::string{}));
  return data;
}

} // namespace bdg::genie::baked
