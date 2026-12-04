// MIT License © 2026 Binary Dice Games
/// @file input_map_toolchain.cpp
#include "src/toolchains/input_map_toolchain.hpp"
#include "src/baked/baked_file.hpp"
#include "src/baked/baked_input_map.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <memory>

namespace bdg::genie::toolchains {

bool input_map_toolchain::process(
    const toolchain_input& input,
    std::vector<std::filesystem::path>& outputs,
    std::string& error) const {
  auto it = input.sources.find("input_map");
  if (it == input.sources.end()) {
    error = "input_map toolchain requires an \"input_map\" source";
    return false;
  }
  const auto& source = it->second;
  std::ifstream file(source, std::ios::binary);
  if (!file) {
    error = source.string() + ": cannot read";
    return false;
  }
  const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  std::string ext = source.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

  std::vector<baked::input_map_record> maps;
  try {
    if (ext == ".json")
      maps = baked::input_maps_from_json(text);
    else if (ext == ".yaml" || ext == ".yml")
      maps = baked::input_maps_from_yaml(text);
    else
      throw std::runtime_error("unrecognized extension (expected .json/.yaml/.yml)");
  } catch (const std::exception& e) {
    error = source.string() + ": " + e.what();
    return false;
  }

  const auto out = input.output_dir / (input.output_name + ".inputmap");
  if (!baked::write_file(out, baked::encode_input_maps(maps), error))
    return false;
  outputs.push_back(out);
  return true;
}

void register_input_map_toolchain(toolchain_registry& registry) {
  registry.register_toolchain(std::make_shared<input_map_toolchain>());
}

} // namespace bdg::genie::toolchains
