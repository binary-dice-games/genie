// MIT License © 2026 Binary Dice Games
/// @file animation_toolchain.cpp
#include "src/toolchains/animation_toolchain.hpp"

#include <fstream>
#include <iterator>
#include <memory>

namespace bdg::genie::toolchains {

bool animation_toolchain::process(
    const toolchain_input& input,
    std::vector<std::filesystem::path>& outputs,
    std::string& error) const {
  auto it = input.sources.find("animation");
  if (it == input.sources.end()) {
    error = "animation toolchain requires an \"animation\" source";
    return false;
  }
  std::ifstream file(it->second, std::ios::binary);
  if (!file) {
    error = it->second.string() + ": cannot read";
    return false;
  }
  const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  const auto out = input.output_dir / (input.output_name + ".anim");
  try {
    const std::vector<uint8_t> bytes = animation_to_binary(animation_from_json(text));
    std::ofstream baked(out, std::ios::binary | std::ios::trunc);
    baked.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!baked) {
      error = "failed writing " + out.string();
      return false;
    }
  } catch (const std::runtime_error& e) {
    error = it->second.string() + ": " + e.what();
    return false;
  }
  outputs.push_back(out);
  return true;
}

void register_animation_toolchain(toolchain_registry& registry) {
  registry.register_toolchain(std::make_shared<animation_toolchain>());
}

} // namespace bdg::genie::toolchains
