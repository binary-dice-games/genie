// MIT License © 2026 Binary Dice Games
/// @file copy_toolchain.cpp
#include "src/toolchains/copy_toolchain.hpp"

#include <memory>
#include <system_error>

namespace bdg::genie::toolchains {

bool copy_toolchain::process(
    const toolchain_input& input,
    std::vector<std::filesystem::path>& outputs,
    std::string& error) const {
  auto it = input.sources.find("file");
  if (it == input.sources.end()) {
    error = "copy toolchain requires a \"file\" source";
    return false;
  }
  const auto& source = it->second;
  std::error_code ec;
  if (!std::filesystem::is_regular_file(source, ec) || ec) {
    error = "copy toolchain's \"file\" source must be a regular file: " + source.string();
    return false;
  }
  auto out = input.output_dir / (input.output_name + source.extension().string());
  std::filesystem::copy_file(source, out, std::filesystem::copy_options::overwrite_existing, ec);
  if (ec) {
    error = "failed copying to " + out.string() + ": " + ec.message();
    return false;
  }
  outputs.push_back(out);
  return true;
}

void register_copy_toolchain(toolchain_registry& registry) {
  registry.register_toolchain(std::make_shared<copy_toolchain>());
}

} // namespace bdg::genie::toolchains
