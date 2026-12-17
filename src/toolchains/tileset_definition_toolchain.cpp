// MIT License © 2026 Binary Dice Games
/// @file tileset_definition_toolchain.cpp
#include "src/toolchains/tileset_definition_toolchain.hpp"
#include "src/baked/baked_file.hpp"
#include "src/toolchains/rebake.hpp"

#include <nlohmann/json.hpp>

#include <fstream>
#include <iterator>
#include <memory>
#include <system_error>

namespace bdg::genie::toolchains {

namespace {

using json = nlohmann::ordered_json;

bool write_text(const std::filesystem::path& path, const std::string& text, std::string& error) {
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << text;
  if (!out) {
    error = "cannot write " + path.string();
    return false;
  }
  return true;
}

} // namespace

bool tileset_definition_toolchain::process(
    const toolchain_input& input,
    std::vector<std::filesystem::path>& outputs,
    std::string& error) const {
  auto it = input.sources.find("definition");
  if (it == input.sources.end()) {
    error = "tileset_definition toolchain requires a \"definition\" source";
    return false;
  }
  std::ifstream file(it->second, std::ios::binary);
  if (!file) {
    error = it->second.string() + ": cannot read";
    return false;
  }
  const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  tileset_definition def;
  std::string parse_error;
  if (!parse_tileset(text, def, parse_error)) {
    error = it->second.string() + ": " + parse_error;
    return false;
  }
  const auto out = input.output_dir / (input.output_name + ".tileset");
  if (!baked::write_file(out, baked::encode_tileset(def), error))
    return false;
  outputs.push_back(out);
  return true;
}

void register_tileset_definition_toolchain(toolchain_registry& registry) {
  registry.register_toolchain(std::make_shared<tileset_definition_toolchain>());
}

bool save_tileset_source(
    const tileset_definition& def,
    const std::filesystem::path& source_dir,
    const std::filesystem::path& output_dir,
    const std::string& path,
    std::string& error) {
  const std::filesystem::path rel{path};
  const auto folder = source_dir / rel.parent_path();
  const std::string stem = rel.stem().string();
  const auto source = folder / (stem + ".tileset.json");
  const auto meta = folder / (stem + ".meta");
  if (!write_text(source, serialize_tileset(def), error))
    return false;

  json old_meta;
  if (std::ifstream in{meta}) {
    old_meta = json::parse(in, nullptr, /*allow_exceptions=*/false);
    if (old_meta.is_discarded())
      old_meta = json{};
  }
  if (!old_meta.is_object())
    old_meta = json::object(); // no .meta yet (a baked-only tileset)
  if (old_meta.value("toolchain", std::string{}) != "tileset_definition") {
    json new_meta;
    new_meta["toolchain"] = "tileset_definition";
    new_meta["sources"] = json::array({{{"role", "definition"}, {"path", source.filename().string()}}});
    if (old_meta.is_object() && !old_meta.empty())
      new_meta["generated_from"] = old_meta;
    if (!write_text(meta, new_meta.dump(2) + "\n", error))
      return false;
  }
  return rebake(source_dir, output_dir, meta, register_tileset_definition_toolchain, error);
}

} // namespace bdg::genie::toolchains
