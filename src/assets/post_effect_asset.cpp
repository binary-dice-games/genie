// MIT License © 2026 Binary Dice Games
/// @file post_effect_asset.cpp
/// @brief Implements post_effect_asset's manifest loading and registers its
///        bison classes (spec/34_post_processing/DESIGN.md section 3.1).
#include "src/assets/post_effect_asset.hpp"
#include "src/packaging/vfs.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/shader_asset.hpp"
#include "src/baked/baked_postfx.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/logging/genie_log.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <set>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

bool is_safe_relative_path(const std::string& rel) {
  std::filesystem::path p{rel};
  if (rel.empty() || p.is_absolute())
    return false;
  for (const auto& part : p) {
    if (part == "..")
      return false;
  }
  return true;
}

bool read_file(const std::filesystem::path& path, std::string& out) {
  auto data = vfs::read_all(path);
  if (!data)
    return false;
  out = std::move(*data);
  return true;
}

/// @brief Builds an effect (non-preset) definition from its manifest @p m
///        into @p def, loading each pass's shader files from @p base_dir.
///        Validates DESIGN 3.1's invariants.
bool parse_definition(const baked::postfx_data& m, const std::filesystem::path& base_dir, post::effect_definition& def) {
  def.display_name = m.display_name;
  def.description = m.description;
  def.category = m.category.empty() ? "Effects" : m.category;
  if (m.stage != "Scene" && m.stage != "Final")
    return false;
  def.stage = m.stage == "Scene" ? post::effect_stage::Scene : post::effect_stage::Final;
  def.history = m.history;
  def.feedback = m.feedback;
  if (def.history < 0 || def.history > 4)
    return false;

  std::set<std::string> names;
  for (const auto& p : m.params) {
    post::param_def param;
    param.name = p.name;
    param.components = p.component_count;
    if (!post::is_valid_declared_name(param.name) || param.components < 1 || param.components > 4 ||
        !names.insert(param.name).second)
      return false;
    for (size_t c = 0; c < p.default_value.size() && c < 4; ++c)
      param.default_value[c] = p.default_value[c];
    param.display_name = p.display_name.empty() ? p.name : p.display_name;
    param.description = p.description;
    param.kind = p.kind;
    param.has_range = p.has_range;
    param.min = p.min;
    param.max = p.max;
    param.options = p.options;
    def.params.push_back(std::move(param));
  }

  for (const auto& t : m.textures) {
    post::texture_def tex;
    tex.name = t.name;
    if (!post::is_valid_declared_name(tex.name) || !names.insert(tex.name).second)
      return false;
    tex.default_path = t.default_path;
    tex.display_name = t.display_name.empty() ? t.name : t.display_name;
    tex.description = t.description;
    tex.filter = t.filter == "Nearest" ? texture_filter::Nearest : texture_filter::Linear;
    tex.wrap = t.wrap == "Repeat" ? texture_wrap::Repeat : texture_wrap::Clamp;
    def.textures.push_back(std::move(tex));
  }

  if (m.passes.empty() || m.passes.size() > static_cast<size_t>(post::kMaxEffectPasses))
    return false;
  std::set<std::string> pass_names;
  for (size_t i = 0; i < m.passes.size(); ++i) {
    const auto& p = m.passes[i];
    post::pass_def pass;
    pass.name = p.name;
    if (!post::is_valid_declared_name(pass.name) || !pass_names.insert(pass.name).second)
      return false;
    if (p.viewport_scale)
      pass.viewport_scale = true;
    else if (p.scale > 0.0f)
      pass.scale = p.scale;
    else
      return false;
    pass.format = p.format == "LDR" ? post::pass_format::LDR
        : p.format == "HDR"         ? post::pass_format::HDR
                                    : post::pass_format::Auto;
    for (const std::string& name : p.inputs) {
      const bool known = post::is_builtin_input(name) || def.find_texture(name) >= 0 ||
          (post::is_pass_input(name) && pass_names.count(name.substr(5)) && name.substr(5) != pass.name);
      if (!known)
        return false;
      pass.inputs.push_back(name);
    }
    if (pass.inputs.size() > static_cast<size_t>(post::kMaxPassInputs))
      return false;
    const bool last = i + 1 == m.passes.size();
    if (last && std::find(pass.inputs.begin(), pass.inputs.end(), "source") == pass.inputs.end())
      return false; // pp_finish() needs it (the toolchain always adds it)

    if (p.fragment_spv.empty() && p.fragment_glsl.empty())
      return false;
    if (!p.fragment_spv.empty()) {
      std::string bytes;
      if (!is_safe_relative_path(p.fragment_spv) || !read_file(base_dir / p.fragment_spv, bytes) || bytes.empty())
        return false;
      pass.fragment_spv.assign(bytes.begin(), bytes.end());
    }
    if (!p.fragment_glsl.empty()) {
      if (!is_safe_relative_path(p.fragment_glsl) || !read_file(base_dir / p.fragment_glsl, pass.fragment_glsl) ||
          pass.fragment_glsl.empty())
        return false;
    }
    def.passes.push_back(std::move(pass));
  }
  return true;
}

