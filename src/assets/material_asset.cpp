// MIT License © 2026 Binary Dice Games
/// @file material_asset.cpp
/// @brief Registers the MaterialAsset prototype in the "genie" bison
///        namespace, and implements material_asset's shader resolution/
///        parameter-and-texture-binding rebuild (spec/03_assets/DESIGN.md's
///        "Material shaders" section).
#include "src/assets/material_asset.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/baked/baked_material.hpp"
#include "src/logging/genie_log.hpp"
#include "src/packaging/vfs.hpp"
#include "src/editor/editor_icons.hpp"

#include "src/math/field_vector_view.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <string>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

bool material_asset::load_contents(const std::filesystem::path& resolved_path) {
  auto bytes = vfs::read_all(resolved_path);
  if (!bytes || bytes->empty())
    return false;
  baked::material_data data;
  try {
    data = baked::decode_material(reinterpret_cast<const uint8_t*>(bytes->data()), bytes->size());
  } catch (const std::exception& e) {
    log_error(kLogAssets, resolved_path.string() + ": " + e.what());
    return false;
  }
  // write_lock() is already held by asset_manager's loader (see
  // asset::load_contents()), so write the fields directly rather than going
  // through set_image()/set_color()/set_shader_name(), which lock.
  (*this)["image"_key] = data.image;
  (*this)["shader_name"_key] = data.shader_name;
  (*this)["emissive"_key] = std::clamp(data.emissive, 0.0f, 1.0f);
  color4_field_view tint{(*this)["color"_key]};
  tint = color4{data.color[0], data.color[1], data.color[2], data.color[3]};
  return true;
}

baked::material_data material_asset::to_data() const {
  baked::material_data data;
  auto lk = read_lock();
  data.image = get_as<std::string>("image"_key, "");
  data.shader_name = get_as<std::string>("shader_name"_key, "");
  data.emissive = get_as<float>("emissive"_key, 0.0f);
  const auto color = get_as<std::vector<float>>("color"_key, {});
  if (color.size() == 4)
    for (size_t i = 0; i < 4; ++i)
      data.color[i] = color[i];
  return data;
}

namespace {

bool write_text(const std::filesystem::path& path, const std::string& text) {
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file << text;
  return static_cast<bool>(file);
}

} // namespace

bool material_asset::save_contents(const std::filesystem::path& resolved_path) {
  const auto bytes = baked::encode_material(to_data());
  return write_text(resolved_path, std::string(bytes.begin(), bytes.end()));
}

bool material_asset::save_source(const std::filesystem::path& source_path) {
  return write_text(source_path, baked::material_to_json(to_data()));
}

void material_asset::set_shader_name(const std::string& name, asset_manager& manager) {
  {
    auto lk = write_lock();
    (*this)["shader_name"_key] = name;
  }
  resolved_shader_.reset();
  resolved_shader(manager);
}

shader_asset* material_asset::resolved_shader(asset_manager& manager) {
  std::string name;
  {
    auto lk = read_lock();
    name = (*this)["shader_name"_key].as<std::string>();
  }
  shader_asset* shader = nullptr;
  if (name.empty()) {
    resolved_shader_.reset();
  } else {
    if (!resolved_shader_)
      resolved_shader_ = std::dynamic_pointer_cast<shader_asset>(manager.find(name, "ShaderAsset"_key));
    shader = resolved_shader_.get();
  }

  key_t state = shader ? shader->state() : key_t{0U};
  if (shader != last_bound_shader_ || state.id != last_bound_shader_state_.id) {
    rebuild_shader_bindings(shader);
    last_bound_shader_ = shader;
    last_bound_shader_state_ = state;
  }
  return shader;
}

void material_asset::set_color(const color4& value) {
  auto lk = write_lock();
  color4_field_view((*this)["color"_key]) = value;
}

void material_asset::set_image(const std::string& reference, asset_manager& manager) {
  {
    auto lk = write_lock();
    (*this)["image"_key] = reference;
  }
  resolved_atlas_.reset();
  resolved_atlas(manager);
}

atlas_asset* material_asset::resolved_atlas(asset_manager& manager) {
  if (resolved_atlas_)
    return resolved_atlas_.get();
  std::string reference;
  {
    auto lk = read_lock();
    reference = (*this)["image"_key].as<std::string>();
  }
  auto split = split_atlas_reference(reference);
  if (!split)
    return nullptr;
  resolved_atlas_ = std::dynamic_pointer_cast<atlas_asset>(manager.load(split->first, "AtlasAsset"_key));
  return resolved_atlas_.get();
}

std::string material_asset::image_name() const {
  std::string reference;
  {
    auto lk = read_lock();
    reference = (*this)["image"_key].as<std::string>();
  }
  auto split = split_atlas_reference(reference);
  return split ? split->second : std::string{};
}

std::string material_asset::atlas_path() const {
  std::string reference;
  {
    auto lk = read_lock();
    reference = (*this)["image"_key].as<std::string>();
  }
  auto split = split_atlas_reference(reference);
  return split ? split->first : std::string{};
}

