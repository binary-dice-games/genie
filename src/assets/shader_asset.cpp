// MIT License © 2026 Binary Dice Games
/// @file shader_asset.cpp
/// @brief Registers ShaderParamDesc/ShaderTextureDesc/ShaderAsset in the
///        "genie" bison namespace, and implements shader_asset's JSON
///        manifest loading (spec/03_assets/DESIGN.md's "Material shaders"
///        section).
#include "src/assets/shader_asset.hpp"
#include "src/editor/editor_icons.hpp"

#include <fstream>
#include <iterator>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// @brief Rejects a manifest-declared sub-path that could escape the
///        manifest's own containing directory: an absolute path, or one
///        containing a ".." component. `shader_asset::load_contents()` has
///        no access to the session's `wish::file_service`/resource_dir
///        (see `asset::load_contents()`'s doc comment on the single-path
///        contract every `load_contents()` override gets), so this is a
///        local, best-effort guard rather than the full sandbox resolver
///        other asset kinds get from their caller.
bool is_safe_relative_path(const std::string& rel) {
  std::filesystem::path p{rel};
  if (p.is_absolute())
    return false;
  for (const auto& part : p) {
    if (part == "..")
      return false;
  }
  return true;
}

/// @brief Reads `base_dir / rel` as raw bytes into @p out.
/// @return `true` if @p rel is empty (nothing declared for this stage --
///         not an error) or was read successfully; `false` if @p rel is
///         unsafe (see `is_safe_relative_path()`) or unreadable/empty.
bool try_load_sibling_bytes(
    const std::filesystem::path& base_dir, const std::string& rel, std::vector<uint8_t>& out) {
  if (rel.empty())
    return true;
  if (!is_safe_relative_path(rel))
    return false;
  std::ifstream file(base_dir / rel, std::ios::binary);
  std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  if (!file || bytes.empty())
    return false;
  out = std::move(bytes);
  return true;
}

/// @brief Reads `base_dir / rel` as text into @p out. Same contract as
///        `try_load_sibling_bytes()`.
bool try_load_sibling_text(const std::filesystem::path& base_dir, const std::string& rel, std::string& out) {
  if (rel.empty())
    return true;
  if (!is_safe_relative_path(rel))
    return false;
  std::ifstream file(base_dir / rel, std::ios::binary);
  std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  if (!file || text.empty())
    return false;
  out = std::move(text);
  return true;
}

/// @brief Reads a parsed-JSON array field that round-trips as either
///        `std::vector<int32_t>` or `std::vector<float>` -- an
///        all-integer-valued JSON array (e.g. `[0,0,0]`) parses as the
///        former even when a float vector was intended, see
///        `bison.cpp`'s `from_json_array_field()` -- uniformly as
///        `std::vector<float>`.
std::vector<float> read_float_array(const dynamic& parsed, key_t key) {
  if (const auto* f = parsed.findField<std::vector<float>>(key))
    return *f;
  if (const auto* fi = parsed.findField<std::vector<int32_t>>(key)) {
    std::vector<float> out;
    out.reserve(fi->size());
    for (int32_t v : *fi)
      out.push_back(static_cast<float>(v));
    return out;
  }
  return {};
}

/// @brief Builds the index-keyed `"params"` array on @p sa from the parsed
///        manifest's own `"params"` array (a plain JSON array of objects,
///        each shaped like `shader_param_desc`'s fields). Assigning a
///        `std::string` `"usage"` value into a freshly-instantiated
///        `shader_param_desc`'s already-`int32_t`+`Enum`-attributed
///        `"usage"` field auto-parses it via `field::operator=`'s existing
///        `Enum`-coercion path (`bison_object.hpp`) -- no manual string
///        parsing needed here.
void populate_params(shader_asset& sa, const dynamic_ptr& raw_params) {
  auto params_array = dynamic_ptr{key_t{0U}, {}};
  if (raw_params) {
    size_t idx = 0;
    for (size_t i = 0; i < raw_params->size(); ++i) {
      field& entry_field = (*raw_params)[i];
      if (!entry_field.is<dynamic_ptr>())
        continue;
      dynamic_ptr entry = entry_field.as<dynamic_ptr>();
      if (!entry)
        continue;

      auto desc = dynamic::instantiate<shader_param_desc>("genie"_key, "ShaderParamDesc"_key);
      (*desc)["name"_key] = entry->get_as<std::string>("name"_key, "");
      (*desc)["component_count"_key] = entry->get_as<int32_t>("component_count"_key, 1);
      (*desc)["default_value"_key] = read_float_array(*entry, "default_value"_key);
      (*desc)["usage"_key] = entry->get_as<std::string>("usage"_key, "Custom");
      (*params_array)[idx++] = dynamic_ptr{desc};
    }
  }
  sa["params"_key] = params_array;
}

