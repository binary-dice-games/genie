// MIT License © 2026 Binary Dice Games
/// @file asset_dependencies.cpp
#include "src/loading/asset_dependencies.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/post_effect_asset.hpp"
#include "src/assets/animation_asset.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/assets/prefab_asset.hpp"
#include "src/assets/script_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/packaging/vfs.hpp"
#include "src/scene/object.hpp"
#include "src/server/scene_manager.hpp"

#include <context/file_service.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <set>
#include <sstream>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

void add(
    std::vector<asset_dependency>& out,
    key_t klass,
    const std::string& path) {
  if (!path.empty())
    out.push_back({klass, path});
}

std::string text_of(const dynamic& d, key_t field_name) {
  const auto* f = d.findField<std::string>(field_name);
  return f ? *f : std::string{};
}

void add_atlas_of(
    std::vector<asset_dependency>& out,
    const std::string& reference) {
  if (auto split = split_atlas_reference(reference))
    add(out, "AtlasAsset"_key, split->first);
}

/// @brief Visit the child objects of the list field @p list_name.
template <typename Fn>
void for_each_entry(const dynamic& owner, key_t list_name, Fn&& fn) {
  const auto* list = owner.findField<dynamic_ptr>(list_name);
  if (!list || !*list)
    return;
  (*list)->forEach([&](key_t, const field& f) {
    if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>())
      fn(*f.as<dynamic_ptr>());
  });
}

/// @brief Append @p text as an optional dependency if it reads like an asset's path.
void add_named(std::vector<asset_dependency>& out, const std::string& text) {
  const std::string path = text.substr(0, text.find('#')); // an image of an atlas
  const auto dot = path.rfind('.');
  if (dot == std::string::npos || path.find(':') != std::string::npos)
    return;
  const key_t klass = asset_class_for_path(path);
  static const std::set<std::string> kImages{".png", ".jpg", ".jpeg"};
  if (klass.id != 0U || kImages.count(path.substr(dot)) != 0)
    out.push_back({klass, path, true});
}

/// @brief add_named() for every text in @p value, also inside lists and maps.
void add_named_in(std::vector<asset_dependency>& out, const field& value) {
  if (value.is<std::string>())
    add_named(out, value.as<std::string>());
  else if (value.is<dynamic_ptr>() && value.as<dynamic_ptr>())
    value.as<dynamic_ptr>()->forEach([&](key_t, const field& f) { add_named_in(out, f); });
}

/// @brief Append the script modules the `import` statement @p line names.
void add_imports(std::vector<asset_dependency>& out, std::string line) {
  for (char& c : line)
    if (c == ',' || c == '(' || c == ')')
      c = ' ';
  std::istringstream words{line};
  std::string word, package;
  words >> word;
  if (word == "from") {
    words >> package >> word;
  }
  if (word != "import")
    return;
  const auto add_module = [&](std::string dotted) {
    std::replace(dotted.begin(), dotted.end(), '.', '/');
    out.push_back({"ScriptAsset"_key, dotted + ".py", true});
  };
  if (!package.empty())
    add_module(package);
  while (words >> word && word[0] != '#') {
    if (word == "as")
      words >> word; // the name it gets here
    else
      add_module(package.empty() ? word : package + "." + word);
  }
}

/// @brief Append what script @p source names: modules and quoted asset paths.
///        Each quote is tried as the start of a text, so an apostrophe in a
///        comment hides nothing.
void add_script_names(std::vector<asset_dependency>& out, const std::string& source) {
  std::istringstream lines{source};
  for (std::string line; std::getline(lines, line);) {
    if (const auto start = line.find_first_not_of(" \t"); start != std::string::npos &&
        (line.compare(start, 7, "import ") == 0 || line.compare(start, 5, "from ") == 0))
      add_imports(out, line.substr(start));
    for (size_t open = line.find_first_of("'\""); open != std::string::npos;
         open = line.find_first_of("'\"", open + 1)) {
      const size_t close = line.find(line[open], open + 1);
      if (close != std::string::npos)
        add_named(out, line.substr(open + 1, close - open - 1));
    }
  }
}

struct reference_field {
  key_t name;
  std::string drag_class; ///< `AssetRef::drag_class()`
};

