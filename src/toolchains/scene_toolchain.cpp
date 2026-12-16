// MIT License © 2026 Binary Dice Games
/// @file scene_toolchain.cpp
#include "src/toolchains/scene_toolchain.hpp"
#include "src/baked/baked_file.hpp"
#include "src/baked/baked_scene.hpp"

#include <nlohmann/json.hpp>

#include <fstream>
#include <iterator>
#include <memory>

namespace bdg::genie::toolchains {

namespace {

/// @brief The `"toolchain"` named by the `.meta` at @p meta, or "".
std::string meta_toolchain(const std::filesystem::path& meta) {
  std::ifstream in{meta};
  if (!in)
    return {};
  auto doc = nlohmann::json::parse(in, nullptr, /*allow_exceptions=*/false);
  return doc.is_object() ? doc.value("toolchain", std::string{}) : std::string{};
}

} // namespace

bool scene_toolchain::process(
    const toolchain_input& input,
    std::vector<std::filesystem::path>& outputs,
    std::string& error) const {
  auto it = input.sources.find("scene");
  if (it == input.sources.end()) {
    error = "scene toolchain requires a \"scene\" source";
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
    bytes = baked::encode_scene(baked::scene_document_from_text(text));
  } catch (const std::exception& e) {
    error = it->second.string() + ": " + e.what();
    return false;
  }
  const auto out = input.output_dir / (input.output_name + ".scene");
  if (!baked::write_file(out, bytes, error))
    return false;
  outputs.push_back(out);
  return true;
}

void register_scene_toolchain(toolchain_registry& registry) {
  registry.register_toolchain(std::make_shared<scene_toolchain>());
}

bool save_scene_source(
    const std::filesystem::path& source_dir,
    const std::string& path,
    const std::string& text,
    std::string& error) {
  const auto rel = std::filesystem::path{path}.lexically_normal();
  if (source_dir.empty() || rel.empty() || rel.is_absolute() || *rel.begin() == "..") {
    error = "scene source path escapes the project: " + path;
    return false;
  }
  const auto source = source_dir / rel;
  std::error_code ec;
  std::filesystem::create_directories(source.parent_path(), ec);
  {
    std::ofstream out(source, std::ios::binary | std::ios::trunc);
    out << text;
    if (!out) {
      error = "cannot write scene source " + source.string();
      return false;
    }
  }
  const auto meta = source.parent_path() / (source.stem().string() + ".meta");
  if (meta_toolchain(meta) == "scene")
    return true;
  std::ofstream out(meta, std::ios::binary | std::ios::trunc);
  out << "{\"toolchain\": \"scene\", \"sources\": [{\"role\": \"scene\", \"path\": "
      << nlohmann::json(source.filename().generic_string()).dump() << "}]}\n";
  if (!out) {
    error = "cannot write " + meta.string();
    return false;
  }
  return true;
}

} // namespace bdg::genie::toolchains
