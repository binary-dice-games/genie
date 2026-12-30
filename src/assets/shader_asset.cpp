// MIT License © 2026 Binary Dice Games
/// @file shader_asset.cpp
/// @brief Registers ShaderParamDesc/ShaderTextureDesc/ShaderAsset in the
///        "genie" bison namespace, and implements shader_asset's binary
///        manifest loading (spec/03_assets/DESIGN.md's "Sprite shaders"
///        section).
#include "src/assets/shader_asset.hpp"
#include "src/baked/baked_shader.hpp"
#include "src/logging/genie_log.hpp"
#include "src/packaging/vfs.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/render/sprite_shader_prelude.hpp"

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
  auto data = vfs::read_all(base_dir / rel);
  if (!data || data->empty())
    return false;
  out.assign(data->begin(), data->end());
  return true;
}

/// @brief Builds the index-keyed `"params"` array on @p sa from the baked
///        manifest's parameters. Assigning a `std::string` `"usage"` value
///        into a freshly-instantiated `shader_param_desc`'s already-
///        `int32_t`+`Enum`-attributed `"usage"` field auto-parses it via
///        `field::operator=`'s existing `Enum`-coercion path
///        (`bison_object.hpp`) -- no manual string parsing needed here.
void populate_params(shader_asset& sa, const std::vector<baked::shader_param_record>& params) {
  auto params_array = dynamic_ptr{key_t{0U}, {}};
  size_t idx = 0;
  for (const auto& p : params) {
    auto desc = dynamic::instantiate<shader_param_desc>("genie"_key, "ShaderParamDesc"_key);
    (*desc)["name"_key] = p.name;
    (*desc)["component_count"_key] = p.component_count;
    (*desc)["default_value"_key] = p.default_value;
    (*desc)["usage"_key] = p.usage;
    (*params_array)[idx++] = dynamic_ptr{desc};
  }
  sa["params"_key] = params_array;
}

/// @brief Builds the index-keyed `"textures"` array on @p sa, mirroring
///        `populate_params()` for `shader_texture_desc`.
void populate_textures(shader_asset& sa, const std::vector<std::string>& textures) {
  auto textures_array = dynamic_ptr{key_t{0U}, {}};
  size_t idx = 0;
  for (const auto& name : textures) {
    auto desc = dynamic::instantiate<shader_texture_desc>("genie"_key, "ShaderTextureDesc"_key);
    (*desc)["name"_key] = name;
    (*textures_array)[idx++] = dynamic_ptr{desc};
  }
  sa["textures"_key] = textures_array;
}

} // namespace

bool shader_asset::load_contents(const std::filesystem::path& resolved_path) {
  auto bytes = vfs::read_all(resolved_path);
  if (!bytes || bytes->empty())
    return false;
  baked::shader_data manifest;
  try {
    manifest = baked::decode_shader(reinterpret_cast<const uint8_t*>(bytes->data()), bytes->size());
  } catch (const std::exception& e) {
    log_error(kLogAssets, resolved_path.string() + ": " + e.what());
    return false;
  }

  std::filesystem::path base_dir = resolved_path.parent_path();
  if (!manifest.fragment_glsl.empty() && manifest.prelude_version != sprite_shader::kPreludeVersion) {
    log_error(kLogAssets, resolved_path.string() + ": baked for another version of genie; rebake it");
    return false;
  }
  std::vector<uint8_t> glsl;
  if (!try_load_sibling_bytes(base_dir, manifest.fragment_spv, fragment_spv_) ||
      !try_load_sibling_bytes(base_dir, manifest.fragment_glsl, glsl))
    return false;
  fragment_glsl_.assign(glsl.begin(), glsl.end());
  if (fragment_spv_.empty())
    return false; // No usable fragment shader.

  (*this)["fragment_spv_path"_key] = manifest.fragment_spv;
  populate_params(*this, manifest.params);
  populate_textures(*this, manifest.textures);
  revision_ = next_revision();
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
          attr<Description>("The uniform's name; also the field key synthesized on a mesh's "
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
          attr<Description>("Custom is authored on the mesh; every other value is computed "
                            "fresh each frame by the renderer from scene/render state."),
          attr<Enum>(Enum::table{
              {"Custom", static_cast<int32_t>(ShaderParamUsage::Custom)},
              {"Time", static_cast<int32_t>(ShaderParamUsage::Time)},
              {"CameraPosition", static_cast<int32_t>(ShaderParamUsage::CameraPosition)},
              {"ViewportSize", static_cast<int32_t>(ShaderParamUsage::ViewportSize)},
              {"PrimaryLightPosition", static_cast<int32_t>(ShaderParamUsage::PrimaryLightPosition)},
              {"PrimaryLightColor", static_cast<int32_t>(ShaderParamUsage::PrimaryLightColor)},
              {"PrimaryLightIntensity", static_cast<int32_t>(ShaderParamUsage::PrimaryLightIntensity)},
              {"ImageRect", static_cast<int32_t>(ShaderParamUsage::ImageRect)},
          })});
  // Optional editor metadata (spec/34_post_processing/DESIGN.md section 5.2):
  // only changes the Inspector widget; the uniform is always 1-4 floats.
  proto->addField("display_name"_rkey, field{std::string{}, attr<DisplayName>("Display Name")});
  proto->addField("description"_rkey, field{std::string{}, attr<DisplayName>("Description")});
  proto->addField("min"_rkey, field{float{0.0f}, attr<DisplayName>("Min")});
  proto->addField("max"_rkey, field{float{1.0f}, attr<DisplayName>("Max")});
  proto->addField(
      "kind"_rkey,
      field{
          std::string{"Float"},
          attr<DisplayName>("Kind"),
          attr<Description>("Inspector widget: Float, Color, Bool, Int, Enum, Direction or WorldPosition.")});
  proto->addField(
      "options"_rkey,
      field{std::string{}, attr<DisplayName>("Options"), attr<Description>("Enum labels, separated by '|'.")});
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
          attr<Description>("The sampler's name; also the field key synthesized on a mesh's "
                            "\"shader_textures\". Bound at sampler binding 2+, in declared order, "
                            "after the fixed albedo/normal textures (bindings 0-1).")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Shader Texture Desc"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("One declared additional texture sampler slot on a shader_asset, appended "
                        "after the fixed albedo/normal textures."));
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
      attr<Description>("A sprite shader: a geometry-pass fragment shader, with declared parameter/texture "
                        "slots bound to a mesh's fields via reflection."));
  dynamic::addClass(
      "genie"_key, std::move(proto), "Asset"_key, dynamic::make_factory<shader_asset>("genie"_key, "ShaderAsset"_key));
}

} // namespace bdg::genie