void material_asset::rebuild_shader_bindings(shader_asset* shader) {
  // Covers the whole read-old/build-new/write-new sequence on *this* asset's
  // own fields -- shader's fields are separately protected by its own
  // param_count()/param_at()/texture_count()/texture_at() (a different
  // asset, so no self-recursion on this lock) -- see asset::write_lock()'s
  // doc comment.
  auto lk = write_lock();
  dynamic_ptr old_params = (*this)["shader_params"_key].as<dynamic_ptr>();
  dynamic_ptr old_textures = (*this)["shader_textures"_key].as<dynamic_ptr>();

  auto new_params = dynamic_ptr{key_t{0U}, {}};
  for (size_t i = 0; shader && i < shader->param_count(); ++i) {
    shader_param_desc* desc = shader->param_at(i);
    if (!desc)
      continue;
    auto usage = static_cast<ShaderParamUsage>(desc->get_as<int32_t>("usage"_key, 0));
    if (usage != ShaderParamUsage::Custom)
      continue; // Engine-auto-bound each frame by the renderer -- no material field.
    std::string slot_name = desc->get_as<std::string>("name"_key, "");
    if (slot_name.empty())
      continue;
    key_t field_key{slot_name};

    std::vector<float> value = desc->get_as<std::vector<float>>("default_value"_key, {});
    if (old_params) {
      if (const auto* old_value = old_params->findField<std::vector<float>>(field_key)) {
        if (old_value->size() == value.size())
          value = *old_value;
      }
    }
    new_params->addField(
        field_key,
        field{
            std::move(value),
            attr<ShaderParam>(),
            attr<DisplayName>(slot_name),
            attr<Category>("Shader Parameters")});
  }
  (*this)["shader_params"_key] = new_params;

  auto new_textures = dynamic_ptr{key_t{0U}, {}};
  for (size_t i = 0; shader && i < shader->texture_count(); ++i) {
    shader_texture_desc* desc = shader->texture_at(i);
    if (!desc)
      continue;
    std::string slot_name = desc->get_as<std::string>("name"_key, "");
    if (slot_name.empty())
      continue;
    key_t field_key{slot_name};

    dynamic_ptr value{};
    if (old_textures) {
      if (const auto* old_value = old_textures->findField<dynamic_ptr>(field_key))
        value = *old_value;
    }
    new_textures->addField(
        field_key,
        field{
            std::move(value),
            attr<ShaderTexture>(),
            attr<DisplayName>(slot_name),
            attr<Category>("Shader Textures")});
  }
  (*this)["shader_textures"_key] = new_textures;
}

void register_material_asset() {
  auto proto = dynamic_ptr{"MaterialAsset"_rkey, {}};
  proto->addField(
      "image"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Image"),
          attr<Description>("\"<atlas path>#<image name>\" reference to one logical image inside a "
                            "texture atlas -- its albedo (and, if present, normal/depth) channels."),
          attr<Category>("Content"),
          // A plain string (not dynamic_ptr), drag-assigned via the Asset
          // window's atlas-image tiles and committed through
          // set_material_image_command (invalidates the resolved-atlas
          // cache) -- ObjectInspector's generic DropTarget dispatch only
          // covers dynamic_ptr fields, so the Inspector keeps its own
          // dedicated drop-target row for this field (see
          // inspector_window.cpp's build_material_fields()).
          attr<Hidden>()});
  proto->addField(
      "color"_rkey,
      field{
          std::vector<float>{1.0f, 1.0f, 1.0f, 1.0f},
          attr<DisplayName>("Color"),
          attr<Description>("Tint, multiplied over the texture."),
          attr<Category>("Appearance"),
          attr<ColorField>()});
  proto->addField(
      "emissive"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Emissive"),
          attr<Description>("0 = lit by the scene's lights, 1 = drawn at full albedo regardless of lighting "
                            "(HUD, flames, glowing crystals); values between blend the two."),
          attr<Range>(0.0, 1.0),
          attr<Category>("Appearance")});
  proto->addField(
      "shader_name"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Shader"),
          attr<Description>("Lookup name of an optional shader_asset customizing the deferred "
                            "geometry pass's fragment stage for this material. Empty means the "
                            "built-in fixed geometry shader."),
          attr<Category>("Advanced"),
          // Assigned by dragging a shader tile onto the Inspector's own slot
          // (set_material_shader_command), like "image". AssetRef keeps it
          // listed by MCP.
          attr<Hidden>(),
          attr<AssetRef>("ShaderAsset")});
  // An RMI set of "image"/"shader_name" (a client filling a material it
  // instantiated) must invalidate the resolved caches, as set_image()/
  // set_shader_name() do in-process.
  proto->addMethod(
      "__setter"_rkey,
      method{[](dynamic& self, const dynamic& patch) -> dynamic {
        if (patch.findField("image"_key) || patch.findField("shader_name"_key))
          static_cast<material_asset&>(self).invalidate_resolved_caches();
        return patch;
      }});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Material Asset"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("material")));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("A texture reference plus a tint."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Asset"_key,
      dynamic::make_factory<material_asset>("genie"_key, "MaterialAsset"_key));
}

} // namespace bdg::genie
