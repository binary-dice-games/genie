// MIT License © 2026 Binary Dice Games
/// @file new_project.cpp
#include "src/server/new_project.hpp"

#include "src/scene/scene.hpp"
#include "src/scene/scene_codec.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/project.hpp"

#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// @p text as a JSON string literal, quotes included.
std::string json_string(const std::string& text) {
  std::string out = "\"";
  for (const char c : text) {
    switch (c) {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    default:
      if (static_cast<unsigned char>(c) < 0x20) {
        char buf[8];
        std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned char>(c));
        out += buf;
      } else {
        out += c;
      }
    }
  }
  return out + "\"";
}

void write_text(const std::filesystem::path& file, const std::string& text) {
  std::ofstream out(file, std::ios::binary | std::ios::trunc);
  out << text;
  if (!out)
    throw std::runtime_error("cannot write " + file.generic_string());
}

} // namespace

std::filesystem::path create_project(const std::filesystem::path& dir, const std::string& name) {
  std::error_code ec;
  auto root = std::filesystem::absolute(dir, ec).lexically_normal();
  if (!root.has_filename())
    root = root.parent_path(); // "my_game/"
  const auto manifest = root / kProjectManifestName;
  if (std::filesystem::exists(manifest, ec))
    throw std::runtime_error(root.generic_string() + " already holds a " + kProjectManifestName);
  const auto assets = root / "assets";
  std::filesystem::create_directories(assets / "scenes", ec);
  if (ec)
    throw std::runtime_error("cannot create " + (assets / "scenes").generic_string() + ": " + ec.message());

  // The startup scene: what the editor's File > New Scene makes.
  register_engine_classes();
  auto sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
  register_key_name(hash("Layer"), "Layer");
  sc->add_layer(key_t{"Layer"}, dynamic::create_instance("genie"_key, "Layer"_key));
  // Source text baked to a binary scene (spec/40_binary_baked_assets).
  write_text(assets / kNewProjectScene, to_scene_text(*sc));
  write_text(assets / "scenes" / "main.meta",
      "{\"toolchain\": \"scene\", \"sources\": [{\"role\": \"scene\", \"path\": \"main.scene\"}]}\n");

  write_text(assets / (std::string(kNewProjectPackage) + ".package.meta"),
      "{\n  \"description\": \"Startup package: every scene and asset of the game.\"\n}\n");
  write_text(root / ".gitignore", 
      "# Baked from assets/ by the editor, the --build output, and the editor's saves of the played game.\n"
      "resources/\nbuild/\n.genie/\n");

  const std::string title = name.empty() ? root.filename().string() : name;
  write_text(manifest,
      "{\n"
      "  \"name\": " + json_string(title) + ",\n"
      "  \"version\": \"0.1.0\",\n"
      "  \"format\": " + std::to_string(kProjectFormat) + ",\n"
      "  \"startup_scene\": \"" + kNewProjectScene + "\",\n"
      "  \"startup_package\": \"" + kNewProjectPackage + "\",\n"
      "  \"settings\": {\n"
      "    \"video\": { \"width\": 1280, \"height\": 720 }\n"
      "  }\n"
      "}\n");
  return manifest;
}

} // namespace bdg::genie
