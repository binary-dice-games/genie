// MIT License © 2026 Binary Dice Games
/// @file project.cpp
#include "src/server/project.hpp"
#include "src/packaging/package_catalog.hpp"
#include "src/platform/platform.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

[[noreturn]] void fail(const std::filesystem::path& manifest, const std::string& what) {
  throw std::runtime_error(manifest.generic_string() + ": " + what);
}

/// The optional string member @p key of @p doc, @p dflt when absent.
std::string string_member(const dynamic& doc, const char* key, const std::string& dflt,
    const std::filesystem::path& manifest) {
  const key_t k{key};
  if (!doc.findField(k))
    return dflt;
  const auto* s = doc.findField<std::string>(k);
  if (!s)
    fail(manifest, std::string("\"") + key + "\" must be a string");
  return *s;
}

/// The optional bool member @p key of @p doc, @p dflt when absent.
bool bool_member(const dynamic& doc, const char* key, bool dflt, const std::filesystem::path& manifest) {
  const key_t k{key};
  if (!doc.findField(k))
    return dflt;
  const auto* b = doc.findField<bool>(k);
  if (!b)
    fail(manifest, std::string("\"") + key + "\" must be a boolean");
  return *b;
}

/// Every member of `"platforms"` must be a known tag with an object. Read
/// from the text: bison keeps only hashes of the names.
void check_platform_groups(const std::string& text, const std::filesystem::path& manifest) {
  const nlohmann::json doc = nlohmann::json::parse(text, nullptr, /*allow_exceptions=*/false);
  if (!doc.is_object() || !doc.contains("platforms"))
    return;
  for (const auto& [tag, group] : doc["platforms"].items()) {
    if (!platform::is_tag(tag)) {
      std::string known;
      for (const std::string& name : platform::all_tags())
        known += (known.empty() ? "" : ", ") + name;
      fail(manifest, "\"platforms\" has an unknown tag \"" + tag + "\" (expected " + known + ")");
    }
    if (!group.is_object())
      fail(manifest, "\"platforms\": \"" + tag + "\" must be an object of settings");
  }
}

void collect_scenes(const std::filesystem::path& dir, std::set<std::string>& out) {
  std::error_code ec;
  if (!std::filesystem::is_directory(dir, ec))
    return;
  for (auto it = std::filesystem::recursive_directory_iterator(dir, ec);
       !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
    if (it->is_regular_file(ec) && it->path().extension() == ".scene")
      out.insert(std::filesystem::relative(it->path(), dir, ec).generic_string());
  }
}

} // namespace

