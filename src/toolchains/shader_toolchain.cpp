// MIT License © 2026 Binary Dice Games
/// @file shader_toolchain.cpp
#include "src/toolchains/shader_toolchain.hpp"

#include "src/baked/baked_file.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <system_error>

namespace bdg::genie::toolchains {

using namespace bdg::bison;

namespace {

/// @brief Wraps @p s in double quotes for use as one `std::system()` shell
///        argument. Good enough for ordinary project-relative asset paths
///        (this tool only ever runs against the local checked-in `assets/`
///        tree, not untrusted input); does not attempt to escape an
///        embedded `"`.
std::string quote(const std::filesystem::path& p) {
  return "\"" + p.string() + "\"";
}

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

shader_toolchain::shader_toolchain(std::string glslc_path)
    : glslc_path_(std::move(glslc_path)) {}

bool shader_toolchain::process(
    const toolchain_input& input,
    std::vector<std::filesystem::path>& outputs,
    std::string& error) const {
  auto fragment_it = input.sources.find("fragment");
  if (fragment_it == input.sources.end()) {
    error = "shader toolchain requires a \"fragment\" source role";
    return false;
  }

  std::filesystem::path spv_out =
      input.output_dir / (input.output_name + ".frag.spv");
  std::string command = quote(glslc_path_) + " -fshader-stage=fragment " +
      quote(fragment_it->second) + " -o " + quote(spv_out);
#ifdef _WIN32
  // cmd /c strips the first and last quote of a command that starts with a
  // quote, so wrap the whole command in one more pair.
  command = "\"" + command + "\"";
#endif
  int ret = std::system(command.c_str());
  std::error_code ec;
  auto spv_size = std::filesystem::file_size(spv_out, ec);
  if (ret != 0 || ec || spv_size == 0) {
    error = "glslc failed compiling " + fragment_it->second.string() +
        " (exit code " + std::to_string(ret) + ")";
    return false;
  }
  outputs.push_back(spv_out);

  baked::shader_data manifest;
  try {
    manifest = shader_manifest_from_meta(input.meta, spv_out.filename().string());
  } catch (const std::exception& e) {
    error = (input.meta_path.empty() ? input.output_name : input.meta_path.string()) + ": " + e.what();
    return false;
  }
  std::filesystem::path manifest_out = input.output_dir / (input.output_name + ".shader");
  if (!baked::write_file(manifest_out, baked::encode_shader(manifest), error))
    return false;
  outputs.push_back(manifest_out);

  return true;
}

void register_shader_toolchain(
    toolchain_registry& registry,
    std::string glslc_path) {
  registry.register_toolchain(
      std::make_shared<shader_toolchain>(std::move(glslc_path)));
}

} // namespace bdg::genie::toolchains
