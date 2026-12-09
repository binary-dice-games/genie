// MIT License © 2026 Binary Dice Games
/// @file shader_bindings.cpp
/// @brief Implements genie::rebuild_shader_bindings().
#include "src/assets/shader_bindings.hpp"

#include <string>
#include <utility>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

void rebuild_shader_bindings(dynamic& target, shader_asset* shader, shader_texture_values textures) {
  dynamic_ptr old_params;
  if (const auto* f = target.findField<dynamic_ptr>("shader_params"_key))
    old_params = *f;
  dynamic_ptr old_textures;
  if (const auto* f = target.findField<dynamic_ptr>("shader_textures"_key))
    old_textures = *f;

  auto new_params = dynamic_ptr{key_t{0U}, {}};
  for (size_t i = 0; shader && i < shader->param_count(); ++i) {
    shader_param_desc* desc = shader->param_at(i);
    if (!desc)
      continue;
    auto usage = static_cast<ShaderParamUsage>(desc->get_as<int32_t>("usage"_key, 0));
    if (usage != ShaderParamUsage::Custom)
      continue; // Bound by the renderer every frame: no authored field.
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
  target["shader_params"_key] = new_params;

  auto new_textures = dynamic_ptr{key_t{0U}, {}};
  for (size_t i = 0; shader && i < shader->texture_count(); ++i) {
    shader_texture_desc* desc = shader->texture_at(i);
    if (!desc)
      continue;
    std::string slot_name = desc->get_as<std::string>("name"_key, "");
    if (slot_name.empty())
      continue;
    key_t field_key{slot_name};

    field value = textures == shader_texture_values::paths ? field{std::string{}} : field{dynamic_ptr{}};
    if (old_textures) {
      if (textures == shader_texture_values::paths) {
        if (const auto* old_value = old_textures->findField<std::string>(field_key))
          value = field{*old_value};
      } else if (const auto* old_value = old_textures->findField<dynamic_ptr>(field_key)) {
        value = field{*old_value};
      }
    }
    value.addAttribute(attr<ShaderTexture>());
    value.addAttribute(attr<DisplayName>(slot_name));
    value.addAttribute(attr<Category>("Shader Textures"));
    new_textures->addField(field_key, std::move(value));
  }
  target["shader_textures"_key] = new_textures;
}

} // namespace bdg::genie
