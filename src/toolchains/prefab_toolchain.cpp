// MIT License © 2026 Binary Dice Games
/// @file prefab_toolchain.cpp
#include "src/toolchains/prefab_toolchain.hpp"
#include "src/baked/baked_file.hpp"
#include "src/baked/baked_prefab.hpp"

#include <nlohmann/json.hpp>

#include <fstream>
#include <iterator>
#include <memory>
#include <optional>

namespace bdg::genie::toolchains {

namespace {

/// @brief `<source_dir>/<path>`, or nullopt if @p path is absolute or
///        escapes @p source_dir.
std::optional<std::filesystem::path> source_file(
    const std::filesystem::path& source_dir,
    const std::string& path) {
  const auto rel = std::filesystem::path{path}.lexically_normal();
  if (source_dir.empty() || rel.empty() || rel.is_absolute() || *rel.begin() == "..")
    return std::nullopt;
  return source_dir / rel;
}

std::filesystem::path meta_of(const std::filesystem::path& source) {
  return source.parent_path() / (source.stem().string() + ".meta");
}

/// @brief The `"toolchain"` named by the `.meta` at @p meta, or "".
std::string meta_toolchain(const std::filesystem::path& meta) {
  std::ifstream in{meta};
  if (!in)
    return {};
  auto doc = nlohmann::json::parse(in, nullptr, /*allow_exceptions=*/false);
  return doc.is_object() ? doc.value("toolchain", std::string{}) : std::string{};
}

} // namespace

bool prefab_toolchain::process(
    const toolchain_input& input,
    std::vector<std::filesystem::path>& outputs,
    std::string& error) const {
  auto it = input.sources.find("prefab");
  if (it == input.sources.end()) {
    error = "prefab toolchain requires a \"prefab\" source";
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
    bytes = baked::encode_prefab(baked::prefab_document_from_text(text));
  } catch (const std::exception& e) {
    error = it->second.string() + ": " + e.what();
    return false;
  }
  const auto out = input.output_dir / (input.output_name + ".prefab");
  if (!baked::write_file(out, bytes, error))
    return false;
  outputs.push_back(out);
  return true;
}

void register_prefab_toolchain(toolchain_registry& registry) {
  registry.register_toolchain(std::make_shared<prefab_toolchain>());
}

bool save_prefab_source(
    const std::filesystem::path& source_dir,
    const std::string& path,
    const std::string& text,
    std::string& error) {
  const auto source = source_file(source_dir, path);
  if (!source) {
    error = "prefab source path escapes the project: " + path;
    return false;
  }
  std::error_code ec;
  std::filesystem::create_directories(source->parent_path(), ec);
  {
    std::ofstream out(*source, std::ios::binary | std::ios::trunc);
    out << text;
    if (!out) {
      error = "cannot write prefab source " + source->string();
      return false;
    }
  }
  const auto meta = meta_of(*source);
  if (meta_toolchain(meta) == "prefab")
    return true;
  std::ofstream out(meta, std::ios::trunc);
  out << "{\"toolchain\": \"prefab\", \"sources\": [{\"role\": \"prefab\", \"path\": "
      << nlohmann::json(source->filename().generic_string()).dump() << "}]}\n";
  if (!out) {
    error = "cannot write " + meta.string();
    return false;
  }
  return true;
}

void delete_prefab_source(const std::filesystem::path& source_dir, const std::string& path) {
  const auto source = source_file(source_dir, path);
  if (!source)
    return;
  const auto meta = meta_of(*source);
  std::error_code ec;
  if (meta_toolchain(meta) == "prefab")
    std::filesystem::remove(meta, ec);
  std::filesystem::remove(*source, ec);
}

} // namespace bdg::genie::toolchains
