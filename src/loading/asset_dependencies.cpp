// MIT License © 2026 Binary Dice Games
/// @file asset_dependencies.cpp
#include "src/loading/asset_dependencies.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/post_effect_asset.hpp"
#include "src/assets/animation_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/scene/object.hpp"
#include "src/server/scene_manager.hpp"

#include <context/file_service.hpp>

#include <filesystem>
#include <set>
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

} // namespace

void collect_object_dependencies(
    object& obj,
    std::vector<asset_dependency>& out) {
  auto component_of = [&](key_t klass) -> dynamic* {
    return obj.find_component(klass);
  };
  if (auto* c = component_of("SpriteComponent"_key)) {
    // The sprite surface (spec/42_sprite_surface/DESIGN.md section 4).
    add_atlas_of(out, text_of(*c, "image"_key));
    add(out, "ShaderAsset"_key, text_of(*c, "shader_name"_key));
    if (const auto* textures = c->findField<dynamic_ptr>("shader_textures"_key); textures && *textures)
      (*textures)->forEach([&](key_t, const field& f) {
        if (f.is<std::string>())
          add(out, "TextureAsset"_key, f.as<std::string>());
      });
  }
  if (auto* c = component_of("AnimationComponent"_key))
    add(out, "AnimationAsset"_key, text_of(*c, "asset"_key));
  if (auto* c = component_of("AnimatedSpriteComponent"_key))
    add_atlas_of(out, text_of(*c, "image"_key));
  if (auto* c = component_of("ParticleEmitterComponent"_key))
    add_atlas_of(out, text_of(*c, "image"_key));
  if (auto* c = component_of("TilemapComponent"_key))
    add(out, "TilesetAsset"_key, text_of(*c, "tileset"_key));
  if (auto* c = component_of("AudioSourceComponent"_key))
    add(out, "SoundAsset"_key, text_of(*c, "sound_name"_key));
  if (auto* c = component_of("TextComponent"_key))
    add(out, "FontAsset"_key, text_of(*c, "font_name"_key));
  if (auto* c = component_of("VideoComponent"_key))
    add(out, "VideoAsset"_key, text_of(*c, "video_name"_key));
  if (auto* c = component_of("PrefabInstanceComponent"_key))
    add(out, "PrefabAsset"_key, text_of(*c, "prefab"_key));
  if (auto* c = component_of("ScriptComponent"_key))
    for_each_entry(*c, "slots"_key, [&](const dynamic& slot) {
      add(out, "ScriptAsset"_key, text_of(slot, "script"_key));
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
    const auto file = bdg::wish::file_service::resolve_path(dep.path, resource_dir, /*allow_absolute=*/false);
    if (!file.empty())
      files.insert(file.string());
  }
  return files;
}

} // namespace bdg::genie