/// @brief The fields of @p comp's class and its parents that hold an asset's path.
const std::vector<reference_field>& reference_fields(const dynamic& comp) {
  static synchronized<std::map<std::pair<hash_t, hash_t>, std::vector<reference_field>>> cache;
  const key_t ns = comp.get_as<key_t>(dynamic::NAMESPACE, key_t{0U});
  const key_t klass = comp.get_as<key_t>(dynamic::CLASS, key_t{0U});
  auto known = cache.wlock();
  const auto [entry, fresh] = known->try_emplace({ns.id, klass.id});
  std::vector<reference_field>& out = entry->second; // never changes once filled
  if (!fresh)
    return out;
  const auto registry = dynamic::getRegistry().rlock();
  const auto classes = registry->find(ns);
  for (key_t cur = klass; cur.id != 0U && classes != registry->end();) {
    const auto it = classes->second.find(cur);
    if (it == classes->second.end())
      break;
    const dynamic_ptr& proto = it->second;
    proto->forEach([&](key_t name, const field& f) {
      const auto* ref = f.findAttribute<AssetRef>();
      if (ref && f.is<std::string>())
        out.push_back({name, ref->drag_class()});
    });
    cur = proto->get_as<key_t>(dynamic::PARENT, key_t{0U});
  }
  return out;
}

/// @brief Append the assets @p comp names in its own fields.
void add_field_assets(std::vector<asset_dependency>& out, const dynamic& comp) {
  for (const reference_field& f : reference_fields(comp)) {
    const std::string value = text_of(comp, f.name);
    if (f.drag_class == "AtlasImage")
      add_atlas_of(out, value);
    else
      add(out, key_t{f.drag_class}, value);
  }
}

} // namespace

std::string dependency_file(const asset_dependency& dep, const std::filesystem::path& resource_dir) {
  return bdg::wish::file_service::resolve_path(dep.path, resource_dir, /*allow_absolute=*/false).string();
}

bool dependency_exists(const asset_dependency& dep, const std::filesystem::path& resource_dir) {
  if (!dep.optional)
    return true;
  const std::string file = dependency_file(dep, resource_dir);
  return !file.empty() && vfs::exists(file);
}

void collect_object_dependencies(
    object& obj,
    std::vector<asset_dependency>& out) {
  auto component_of = [&](key_t klass) -> dynamic* {
    return obj.find_component(klass);
  };
  for_each_entry(obj, "components"_key, [&](const dynamic& comp) { add_field_assets(out, comp); });
  if (auto* c = component_of("SpriteComponent"_key))
    if (const auto* textures = c->findField<dynamic_ptr>("shader_textures"_key); textures && *textures)
      (*textures)->forEach([&](key_t, const field& f) {
        if (f.is<std::string>())
          add(out, "TextureAsset"_key, f.as<std::string>());
      });
  if (auto* c = component_of("PrefabInstanceComponent"_key))
    add(out, "PrefabAsset"_key, text_of(*c, "prefab"_key));
  if (auto* c = component_of("ScriptComponent"_key))
    for_each_entry(*c, "slots"_key, [&](const dynamic& slot) {
      add(out, "ScriptAsset"_key, text_of(slot, "script"_key));
      if (const auto* params = slot.findField<dynamic_ptr>("params"_key); params && *params)
        (*params)->forEach([&](key_t, const field& f) { add_named_in(out, f); });
    });
  if (auto* c = component_of("CameraComponent"_key))
    for_each_entry(*c, "post_effects"_key, [&](const dynamic& slot) {
      add(out, "PostEffectAsset"_key, text_of(slot, "effect"_key));
      if (const auto* textures = slot.findField<dynamic_ptr>("textures"_key);
          textures && *textures)
        (*textures)->forEach([&](key_t, const field& f) {
          if (f.is<std::string>())
            add(out, "TextureAsset"_key, f.as<std::string>());
        });
    });

  if (const auto* children = obj.findField<dynamic_ptr>("children"_key);
      children && *children)
    (*children)->forEach([&](key_t, const field& f) {
      if (f.is<dynamic_ptr>())
        if (auto* child = dynamic_cast<object*>(f.as<dynamic_ptr>().get()))
          collect_object_dependencies(*child, out);
    });
}

std::vector<asset_dependency> collect_scene_dependencies(scene& sc) {
  std::vector<asset_dependency> all;
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    const auto* objects = lyr.findField<dynamic_ptr>("objects"_key);
    if (!objects || !*objects)
      return;
    (*objects)->forEach([&](key_t, const field& f) {
      if (f.is<dynamic_ptr>())
        if (auto* obj = dynamic_cast<object*>(f.as<dynamic_ptr>().get()))
          collect_object_dependencies(*obj, all);
    });
  });
  std::set<std::pair<uint32_t, std::string>> seen;
  std::vector<asset_dependency> out;
  for (auto& dep : all)
    if (seen.emplace(static_cast<uint32_t>(dep.klass.id), dep.path).second)
      out.push_back(std::move(dep));
  return out;
}

