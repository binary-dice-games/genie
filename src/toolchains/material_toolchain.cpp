// MIT License © 2026 Binary Dice Games
/// @file material_toolchain.cpp
#include "src/toolchains/material_toolchain.hpp"
#include "src/baked/baked_file.hpp"
#include "src/baked/baked_material.hpp"
#include "src/toolchains/thumbnail.hpp"

#include <fstream>
#include <iterator>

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

  std::ifstream file(source, std::ios::binary);
  std::string text(
      (std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  if (!file || text.empty()) {
    error = "could not read " + source.string();
    return false;
  }

  baked::material_data data;
  try {
    data = baked::material_from_json(text);
  } catch (const std::exception& e) {
    error = source.string() + ": " + e.what();
    return false;
  }

  auto out = input.output_dir / (input.output_name + ".mat");
  if (!baked::write_file(out, baked::encode_material(data), error))
    return false;
  outputs.push_back(out);
  return true;
}

bool material_toolchain::make_thumbnail(const toolchain_input& input, thumbnail_image& out) const {
  auto source_it = input.sources.find("material");
  if (source_it == input.sources.end())
    return false;
  std::ifstream file(source_it->second, std::ios::binary);
  std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  baked::material_data data;
  try {
    data = baked::material_from_json(text);
  } catch (const std::exception&) {
    return false;
  }
  // A swatch can't show a texture or shader (it would be plain white for a
  // textured material): leave no sidecar so the editor renders the preview.
  if (!data.image.empty() || !data.shader_name.empty())
    return false;
  const float color[4] = {data.color[0], data.color[1], data.color[2], data.color[3]};
  render_color_thumbnail(color, out);
  return true;
}

void register_material_toolchain(toolchain_registry& registry) {
  registry.register_toolchain(std::make_shared<material_toolchain>());
}

} // namespace bdg::genie::toolchains
