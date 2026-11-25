// MIT License © 2026 Binary Dice Games
/// @file shader_toolchain.cpp
#include "src/toolchains/shader_toolchain.hpp"

#include "src/toolchains/json_write.hpp"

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

/// @brief Renders a `shader_param_desc`'s `"default_value"` field, which
///        parses as `vector<float>` or `vector<int32_t>` depending on
///        whether every value in the source JSON happened to be
///        integer-valued (the same ambiguity `shader_asset.cpp`'s
///        `read_float_array()` documents and works around).
std::string serialize_default_value(const dynamic_ptr& entry) {
  std::ostringstream oss;
  oss << "[";
  bool first = true;
  if (const auto* f =
          entry->findField<std::vector<float>>("default_value"_key)) {
    for (float v : *f) {
      if (!first)
        oss << ", ";
      oss << v;
      first = false;
    }
  } else if (
      const auto* fi =
          entry->findField<std::vector<int32_t>>("default_value"_key)) {
    for (int32_t v : *fi) {
      if (!first)
        oss << ", ";
      oss << v;
      first = false;
    }
  }
  oss << "]";
  return oss.str();
}

/// @brief Renders a `.meta` file's `"shader_params"` array (a plain,
///        untyped-by-class array of objects shaped like
///        `shader_param_desc`'s fields) as a JSON array of
///        `{"name", "component_count", "default_value", "usage"}` objects
///        -- exactly what `shader_asset.cpp`'s `populate_params()` expects
///        to parse back.
///
/// Hand-written rather than routed through `bison::extensions::to_json()`:
/// that function always renders a `dynamic` as a JSON *object*, even one
/// built index-keyed like this array (`bison.cpp`'s `dynamic_to_json()`
/// doc comment -- "numeric-indexed fields are keyed by their resolved
/// index name, not rendered as a JSON array"), and resolves field *names*
/// through the global `_rkey`/`DisplayName` registry
/// (`lookup_registered_key_name()`), which is unrelated to -- and would
/// silently rename -- this manifest's fixed on-disk schema. Neither behavior is
/// what a machine-readable manifest round-tripped by
/// `shader_asset::load_contents()` needs.
std::string serialize_params(const dynamic_ptr& arr) {
  std::ostringstream oss;
  oss << "[";
  if (arr) {
    bool first = true;
    for (size_t i = 0; i < arr->size(); ++i) {
      field& f = (*arr)[i];
      if (!f.is<dynamic_ptr>())
        continue;
      dynamic_ptr entry = f.as<dynamic_ptr>();
      if (!entry)
        continue;
      if (!first)
        oss << ", ";
      first = false;
      oss << "{" << "\"name\": "
          << json_string(entry->get_as<std::string>("name"_key, "")) << ", "
          << "\"component_count\": "
          << entry->get_as<int32_t>("component_count"_key, 1) << ", "
          << "\"default_value\": " << serialize_default_value(entry) << ", "
          << "\"usage\": "
          << json_string(entry->get_as<std::string>("usage"_key, "Custom"))
          << "}";
    }
  }
  oss << "]";
  return oss.str();
}

/// @brief Same idea as `serialize_params()`, for `"shader_textures"` (each
///        entry is just `{"name"}`, matching `shader_texture_desc`).
std::string serialize_textures(const dynamic_ptr& arr) {
  std::ostringstream oss;
  oss << "[";
  if (arr) {
    bool first = true;
    for (size_t i = 0; i < arr->size(); ++i) {
      field& f = (*arr)[i];
      if (!f.is<dynamic_ptr>())
        continue;
      dynamic_ptr entry = f.as<dynamic_ptr>();
      if (!entry)
        continue;
      if (!first)
        oss << ", ";
      first = false;
      oss << "{\"name\": "
          << json_string(entry->get_as<std::string>("name"_key, "")) << "}";
    }
  }
  oss << "]";
  return oss.str();
}

} // namespace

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

  std::string es300_rel;
  if (auto es300_it = input.sources.find("fragment_es300");
      es300_it != input.sources.end()) {
    std::filesystem::path es300_out =
        input.output_dir / (input.output_name + ".frag.es300");
    std::filesystem::copy_file(
        es300_it->second,
        es300_out,
        std::filesystem::copy_options::overwrite_existing,
        ec);
    if (ec) {
      error =
          "failed copying " + es300_it->second.string() + ": " + ec.message();
      return false;
    }
    outputs.push_back(es300_out);
    es300_rel = es300_out.filename().string();
  }

  dynamic_ptr params_arr, textures_arr;
  if (input.meta) {
    if (const auto* p = input.meta->findField<dynamic_ptr>("shader_params"_key))
      params_arr = *p;
    if (const auto* t =
            input.meta->findField<dynamic_ptr>("shader_textures"_key))
      textures_arr = *t;
  }

  std::ostringstream manifest;
  manifest << "{\n"
           << "  \"fragment_spv\": " << json_string(spv_out.filename().string())
           << ",\n"
           << "  \"fragment_es300\": " << json_string(es300_rel) << ",\n"
           << "  \"params\": " << serialize_params(params_arr) << ",\n"
           << "  \"textures\": " << serialize_textures(textures_arr) << "\n"
           << "}\n";

  std::filesystem::path manifest_out =
      input.output_dir / (input.output_name + ".shader.json");
  std::ofstream manifest_file(manifest_out, std::ios::trunc);
  manifest_file << manifest.str();
  if (!manifest_file) {
    error = "failed writing " + manifest_out.string();
    return false;
  }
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
