// MIT License © 2026 Binary Dice Games
/// @file asset_files.cpp
#include "src/editor/asset_files.hpp"

#include "src/baked/world_definition.hpp"

#include "src/animation/animation_data.hpp"
#include "src/metadata/asset_info.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/prefab_codec.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/scene_codec.hpp"
#include "src/toolchains/import_pipeline.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>

namespace bdg::genie {

using namespace bdg::bison;
namespace fs = std::filesystem;
using ordered_json = nlohmann::ordered_json;

namespace {

/// Where a resource's asset lives: `<dir>/<name up to the first '.'>.meta`.
struct asset_location {
  fs::path dir;     ///< Relative to the source (and resource) root.
  std::string stem; ///< Shared by the meta, info and baked files.
};

std::optional<asset_location> locate(const std::string& resource_path) {
  const fs::path file = fs::path{resource_path}.lexically_normal();
  if (resource_path.empty() || resource_path.find('#') != std::string::npos || file.is_absolute() ||
      *file.begin() == "..")
    return std::nullopt;
  const std::string name = file.filename().string();
  return asset_location{file.parent_path(), name.substr(0, name.find('.'))};
}

/// Whether @p name is `stem` or `stem.<extensions>`.
bool named_after(const std::string& name, const std::string& stem) {
  return name == stem || name.rfind(stem + ".", 0) == 0;
}

bool valid_name(const std::string& name) {
  if (name.empty() || name.front() == ' ' || name.back() == ' ')
    return false;
  for (char c : name)
    if (static_cast<unsigned char>(c) < 0x20 || std::string_view{"/\\.:*?\"<>|#"}.find(c) != std::string_view::npos)
      return false;
  return true;
}

bool write_text(const fs::path& file, const std::string& text, std::string& error) {
  std::ofstream out{file, std::ios::binary | std::ios::trunc};
  out << text;
  out.close();
  if (!out)
    error = "cannot write " + file.string();
  return static_cast<bool>(out);
}

std::optional<ordered_json> read_meta(const fs::path& file, std::string& error) {
  std::ifstream in{file, std::ios::binary};
  if (!in) {
    error = "no source asset (" + file.filename().string() + " is missing)";
    return std::nullopt;
  }
  auto doc = ordered_json::parse(in, nullptr, /*allow_exceptions=*/false);
  if (!doc.is_object()) {
    error = file.string() + ": not a JSON object";
    return std::nullopt;
  }
  return doc;
}

/// The sources of @p meta that belong to this asset alone: beside the meta
/// and named after it (an atlas shared from elsewhere is not).
std::vector<std::string> own_sources(const ordered_json& meta, const std::string& stem) {
  std::vector<std::string> out;
  const auto sources = meta.find("sources");
  if (sources == meta.end() || !sources->is_array())
    return out;
  for (const auto& source : *sources) {
    const std::string path = source.is_object() ? source.value("path", std::string{}) : std::string{};
    if (!path.empty() && !fs::path{path}.has_parent_path() && named_after(path, stem))
      out.push_back(path);
  }
  return out;
}

/// Remove `<stem>.*` (files and thumbnail folders) from the baked directory.
void remove_baked(const fs::path& source_dir, const fs::path& resource_dir, const asset_location& at) {
  std::error_code ec;
  if (resource_dir.empty() || fs::equivalent(source_dir, resource_dir, ec))
    return;
  std::vector<fs::path> doomed;
  for (const auto& entry : fs::directory_iterator(resource_dir / at.dir, ec))
    if (named_after(entry.path().filename().string(), at.stem))
      doomed.push_back(entry.path());
  for (const auto& path : doomed)
    fs::remove_all(path, ec);
}

/// What a new asset is made of.
struct asset_template {
  std::string extension; ///< Of the source file; empty: the meta is the asset.
  std::string text;
  ordered_json meta;
};

ordered_json meta_for(const char* toolchain, const char* role, const std::string& file) {
  return ordered_json{{"toolchain", toolchain},
      {"sources", ordered_json::array({ordered_json{{"role", role}, {"path", file}}})}};
}

std::optional<asset_template> make_template(std::string_view type, const std::string& name) {
  asset_template out;
  auto source = [&](const char* extension, const char* toolchain, const char* role, std::string text) {
    out.extension = extension;
    out.text = std::move(text);
    out.meta = meta_for(toolchain, role, name + extension);
  };
  if (type == "scene") {
    auto sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
    (*sc)["name"_key] = name;
    register_key_name(hash("Layer"), "Layer");
    sc->add_layer("Layer"_key, dynamic::create_instance("genie"_key, "Layer"_key));
    source(".scene", "scene", "scene", to_scene_text(*sc));
  } else if (type == "prefab") {
    auto obj = object::create(name);
    obj->set_component("PoseComponent"_key,
        dynamic_ptr{dynamic::instantiate<pose_component>("genie"_key, "PoseComponent"_key)});
    source(".prefab", "prefab", "prefab", to_prefab_json(*obj).dump(2) + "\n");
  } else if (type == "script") {
    std::string klass;
    bool upper = true;
    for (char c : name) {
      if (std::isalnum(static_cast<unsigned char>(c))) {
        klass += upper ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
        upper = false;
      } else {
        upper = true;
      }
    }
    source(".py", "script", "script",
        "import genie\nfrom genie import Behaviour\n\n\nclass " + klass +
            "(Behaviour):\n    def on_start(self):\n        pass\n\n    def on_tick(self, dt):\n        pass\n");
  } else if (type == "animation") {
    source(".animation", "animation", "animation", animation_to_json(animation_data{}));
  } else if (type == "world") {
    source(".world", "world", "world", world_to_json(world_definition{}));
  } else if (type == "input_map") {
    source(".json", "input_map", "input_map", "{\n  \"action_maps\": []\n}\n");
  } else if (type == "shader") {
    source(".frag.glsl", "shader", "fragment",
        "// Sprite shader: draws the image as the built-in shader does. Edit from here.\n"
        "void main() {\n"
        "  vec4 albedo = genie_sprite_albedo(v_uv);\n"
        "  genie_finish(albedo, genie_sprite_normal(v_uv), v_emissive);\n"
        "}\n");
    out.meta["shader_params"] = ordered_json::array();
    out.meta["shader_textures"] = ordered_json::array();
  } else if (type == "postfx") {
    source(".post.glsl", "postfx", "main", "void main() {\n  pp_finish(texture(source, v_uv));\n}\n");
    out.meta["display_name"] = name;
    out.meta["category"] = "Custom";
    out.meta["stage"] = "Final";
    out.meta["params"] = ordered_json::array();
    out.meta["passes"] =
        ordered_json::array({ordered_json{{"name", "main"}, {"inputs", ordered_json::array({"source"})}}});
  } else if (type == "package") {
    out.meta = ordered_json{{"description", ""}};
  } else {
    return std::nullopt;
  }
  return out;
}

} // namespace

const std::vector<new_asset_type>& new_asset_types() {
  static const std::vector<new_asset_type> types{{"scene", "Scene"}, {"world", "World"}, {"prefab", "Prefab"}, {"script", "Script"},
      {"animation", "Animation"}, {"input_map", "Input Map"}, {"shader", "Sprite Shader"},
      {"postfx", "Post Effect"}, {"package", "Package"}};
  return types;
}

std::optional<std::string> create_asset(
    const fs::path& source_dir, const std::string& folder, std::string_view type, std::string& error) {
  const fs::path rel = fs::path{folder}.lexically_normal();
  if (source_dir.empty() || rel.is_absolute() || (!rel.empty() && *rel.begin() == "..") ||
      folder.find(".atlas") != std::string::npos) {
    error = "assets cannot be created here";
    return std::nullopt;
  }
  const fs::path dir = source_dir / rel;
  std::error_code ec;
  fs::create_directories(dir, ec);
  const bool package = type == "package";
  const std::string suffix = package ? ".package" : "";
  std::string name = "new_" + std::string{type};
  auto taken = [&](const std::string& stem) {
    for (const auto& entry : fs::directory_iterator(dir, ec))
      if (named_after(entry.path().filename().string(), stem))
        return true;
    return false;
  };
  for (int i = 2; taken(name); ++i)
    name = "new_" + std::string{type} + "_" + std::to_string(i);

  auto made = make_template(type, name);
  if (!made) {
    error = "unknown asset type " + std::string{type};
    return std::nullopt;
  }
  if (!made->extension.empty() && !write_text(dir / (name + made->extension), made->text, error))
    return std::nullopt;
  const fs::path meta = dir / (name + suffix + ".meta");
  if (!write_text(meta, made->meta.dump(2) + "\n", error))
    return std::nullopt;
  if (!write_text(dir / (name + suffix + ".info"), metadata::serialize_asset_info(metadata::asset_info{}), error))
    return std::nullopt;
  return (rel / meta.filename()).lexically_normal().generic_string();
}

std::string meta_path_of(const std::string& resource_path) {
  const std::string file = resource_path.substr(0, resource_path.find('#'));
  const auto slash = file.rfind('/');
  const size_t name = slash == std::string::npos ? 0 : slash + 1;
  return file.substr(0, std::min(file.size(), file.find('.', name))) + ".meta";
}

std::optional<std::string> rename_asset(const fs::path& source_dir, const fs::path& resource_dir,
    const std::string& resource_path, const std::string& new_name, std::string& error) {
  const auto at = locate(resource_path);
  if (!at || source_dir.empty()) {
    error = "this entry has no file of its own to rename";
    return std::nullopt;
  }
  if (const auto owner = toolchains::find_import_of(source_dir, (at->dir / (at->stem + ".meta")).generic_string())) {
    error = "it is made by the import in " + owner->owner + "; detach that first (Inspector > Detach)";
    return std::nullopt;
  }
  if (!valid_name(new_name)) {
    error = "\"" + new_name + "\" is not a valid asset name";
    return std::nullopt;
  }
  const fs::path dir = source_dir / at->dir;
  auto meta = read_meta(dir / (at->stem + ".meta"), error);
  if (!meta)
    return std::nullopt;
  if (new_name == at->stem) {
    error = "the asset already has that name";
    return std::nullopt;
  }
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator(dir, ec))
    if (named_after(entry.path().filename().string(), new_name)) {
      error = "\"" + new_name + "\" is already taken in this folder";
      return std::nullopt;
    }
  const auto renamed = [&](const std::string& file) { return new_name + file.substr(at->stem.size()); };
  std::vector<std::string> files = own_sources(*meta, at->stem);
  for (const std::string& file : files) {
    fs::rename(dir / file, dir / renamed(file), ec);
    if (ec) {
      error = "cannot rename " + file + ": " + ec.message();
      return std::nullopt;
    }
    for (auto& source : (*meta)["sources"])
      if (source.value("path", std::string{}) == file)
        source["path"] = renamed(file);
  }
  if (meta->value("output_name", std::string{}) == at->stem)
    (*meta)["output_name"] = new_name;
  if (!write_text(dir / (new_name + ".meta"), meta->dump(2) + "\n", error))
    return std::nullopt;
  fs::remove(dir / (at->stem + ".meta"), ec);
  if (fs::exists(dir / (at->stem + ".info"), ec))
    fs::rename(dir / (at->stem + ".info"), dir / (new_name + ".info"), ec);
  remove_baked(source_dir, resource_dir, *at);
  return (at->dir / (new_name + ".meta")).generic_string();
}

bool delete_asset(const fs::path& source_dir, const fs::path& resource_dir, const std::string& resource_path,
    std::string& error) {
  const auto at = locate(resource_path);
  if (!at || source_dir.empty()) {
    error = "this entry has no file of its own to delete";
    return false;
  }
  if (const auto owner = toolchains::find_import_of(source_dir, (at->dir / (at->stem + ".meta")).generic_string())) {
    error = "it is made by the import in " + owner->owner + "; detach that first (Inspector > Detach)";
    return false;
  }
  const fs::path dir = source_dir / at->dir;
  const auto meta = read_meta(dir / (at->stem + ".meta"), error);
  if (!meta)
    return false;
  std::error_code ec;
  for (const std::string& file : own_sources(*meta, at->stem))
    fs::remove_all(dir / file, ec);
  fs::remove(dir / (at->stem + ".meta"), ec);
  fs::remove(dir / (at->stem + ".info"), ec);
  remove_baked(source_dir, resource_dir, *at);
  return true;
}

} // namespace bdg::genie