void collect_asset_dependencies(
    asset& a,
    const std::string& path,
    std::vector<asset_dependency>& out) {
  if (auto* atlas = dynamic_cast<atlas_asset*>(&a)) {
    for (atlas_channel channel : {atlas_channel::Albedo, atlas_channel::Normal})
      for (int32_t page = 0; page < atlas->page_count(channel); ++page)
        add(out, key_t{0U}, atlas_page_relative_path(path, channel, page));
  } else if (auto* animations = dynamic_cast<animation_asset*>(&a)) {
    // Asset references an animation switches between.
    for (const anim_clip& clip : animations->data()->clips)
      for (const anim_group& group : clip.groups)
        for (const anim_track& track : group.tracks)
          if (group.component == "SpriteComponent" && track.field == "image")
            for (const anim_key& key : track.keys)
              if (const auto* reference = std::get_if<std::string>(&key.value))
                add_atlas_of(out, *reference);
  } else if (auto* tileset = dynamic_cast<tileset_asset*>(&a)) {
    add(out, "AtlasAsset"_key, tileset->definition().atlas);
  } else if (auto* effect = dynamic_cast<post_effect_asset*>(&a)) {
    add(out, "PostEffectAsset"_key, effect->base_path());
    if (auto def = effect->definition())
      for (const auto& texture : def->textures)
        add(out, "TextureAsset"_key, texture.default_path);
  } else if (auto* prefab = dynamic_cast<prefab_asset*>(&a)) {
    if (const auto root = prefab->root_copy())
      collect_object_dependencies(*root, out);
  } else if (auto* script = dynamic_cast<script_asset*>(&a)) {
    add_script_names(out, script->source());
  }
}

key_t asset_class_for_path(const std::string& path) {
  static const std::pair<const char*, const char*> kClasses[] = {
      {".atlas", "AtlasAsset"},
      {".shader", "ShaderAsset"},
      {".tileset", "TilesetAsset"},
      {".prefab", "PrefabAsset"},
      {".py", "ScriptAsset"},
      {".anim", "AnimationAsset"},
      {".world", "WorldAsset"},
      {".cursor", "CursorAsset"},
      {".postfx", "PostEffectAsset"},
      {".wav", "SoundAsset"},
      {".ogg", "SoundAsset"},
      {".mp3", "SoundAsset"},
      {".flac", "SoundAsset"},
      {".ttf", "FontAsset"},
      {".otf", "FontAsset"},
      {".ogv", "VideoAsset"}};
  const std::string extension =
      std::filesystem::path{path}.extension().string();
  for (const auto& [ext, klass] : kClasses)
    if (extension == ext)
      return key_t{std::string{klass}};
  return key_t{0U};
}

std::unordered_set<std::string> collect_texture_files(
    const scene_manager& scenes,
    asset_manager& assets,
    const std::filesystem::path& resource_dir) {
  std::vector<asset_dependency> pending;
  auto add_scene = [&](scene& sc) {
    const std::vector<asset_dependency> found = collect_scene_dependencies(sc);
    pending.insert(pending.end(), found.begin(), found.end());
  };
  scenes.for_each_scene([&](bison::key_t, scene& sc) { add_scene(sc); });
  if (const auto global = scenes.find(scene_manager::global_key()))
    add_scene(*global);

  std::unordered_set<std::string> files;
  std::set<std::pair<uint32_t, std::string>> seen;
  for (size_t i = 0; i < pending.size(); ++i) {
    const asset_dependency dep = pending[i];
    const auto klass = static_cast<uint32_t>(dep.klass.id);
    if (!seen.emplace(klass, dep.path).second)
      continue;
    if (dep.klass.id != 0U) {
      if (const asset_ptr found = assets.find(dep.path, dep.klass)) {
        const auto lock = found->read_lock();
        collect_asset_dependencies(*found, dep.path, pending);
      }
      if (dep.klass != bison::key_t{"TextureAsset"})
        continue;
    }
    if (std::string file = dependency_file(dep, resource_dir); !file.empty())
      files.insert(std::move(file));
  }
  return files;
}

} // namespace bdg::genie
