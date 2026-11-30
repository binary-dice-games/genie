// MIT License © 2026 Binary Dice Games
/// @file font_toolchain.cpp
#include "src/toolchains/font_toolchain.hpp"
#include "src/toolchains/thumbnail.hpp"

#include <array>
#include <fstream>
#include <system_error>

namespace bdg::genie::toolchains {

namespace {

bool has_font_signature(const std::array<unsigned char, 4>& m) {
  auto is = [&](const char* s) {
    return m[0] == static_cast<unsigned char>(s[0]) && m[1] == static_cast<unsigned char>(s[1]) &&
        m[2] == static_cast<unsigned char>(s[2]) && m[3] == static_cast<unsigned char>(s[3]);
  };
  return (m[0] == 0 && m[1] == 1 && m[2] == 0 && m[3] == 0) || is("OTTO") || is("true") || is("typ1") || is("ttcf");
}

} // namespace

bool font_toolchain::process(
    const toolchain_input& input,
    std::vector<std::filesystem::path>& outputs,
    std::string& error) const {
  auto it = input.sources.find("font");
  if (it == input.sources.end()) {
    error = "font toolchain requires a \"font\" source";
    return false;
  }
  const auto& source = it->second;

  std::array<unsigned char, 4> magic{};
  {
    std::ifstream file(source, std::ios::binary);
    file.read(reinterpret_cast<char*>(magic.data()), static_cast<std::streamsize>(magic.size()));
    if (!file || file.gcount() != static_cast<std::streamsize>(magic.size()) || !has_font_signature(magic)) {
      error = source.string() + " is not a TrueType/OpenType font";
      return false;
    }
  }

  auto out = input.output_dir / (input.output_name + source.extension().string());
  std::error_code ec;
  std::filesystem::copy_file(source, out, std::filesystem::copy_options::overwrite_existing, ec);
  if (ec) {
    error = "failed copying to " + out.string() + ": " + ec.message();
    return false;
  }
  outputs.push_back(out);
  return true;
}

bool font_toolchain::make_thumbnail(const toolchain_input& input, thumbnail_image& out) const {
  auto it = input.sources.find("font");
  return it != input.sources.end() && render_text_thumbnail(it->second, "Abc", out);
}

void register_font_toolchain(toolchain_registry& registry) {
  registry.register_toolchain(std::make_shared<font_toolchain>());
}

} // namespace bdg::genie::toolchains
