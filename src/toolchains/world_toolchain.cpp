// MIT License © 2026 Binary Dice Games
/// @file world_toolchain.cpp
#include "src/toolchains/world_toolchain.hpp"
#include "src/baked/baked_file.hpp"

#include <fstream>
#include <iterator>
#include <memory>

namespace bdg::genie::toolchains {

bool world_toolchain::process(
    const toolchain_input& input,
    std::vector<std::filesystem::path>& outputs,
    std::string& error) const {
  auto it = input.sources.find("world");
  if (it == input.sources.end()) {
    error = "world toolchain requires a \"world\" source";
    return false;
  }
  std::ifstream file(it->second, std::ios::binary);
  if (!file) {
    error = it->second.string() + ": cannot read";
    return false;
  }
  const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  std::vector<uint8_t> bytes;
  try {
    bytes = encode_world(world_from_json(text));
  } catch (const std::exception& e) {
    error = it->second.string() + ": " + e.what();
    return false;
  }
  const auto out = input.output_dir / (input.output_name + ".world");
  if (!baked::write_file(out, bytes, error))
    return false;
  outputs.push_back(out);
  return true;
}

void register_world_toolchain(toolchain_registry& registry) {
  registry.register_toolchain(std::make_shared<world_toolchain>());
}

} // namespace bdg::genie::toolchains
