// MIT License © 2026 Binary Dice Games
/// @file material_toolchain.cpp
#include "src/toolchains/material_toolchain.hpp"
#include "src/toolchains/json_write.hpp"
#include "src/toolchains/thumbnail.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <sstream>

namespace bdg::genie::toolchains {

using namespace bdg::bison;

bool material_toolchain::process(
    const toolchain_input& input,
    std::vector<std::filesystem::path>& outputs,
    std::string& error) const {
  auto source_it = input.sources.find("material");
  if (source_it == input.sources.end()) {
    error = "material toolchain requires a \"material\" source";
    return false;
  }
  const auto& source = source_it->second;

  std::ifstream file(source);
  std::string text(
      (std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  if (!file || text.empty()) {
    error = "could not read " + source.string();
    return false;
  }

  dynamic_ptr parsed;
  try {
    parsed = extensions::from_json(text);
  } catch (const std::exception& e) {
    error = source.string() + ": invalid JSON (" + e.what() + ")";
    return false;
  }
  if (!parsed) {
    error = source.string() + ": empty material document";
    return false;
  }

  std::string image, shader;
  if (parsed->findField("image"_key)) {
    const auto* f = parsed->findField<std::string>("image"_key);
    if (!f) {
      error = source.string() + ": \"image\" must be a string";
      return false;
    }
    image = *f;
  }
  if (parsed->findField("shader_name"_key)) {
    const auto* f = parsed->findField<std::string>("shader_name"_key);
    if (!f) {
      error = source.string() + ": \"shader_name\" must be a string";
      return false;
    }
    shader = *f;
  }

  // An all-integer JSON array parses as vector<int32_t>, any float literal
  // makes it vector<float> (see material_asset::load_contents()).
  std::vector<float> color{1.0f, 1.0f, 1.0f, 1.0f};
  if (parsed->findField("color"_key)) {
    if (const auto* f = parsed->findField<std::vector<float>>("color"_key)) {
      color = *f;
    } else if (
        const auto* fi = parsed->findField<std::vector<int32_t>>("color"_key)) {
      color.assign(fi->begin(), fi->end());
    } else {
      error = source.string() + ": \"color\" must be an array of numbers";
      return false;
    }
    bool finite = true;
    for (float c : color)
      finite = finite && std::isfinite(c);
    if (color.size() != 4 || !finite) {
      error = source.string() + ": \"color\" must be four finite numbers";
      return false;
    }
  }

  float emissive = 0.0f;
  if (parsed->findField("emissive"_key)) {
    if (const auto* f = parsed->findField<float>("emissive"_key))
      emissive = *f;
    else if (const auto* fi = parsed->findField<int32_t>("emissive"_key))
      emissive = static_cast<float>(*fi);
    else {
      error = source.string() + ": \"emissive\" must be a number";
      return false;
    }
    if (!std::isfinite(emissive) || emissive < 0.0f || emissive > 1.0f) {
      error = source.string() + ": \"emissive\" must be in [0, 1]";
      return false;
    }
  }

  std::ostringstream oss;
  oss << "{\n  \"image\": " << json_string(image) << ",\n  \"color\": [";
  for (size_t i = 0; i < color.size(); ++i)
    oss << (i ? ", " : "") << std::to_string(color[i]); // always a float literal
  oss << "],\n  \"shader_name\": " << json_string(shader) << ",\n  \"emissive\": " << std::to_string(emissive)
      << "\n}\n";

  auto out = input.output_dir / (input.output_name + ".mat");
  std::ofstream out_file(out, std::ios::binary | std::ios::trunc);
  out_file << oss.str();
  if (!out_file) {
    error = "failed writing " + out.string();
    return false;
  }
  outputs.push_back(out);
  return true;
}

bool material_toolchain::make_thumbnail(const toolchain_input& input, thumbnail_image& out) const {
  auto source_it = input.sources.find("material");
  if (source_it == input.sources.end())
    return false;
  std::ifstream file(source_it->second);
  std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  dynamic_ptr parsed;
  try {
    parsed = extensions::from_json(text);
  } catch (const std::exception&) {
    return false;
  }
  if (!parsed)
    return false;

  // Same two array shapes process() accepts; anything else (already rejected
  // by process()) falls back to white.
  float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
  if (const auto* f = parsed->findField<std::vector<float>>("color"_key)) {
    if (f->size() == 4)
      std::copy(f->begin(), f->end(), color);
  } else if (const auto* fi = parsed->findField<std::vector<int32_t>>("color"_key)) {
    if (fi->size() == 4)
      for (size_t i = 0; i < 4; ++i)
        color[i] = static_cast<float>((*fi)[i]);
  }
  render_color_thumbnail(color, out);
  return true;
}

void register_material_toolchain(toolchain_registry& registry) {
  registry.register_toolchain(std::make_shared<material_toolchain>());
}

} // namespace bdg::genie::toolchains