/// @brief Builds the index-keyed `"textures"` array on @p sa, mirroring
///        `populate_params()` for `shader_texture_desc`.
void populate_textures(shader_asset& sa, const dynamic_ptr& raw_textures) {
  auto textures_array = dynamic_ptr{key_t{0U}, {}};
  if (raw_textures) {
    size_t idx = 0;
    for (size_t i = 0; i < raw_textures->size(); ++i) {
      field& entry_field = (*raw_textures)[i];
      if (!entry_field.is<dynamic_ptr>())
        continue;
      dynamic_ptr entry = entry_field.as<dynamic_ptr>();
      if (!entry)
        continue;

      auto desc = dynamic::instantiate<shader_texture_desc>("genie"_key, "ShaderTextureDesc"_key);
      (*desc)["name"_key] = entry->get_as<std::string>("name"_key, "");
      (*textures_array)[idx++] = dynamic_ptr{desc};
    }
  }
  sa["textures"_key] = textures_array;
}

} // namespace

bool shader_asset::load_contents(const std::filesystem::path& resolved_path) {
  std::ifstream file(resolved_path);
  std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  if (!file || text.empty())
    return false;

  dynamic_ptr manifest;
  try {
    manifest = extensions::from_json(text);
  } catch (const std::exception&) {
    return false;
  }
  if (!manifest)
    return false;

  std::filesystem::path base_dir = resolved_path.parent_path();

  std::string fragment_spv_path = manifest->get_as<std::string>("fragment_spv"_key, "");
  std::string fragment_es300_path = manifest->get_as<std::string>("fragment_es300"_key, "");

  bool ok = try_load_sibling_bytes(base_dir, fragment_spv_path, fragment_spv_);
  ok = try_load_sibling_text(base_dir, fragment_es300_path, fragment_es300_source_) && ok;
  if (!ok)
    return false;

  if (fragment_spv_.empty() && fragment_es300_source_.empty())
    return false; // Neither backend has a usable fragment shader.

  (*this)["fragment_spv_path"_key] = fragment_spv_path;
  (*this)["fragment_es300_path"_key] = fragment_es300_path;

  auto* raw_params = manifest->findField<dynamic_ptr>("params"_key);
  populate_params(*this, raw_params ? *raw_params : dynamic_ptr{});
  auto* raw_textures = manifest->findField<dynamic_ptr>("textures"_key);
  populate_textures(*this, raw_textures ? *raw_textures : dynamic_ptr{});

  return true;
}

size_t shader_asset::param_count() const {
  auto lk = read_lock();
  const auto* arr = findField<dynamic_ptr>("params"_key);
  return (arr && *arr) ? (*arr)->size() : 0;
}

shader_param_desc* shader_asset::param_at(size_t i) const {
  auto lk = read_lock();
  const auto* arr = findField<dynamic_ptr>("params"_key);
  if (!arr || !*arr || i >= (*arr)->size())
    return nullptr;
  field& entry_field = (**arr)[i];
  if (!entry_field.is<dynamic_ptr>())
    return nullptr;
  return dynamic_cast<shader_param_desc*>(entry_field.as<dynamic_ptr>().get());
}

size_t shader_asset::texture_count() const {
  auto lk = read_lock();
  const auto* arr = findField<dynamic_ptr>("textures"_key);
  return (arr && *arr) ? (*arr)->size() : 0;
}

shader_texture_desc* shader_asset::texture_at(size_t i) const {
  auto lk = read_lock();
  const auto* arr = findField<dynamic_ptr>("textures"_key);
  if (!arr || !*arr || i >= (*arr)->size())
    return nullptr;
  field& entry_field = (**arr)[i];
  if (!entry_field.is<dynamic_ptr>())
    return nullptr;
  return dynamic_cast<shader_texture_desc*>(entry_field.as<dynamic_ptr>().get());
}

