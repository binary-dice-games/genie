// MIT License © 2026 Binary Dice Games
/// @file baked_material.cpp
#include "src/baked/baked_material.hpp"
#include "src/baked/baked_tree.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <stdexcept>

namespace bdg::genie::baked {

using namespace bdg::bison;
using json = nlohmann::ordered_json;

namespace {

constexpr format kMaterialFormat{{'G', 'M', 'A', 'T'}, kMaterialFormatVersion, "material"};

} // namespace

material_data material_from_json(const std::string& text) {
  json doc;
  try {
    doc = json::parse(text);
  } catch (const std::exception& e) {
    throw std::runtime_error(std::string{"invalid JSON ("} + e.what() + ")");
  }
  if (!doc.is_object())
    throw std::runtime_error("a material must be a JSON object");
  material_data data;
  if (doc.contains("image")) {
    if (!doc["image"].is_string())
      throw std::runtime_error("\"image\" must be a string");
    data.image = doc["image"].get<std::string>();
  }
  if (doc.contains("shader_name")) {
    if (!doc["shader_name"].is_string())
      throw std::runtime_error("\"shader_name\" must be a string");
    data.shader_name = doc["shader_name"].get<std::string>();
  }
  if (doc.contains("color")) {
    const auto& c = doc["color"];
    if (!c.is_array())
      throw std::runtime_error("\"color\" must be an array of numbers");
    bool ok = c.size() == 4;
    for (size_t i = 0; ok && i < 4; ++i) {
      ok = c[i].is_number() && std::isfinite(c[i].get<double>());
      if (ok)
        data.color[i] = c[i].get<float>();
    }
    if (!ok)
      throw std::runtime_error("\"color\" must be four finite numbers");
  }
  if (doc.contains("emissive")) {
    if (!doc["emissive"].is_number())
      throw std::runtime_error("\"emissive\" must be a number");
    data.emissive = doc["emissive"].get<float>();
    if (!std::isfinite(data.emissive) || data.emissive < 0.0f || data.emissive > 1.0f)
      throw std::runtime_error("\"emissive\" must be in [0, 1]");
  }
  return data;
}

std::string material_to_json(const material_data& data) {
  json doc;
  doc["image"] = data.image;
  doc["color"] = json::array({data.color[0], data.color[1], data.color[2], data.color[3]});
  doc["shader_name"] = data.shader_name;
  doc["emissive"] = data.emissive;
  return doc.dump(2) + "\n";
}

std::vector<uint8_t> encode_material(const material_data& data) {
  auto root = node();
  (*root)[key_t{"image"}] = data.image;
  (*root)[key_t{"color"}] = std::vector<float>(data.color.begin(), data.color.end());
  (*root)[key_t{"shader_name"}] = data.shader_name;
  (*root)[key_t{"emissive"}] = data.emissive;
  return write(kMaterialFormat, *root);
}

material_data decode_material(const uint8_t* bytes, size_t size) {
  return decode(kMaterialFormat, bytes, size, [](const dynamic& root) {
    material_data data;
    data.image = get<std::string>(root, "image");
    const auto color = get<std::vector<float>>(root, "color");
    if (color.size() != 4)
      malformed("color");
    for (size_t i = 0; i < 4; ++i)
      data.color[i] = color[i];
    data.shader_name = get<std::string>(root, "shader_name");
    data.emissive = get<float>(root, "emissive");
    return data;
  });
}

} // namespace bdg::genie::baked