project project::open(const std::filesystem::path& path) {
  project p;
  std::error_code ec;
  p.manifest = std::filesystem::is_directory(path, ec) ? path / kProjectManifestName : path;
  p.manifest = std::filesystem::absolute(p.manifest, ec).lexically_normal();
  p.root = p.manifest.parent_path();

  std::ifstream in(p.manifest, std::ios::binary);
  if (!in)
    fail(p.manifest, "no such project manifest");
  std::ostringstream text;
  text << in.rdbuf();

  dynamic_ptr doc;
  try {
    doc = extensions::from_json(text.str());
  } catch (const std::exception& e) {
    fail(p.manifest, std::string("not valid JSON: ") + e.what());
  }
  if (!doc)
    fail(p.manifest, "empty manifest");

  if (doc->findField("format"_key)) {
    const auto* f = doc->findField<int32_t>("format"_key);
    if (!f)
      fail(p.manifest, "\"format\" must be an integer");
    if (*f > kProjectFormat)
      fail(p.manifest, "\"format\" " + std::to_string(*f) + " is newer than this engine reads (" +
              std::to_string(kProjectFormat) + ")");
    p.format = *f;
  }

  p.name = string_member(*doc, "name", p.root.filename().string(), p.manifest);
  p.version = string_member(*doc, "version", p.version, p.manifest);
  p.organization =
      string_member(*doc, "organization", p.organization, p.manifest);
  p.startup_scene = string_member(*doc, "startup_scene", "", p.manifest);
  if (p.startup_scene.empty())
    fail(p.manifest, "\"startup_scene\" is required");
  p.assets_dir = (p.root / string_member(*doc, "assets_dir", "assets", p.manifest)).lexically_normal();
  p.resources_dir = (p.root / string_member(*doc, "resources_dir", "resources", p.manifest)).lexically_normal();

  if (doc->findField("input_maps"_key)) {
    const auto* maps = doc->findField<dynamic_ptr>("input_maps"_key);
    if (!maps || !*maps)
      fail(p.manifest, "\"input_maps\" must be an array of strings");
    // from_json stores a string array as an indexed dynamic: 0..n-1.
    for (size_t i = 0;; ++i) {
      const field* f = (*maps)->findField(key_t{static_cast<hash_t>(i)});
      if (!f)
        break;
      const auto* s = f->get<std::string>();
      if (!s)
        fail(p.manifest, "\"input_maps\" must be an array of strings");
      p.input_maps.push_back(*s);
    }
  }

  p.settings = dynamic_ptr{};
  if (doc->findField("settings"_key)) {
    const auto* settings = doc->findField<dynamic_ptr>("settings"_key);
    if (!settings || !*settings)
      fail(p.manifest, "\"settings\" must be an object");
    p.settings = *settings;
  }

  p.platforms = dynamic_ptr{};
  if (doc->findField("platforms"_key)) {
    const auto* platforms = doc->findField<dynamic_ptr>("platforms"_key);
    if (!platforms || !*platforms)
      fail(p.manifest, "\"platforms\" must be an object of settings by platform tag");
    p.platforms = *platforms;
    check_platform_groups(text.str(), p.manifest);
  }

  p.startup_package = string_member(*doc, "startup_package", "", p.manifest);
  p.build_dir = (p.root / string_member(*doc, "build_dir", "build", p.manifest)).lexically_normal();
  p.packaged = bool_member(*doc, "packaged", false, p.manifest);
  p.packages_dir = (p.root / string_member(*doc, "packages_dir", "packages", p.manifest)).lexically_normal();
  p.packages_url = string_member(*doc, "packages_url", "", p.manifest);
  if (p.packaged) {
    if (!std::filesystem::exists(p.catalog_file(), ec))
      fail(p.manifest, "packaged project has no catalog: " + p.catalog_file().generic_string());
    return p;
  }

  try {
    p.folders = parse_source_folders(text.str(), p.root, p.assets_dir, p.resources_dir);
  } catch (const std::runtime_error& e) {
    fail(p.manifest, e.what());
  }

  if (!std::filesystem::exists(p.sources().resolve(p.startup_scene), ec) &&
      !std::filesystem::exists(p.resources_dir / p.startup_scene, ec))
    fail(p.manifest, "startup scene \"" + p.startup_scene + "\" not found in " + p.assets_dir.generic_string() +
            " or " + p.resources_dir.generic_string());
  return p;
}

std::pair<int32_t, int32_t> project::resolution() const {
  int32_t width = 1280, height = 720;
  if (const auto* video = settings ? settings->findField<dynamic_ptr>("video"_key) : nullptr; video && *video) {
    if (const int32_t w = (*video)->get_as<int32_t>("width"_key, width); w > 0)
      width = w;
    if (const int32_t h = (*video)->get_as<int32_t>("height"_key, height); h > 0)
      height = h;
  }
  return {width, height};
}

std::vector<std::string> project::list_scenes() const {
  std::set<std::string> scenes;
  if (packaged) {
    try {
      for (const auto& [path, packages] : package_catalog::read(catalog_file()).scenes)
        scenes.insert(path);
    } catch (const std::exception&) {
    }
    return {scenes.begin(), scenes.end()};
  }
  sources().for_each_file([&](const std::filesystem::path& file, const std::string& rel) {
    if (file.extension() == ".scene")
      scenes.insert(rel);
  });
  collect_scenes(resources_dir, scenes);
  return {scenes.begin(), scenes.end()};
}

} // namespace bdg::genie