void register_shader_param_desc() {
  auto proto = dynamic_ptr{"ShaderParamDesc"_rkey, {}};
  proto->addField(
      "name"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Name"),
          attr<Description>("The uniform's name; also the field key synthesized on a material's "
                            "\"shader_params\" for a Custom-usage slot, and the name the shader "
                            "source's uniform block is expected to declare.")});
  proto->addField(
      "component_count"_rkey,
      field{
          int32_t{1},
          attr<DisplayName>("Component Count"),
          attr<Description>("1-4: float/vec2/vec3/vec4."),
          attr<Range>(1.0, 4.0),
          attr<Step>(1.0)});
  proto->addField(
      "default_value"_rkey,
      field{
          std::vector<float>{},
          attr<DisplayName>("Default Value"),
          attr<Description>("Default value, sized to component_count.")});
  proto->addField(
      "usage"_rkey,
      field{
          int32_t{static_cast<int32_t>(ShaderParamUsage::Custom)},
          attr<DisplayName>("Usage"),
          attr<Description>("Custom is authored on the material; every other value is computed "
                            "fresh each frame by the renderer from scene/render state."),
          attr<Enum>(Enum::table{
              {"Custom", static_cast<int32_t>(ShaderParamUsage::Custom)},
              {"Time", static_cast<int32_t>(ShaderParamUsage::Time)},
              {"CameraPosition", static_cast<int32_t>(ShaderParamUsage::CameraPosition)},
              {"ViewportSize", static_cast<int32_t>(ShaderParamUsage::ViewportSize)},
              {"PrimaryLightPosition", static_cast<int32_t>(ShaderParamUsage::PrimaryLightPosition)},
              {"PrimaryLightColor", static_cast<int32_t>(ShaderParamUsage::PrimaryLightColor)},
              {"PrimaryLightIntensity", static_cast<int32_t>(ShaderParamUsage::PrimaryLightIntensity)},
          })});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Shader Param Desc"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("One declared scalar/vector uniform parameter slot on a shader_asset."));
  dynamic::addClass(
      "genie"_key, std::move(proto), key_t{0U},
      dynamic::make_factory<shader_param_desc>("genie"_key, "ShaderParamDesc"_key));
}

void register_shader_texture_desc() {
  auto proto = dynamic_ptr{"ShaderTextureDesc"_rkey, {}};
  proto->addField(
      "name"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Name"),
          attr<Description>("The sampler's name; also the field key synthesized on a material's "
                            "\"shader_textures\". Bound at sampler binding 3+, in declared order, "
                            "after the material's fixed albedo/normal/depth textures (bindings 0-2).")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Shader Texture Desc"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("One declared additional texture sampler slot on a shader_asset, appended "
                        "after the material's fixed albedo/normal/depth textures."));
  dynamic::addClass(
      "genie"_key, std::move(proto), key_t{0U},
      dynamic::make_factory<shader_texture_desc>("genie"_key, "ShaderTextureDesc"_key));
}

void register_shader_asset() {
  register_shader_param_desc();
  register_shader_texture_desc();

  auto proto = dynamic_ptr{"ShaderAsset"_rkey, {}};
  proto->addField(
      "fragment_spv_path"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Fragment SPIR-V Path"),
          attr<Description>("Path (relative to this manifest) to pre-compiled SPIR-V for the SDL3 GPU "
                            "backend's fragment stage (paired with the built-in fixed vertex shader). "
                            "Empty means no effect on that backend."),
          attr<Category>("Content")});
  proto->addField(
      "fragment_es300_path"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Fragment ES300 Path"),
          attr<Description>("Path (relative to this manifest) to GLSL ES 300 source for the WebGL2 "
                            "backend's fragment stage. Empty means no effect on that backend."),
          attr<Category>("Content")});
  proto->addField(
      "params"_rkey,
      field{
          dynamic_ptr{},
          attr<DisplayName>("Params"),
          attr<Description>("Declared uniform parameter slots (shader_param_desc), in binding order."),
          attr<Category>("Content")});
  proto->addField(
      "textures"_rkey,
      field{
          dynamic_ptr{},
          attr<DisplayName>("Textures"),
          attr<Description>("Declared texture sampler slots (shader_texture_desc), in binding order."),
          attr<Category>("Content")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Shader Asset"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("shader")));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A per-material geometry-pass fragment shader, with declared parameter/texture "
                        "slots bound to a material's fields via reflection."));
  dynamic::addClass(
      "genie"_key, std::move(proto), "Asset"_key, dynamic::make_factory<shader_asset>("genie"_key, "ShaderAsset"_key));
}

} // namespace bdg::genie
