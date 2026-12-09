// MIT License © 2026 Binary Dice Games
/**
 * @file shader_bindings.hpp
 * @brief genie::rebuild_shader_bindings() -- synthesizes the per-shader
 *        `"shader_params"`/`"shader_textures"` fields of an object that
 *        carries a sprite shader (spec/42_sprite_surface/DESIGN.md section
 *        3.1, spec/03_assets/DESIGN.md "Sprite shaders").
 */
#pragma once

#include "src/assets/shader_asset.hpp"
#include "src/bison/bison_object.hpp"

namespace bdg::genie {

/// @brief What a `"shader_textures"` slot holds.
enum class shader_texture_values {
  assets, ///< A `dynamic_ptr` to the texture asset (a material asset's slots).
  paths,  ///< A `std::string` texture path (a scene component's slots: a
          ///< scene field never holds an asset pointer, spec/04).
};

/**
 * @brief Rebuilds @p target's `"shader_params"` and `"shader_textures"`
 *        `dynamic_ptr` fields wholesale from @p shader's declared slots.
 *
 * One `std::vector<float>` field per `Custom`-usage parameter (tagged
 * `ShaderParam`, default from the declaration) and one field per declared
 * extra texture (tagged `ShaderTexture`, holding what @p textures says). A value already held
 * under the same name and of the same shape is carried forward. With
 * @p shader null both become empty. A wholesale replace is used because
 * bison has no named-field erase.
 *
 * The caller holds whatever lock protects @p target.
 */
void rebuild_shader_bindings(bison::dynamic& target, shader_asset* shader, shader_texture_values textures);

} // namespace bdg::genie
