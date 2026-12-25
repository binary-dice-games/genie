// MIT License © 2026 Binary Dice Games
/// @file shader_toolchain.cpp
#include "src/toolchains/shader_toolchain.hpp"

#include "src/baked/baked_file.hpp"
#include "src/render/sprite_shader_prelude.hpp"
#include "src/toolchains/shader_compile.hpp"

#include <algorithm>
#include <iostream>
#include <system_error>

namespace bdg::genie::toolchains {

using namespace bdg::bison;

namespace {

/// @brief A `.meta` number array, which bison's JSON parser stores as
///        `vector<int32_t>` when every element is an integer and
///        `vector<float>` otherwise.
std::vector<float> read_floats(const dynamic& entry, key_t key) {
  if (const auto* f = entry.findField<std::vector<float>>(key))
    return *f;
  std::vector<float> out;
  if (const auto* fi = entry.findField<std::vector<int32_t>>(key))
    for (int32_t v : *fi)
      out.push_back(static_cast<float>(v));
  return out;
}

/// @brief The entries of a `.meta` JSON array of objects.
template <typename Visit>
void for_each_entry(const dynamic_ptr& arr, Visit&& visit) {
  if (!arr)
    return;
  for (size_t i = 0; i < arr->size(); ++i) {
    field& f = (*arr)[i];
    if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>())
      visit(*f.as<dynamic_ptr>());
  }
}

} // namespace

baked::shader_data shader_manifest_from_meta(const dynamic_ptr& meta, const std::string& fragment_spv) {
  baked::shader_data data;
  data.fragment_spv = fragment_spv;
  dynamic_ptr params_arr, textures_arr;
  if (meta) {
    if (const auto* p = meta->findField<dynamic_ptr>("shader_params"_key))
      params_arr = *p;
    if (const auto* t = meta->findField<dynamic_ptr>("shader_textures"_key))
      textures_arr = *t;
  }
  for_each_entry(params_arr, [&](const dynamic& entry) {
    baked::shader_param_record p;
    p.name = entry.get_as<std::string>("name"_key, "");
    p.component_count = entry.get_as<int32_t>("component_count"_key, 1);
    p.default_value = read_floats(entry, "default_value"_key);
    p.usage = entry.get_as<std::string>("usage"_key, "Custom");
    data.params.push_back(std::move(p));
  });
  for_each_entry(textures_arr, [&](const dynamic& entry) {
    data.textures.push_back(entry.get_as<std::string>("name"_key, ""));
  });
  baked::validate_shader(data);
  return data;
}

shader_toolchain::shader_toolchain(std::string glslc_path, std::string glslang_validator_path)
    : glslc_path_(std::move(glslc_path)), glslang_validator_path_(std::move(glslang_validator_path)) {}

bool shader_toolchain::process(
    const toolchain_input& input,
    std::vector<std::filesystem::path>& outputs,
    std::string& error) const {
  auto fragment_it = input.sources.find("fragment");
  if (fragment_it == input.sources.end()) {
    error = "shader toolchain requires a \"fragment\" source role";
    return false;
  }
  const std::string author_path = fragment_it->second.string();
  std::string source;
  if (!read_text(fragment_it->second, source)) {
    error = "could not read " + author_path;
    return false;
  }

  baked::shader_data manifest;
  try {
    manifest = shader_manifest_from_meta(input.meta, input.output_name + ".frag.spv");
  } catch (const std::exception& e) {
    error = (input.meta_path.empty() ? input.output_name : input.meta_path.string()) + ": " + e.what();
    return false;
  }

  shader_unit unit;
  unit.glslc_path = glslc_path_;
  unit.output_dir = input.output_dir;
  unit.stem = input.output_name;
  unit.label = "the shader";
  unit.author_path = author_path;

  std::filesystem::path spv_out, glsl_out;
  if (sprite_shader::is_complete_shader(source)) {
    if (!compile_spirv(unit, source, spv_out, error))
      return false;
    std::cerr << author_path
              << ": warning: a complete `#version` shader runs on sdl3_gpu only; write just the body to support "
                 "sdl3_gl too (docs/examples.md, \"Authoring a sprite shader\")\n";
  } else {
    sprite_shader::options opts;
    for (const baked::shader_param_record& p : manifest.params)
      opts.params.push_back({p.name, p.component_count});
    opts.textures = manifest.textures;
    std::vector<std::string> names = opts.textures;
    for (const post::param_decl& p : opts.params)
      names.push_back(p.name);
    std::sort(names.begin(), names.end());
    for (size_t i = 0; i < names.size(); ++i) {
      if (!sprite_shader::is_valid_declared_name(names[i])) {
        error = "invalid parameter or texture name \"" + names[i] + "\" (a GLSL identifier, not reserved)";
        return false;
      }
      if (i > 0 && names[i] == names[i - 1]) {
        error = "\"" + names[i] + "\" is both a parameter and a texture";
        return false;
      }
    }
    if (validator_available(glslang_validator_path_, input.output_dir / (input.output_name + ".validator.log")))
      unit.validator_path = glslang_validator_path_;
    if (!compile_spirv(unit, sprite_shader::build_shader(post::dialect::glsl450, opts, source), spv_out, error) ||
        !write_glsl(unit, sprite_shader::build_shader(post::dialect::glsl330, opts, source), glsl_out, error))
      return false;
    manifest.fragment_glsl = glsl_out.filename().string();
    manifest.prelude_version = sprite_shader::kPreludeVersion;
  }

  std::filesystem::path manifest_out = input.output_dir / (input.output_name + ".shader");
  if (!baked::write_file(manifest_out, baked::encode_shader(manifest), error))
    return false;
  outputs.push_back(manifest_out); // primary: names the thumbnail
  outputs.push_back(spv_out);
  if (!glsl_out.empty()) {
    outputs.push_back(glsl_out);
  } else {
    std::error_code ec; // an earlier bake of the newer form
    std::filesystem::remove(input.output_dir / (input.output_name + ".frag.glsl"), ec);
  }
  return true;
}

void register_shader_toolchain(
    toolchain_registry& registry,
    std::string glslc_path) {
  registry.register_toolchain(
      std::make_shared<shader_toolchain>(std::move(glslc_path)));
}

} // namespace bdg::genie::toolchains