std::string join(const std::vector<std::string>& items, char separator) {
  std::string out;
  for (size_t i = 0; i < items.size(); ++i) {
    if (i)
      out += separator;
    out += items[i];
  }
  return out;
}

const char* kind_label(const std::string& kind) {
  return kind.c_str();
}

} // namespace

bool post_effect_asset::load_contents(const std::filesystem::path& resolved_path) {
  std::string text;
  if (!read_file(resolved_path, text) || text.empty())
    return false;
  baked::postfx_data m;
  try {
    m = baked::decode_postfx(reinterpret_cast<const uint8_t*>(text.data()), text.size());
  } catch (const std::exception& e) {
    log_error(kLogAssets, resolved_path.string() + ": " + e.what());
    return false;
  }
  if (m.prelude_version != post::kPreludeVersion) {
    log_error(kLogAssets, resolved_path.string() + ": built for another shader prelude (rebuild the assets)");
    return false; // a stale bake (spec/34 DESIGN 5.4)
  }

  // A reload (an edit in the Inspector) starts over.
  preset_ = {};
  merged_from_ = nullptr;
  base_asset_.reset();

  if (m.is_preset()) {
    base_ = m.base;
    preset_display_name_ = m.display_name;
    preset_description_ = m.description;
    preset_category_ = m.category;
    for (const auto& [name, value] : m.param_values)
      preset_.params[name] = value;
    for (const auto& [name, value] : m.texture_values)
      preset_.textures[name] = value;
    (*this)["base"_key] = base_;
    (*this)["display_name"_key] = preset_display_name_;
    (*this)["description"_key] = preset_description_;
    (*this)["category"_key] = preset_category_;
    return true;
  }

  auto def = std::make_shared<post::effect_definition>();
  if (!parse_definition(m, resolved_path.parent_path(), *def))
    return false;

  // Reflection mirror (Inspector, MCP): the same declaration as bison fields.
  (*this)["display_name"_key] = def->display_name;
  (*this)["description"_key] = def->description;
  (*this)["category"_key] = def->category;
  (*this)["stage"_key] = static_cast<int32_t>(def->stage);
  (*this)["history"_key] = def->history;
  (*this)["feedback"_key] = def->feedback;
  auto params = dynamic_ptr{key_t{0U}, {}};
  for (size_t i = 0; i < def->params.size(); ++i) {
    const post::param_def& p = def->params[i];
    auto desc = dynamic::instantiate<shader_param_desc>("genie"_key, "ShaderParamDesc"_key);
    (*desc)["name"_key] = p.name;
    (*desc)["component_count"_key] = p.components;
    (*desc)["default_value"_key] =
        std::vector<float>(p.default_value.begin(), p.default_value.begin() + p.components);
    (*desc)["display_name"_key] = p.display_name;
    (*desc)["description"_key] = p.description;
    (*desc)["kind"_key] = std::string{kind_label(p.kind)};
    if (p.has_range) {
      (*desc)["min"_key] = p.min;
      (*desc)["max"_key] = p.max;
    }
    (*desc)["options"_key] = join(p.options, '|');
    (*params)[i] = dynamic_ptr{desc};
  }
  (*this)["params"_key] = params;
  auto textures = dynamic_ptr{key_t{0U}, {}};
  for (size_t i = 0; i < def->textures.size(); ++i) {
    const post::texture_def& t = def->textures[i];
    auto desc = dynamic::instantiate<post_texture_desc>("genie"_key, "PostTextureDesc"_key);
    (*desc)["name"_key] = t.name;
    (*desc)["default"_key] = t.default_path;
    (*desc)["filter"_key] = std::string{t.filter == texture_filter::Nearest ? "Nearest" : "Linear"};
    (*desc)["wrap"_key] = std::string{t.wrap == texture_wrap::Repeat ? "Repeat" : "Clamp"};
    (*textures)[i] = dynamic_ptr{desc};
  }
  (*this)["textures"_key] = textures;
  auto passes = dynamic_ptr{key_t{0U}, {}};
  for (size_t i = 0; i < def->passes.size(); ++i) {
    const post::pass_def& p = def->passes[i];
    auto desc = dynamic::instantiate<post_pass_desc>("genie"_key, "PostPassDesc"_key);
    (*desc)["name"_key] = p.name;
    (*desc)["scale"_key] = p.viewport_scale ? 0.0f : p.scale;
    (*desc)["viewport_scale"_key] = p.viewport_scale;
    (*desc)["format"_key] = static_cast<int32_t>(p.format);
    (*desc)["inputs"_key] = join(p.inputs, ',');
    (*passes)[i] = dynamic_ptr{desc};
  }
  (*this)["passes"_key] = passes;
  definition_ = std::move(def);
  return true;
}

std::shared_ptr<const post::effect_definition> post_effect_asset::definition() const {
  auto lk = read_lock();
  return definition_;
}

bool post_effect_asset::is_preset() const {
  auto lk = read_lock();
  return !base_.empty();
}

std::string post_effect_asset::base_path() const {
  auto lk = read_lock();
  return base_;
}

std::shared_ptr<const post::effect_definition> post_effect_asset::resolved_definition(asset_manager& manager) {
  if (state().id != "loaded"_key.id)
    return nullptr;
  std::string base;
  {
    auto lk = read_lock();
    if (base_.empty())
      return definition_;
    base = base_;
  }
  if (!base_asset_)
    base_asset_ = manager.load(base, "PostEffectAsset"_key);
  auto* base_effect = dynamic_cast<post_effect_asset*>(base_asset_.get());
  if (!base_effect || base_effect->state().id != "loaded"_key.id)
    return nullptr;
  std::shared_ptr<const post::effect_definition> base_def = base_effect->definition();
  if (!base_def)
    return nullptr; // a preset of a preset (one level only)
  if (base_def.get() != merged_from_) {
    auto lk = read_lock();
    merged_ = std::make_shared<post::effect_definition>(
        post::apply_preset(*base_def, preset_, preset_display_name_, preset_description_, preset_category_));
    merged_from_ = base_def.get();
  }
  return merged_;
}

void register_post_effect_asset() {
  {
    auto proto = dynamic_ptr{"PostPassDesc"_rkey, {}};
    proto->addField("name"_rkey, field{std::string{}, attr<DisplayName>("Name")});
    proto->addField("scale"_rkey,
        field{float{1.0f}, attr<DisplayName>("Scale"),
            attr<Description>("Output size relative to the effect's input (0 with viewport_scale).")});
    proto->addField("viewport_scale"_rkey,
        field{false, attr<DisplayName>("Viewport Scale"), attr<Description>("Renders at the Viewport's size.")});
    proto->addField("format"_rkey,
        field{int32_t{0}, attr<DisplayName>("Format"), attr<Enum>(Enum::table{{"Auto", 0}, {"LDR", 1}, {"HDR", 2}})});
    proto->addField("inputs"_rkey,
        field{std::string{}, attr<DisplayName>("Inputs"),
            attr<Description>("Comma-separated samplers in binding order (spec/34 DESIGN 3.3).")});
    (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Post Pass Desc"));
    dynamic::addClass("genie"_key, std::move(proto), key_t{0U},
        dynamic::make_factory<post_pass_desc>("genie"_key, "PostPassDesc"_key));
  }
  {
    auto proto = dynamic_ptr{"PostTextureDesc"_rkey, {}};
    proto->addField("name"_rkey, field{std::string{}, attr<DisplayName>("Name")});
    proto->addField("default"_rkey,
        field{std::string{}, attr<DisplayName>("Default"), attr<Description>("Texture asset path.")});
    proto->addField("filter"_rkey, field{std::string{"Linear"}, attr<DisplayName>("Filter")});
    proto->addField("wrap"_rkey, field{std::string{"Clamp"}, attr<DisplayName>("Wrap")});
    (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Post Texture Desc"));
    dynamic::addClass("genie"_key, std::move(proto), key_t{0U},
        dynamic::make_factory<post_texture_desc>("genie"_key, "PostTextureDesc"_key));
  }

  auto proto = dynamic_ptr{"PostEffectAsset"_rkey, {}};
  proto->addField("display_name"_rkey, field{std::string{}, attr<DisplayName>("Display Name"), attr<Category>("Effect")});
  proto->addField("description"_rkey, field{std::string{}, attr<DisplayName>("Description"), attr<Category>("Effect")});
  proto->addField("category"_rkey, field{std::string{}, attr<DisplayName>("Category"), attr<Category>("Effect")});
  proto->addField("stage"_rkey,
      field{int32_t{1}, attr<DisplayName>("Stage"),
          attr<Description>("Scene: before the resolve (linear/HDR); Final: after it (display colour)."),
          attr<Enum>(Enum::table{{"Scene", 0}, {"Final", 1}}), attr<Category>("Effect")});
  proto->addField("history"_rkey,
      field{int32_t{0}, attr<DisplayName>("History"), attr<Description>("Earlier final frames sampled (0-4)."),
          attr<Category>("Effect")});
  proto->addField("feedback"_rkey,
      field{false, attr<DisplayName>("Feedback"), attr<Description>("Samples its own previous output."),
          attr<Category>("Effect")});
  proto->addField("base"_rkey,
      field{std::string{}, attr<DisplayName>("Base"), attr<Description>("Preset only: the base effect's path."),
          attr<Category>("Effect")});
  proto->addField("params"_rkey, field{dynamic_ptr{}, attr<DisplayName>("Params"), attr<Category>("Content")});
  proto->addField("textures"_rkey, field{dynamic_ptr{}, attr<DisplayName>("Textures"), attr<Category>("Content")});
  proto->addField("passes"_rkey, field{dynamic_ptr{}, attr<DisplayName>("Passes"), attr<Category>("Content")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Post Effect Asset"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("shader")));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A post-processing effect a camera stacks in its \"post_effects\" slots."));
  dynamic::addClass("genie"_key, std::move(proto), "Asset"_key,
      dynamic::make_factory<post_effect_asset>("genie"_key, "PostEffectAsset"_key));
}

} // namespace bdg::genie
