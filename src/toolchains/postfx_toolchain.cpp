// MIT License © 2026 Binary Dice Games
/// @file postfx_toolchain.cpp
/// @brief Implements the `postfx` toolchain
///        (spec/34_post_processing/DESIGN.md section 5.3).
#include "src/toolchains/postfx_toolchain.hpp"

#include "src/baked/baked_postfx.hpp"
#include "src/render/post_shader_prelude.hpp"
#include "src/toolchains/shader_compile.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <set>

namespace bdg::genie::toolchains {

namespace {

using ojson = nlohmann::ordered_json;

bool json_number_array(const ojson& value, std::vector<float>& out) {
  out.clear();
  if (value.is_number()) {
    out.push_back(value.get<float>());
    return true;
  }
  if (!value.is_array())
    return false;
  for (const ojson& v : value) {
    if (!v.is_number())
      return false;
    out.push_back(v.get<float>());
  }
  return true;
}

/// @brief Validates and normalizes the `"params"` declaration.
bool build_params(const ojson& meta, ojson& out, std::vector<post::param_decl>& decls, std::string& error) {
  out = ojson::array();
  if (!meta.contains("params"))
    return true;
  if (!meta["params"].is_array()) {
    error = "\"params\" must be an array";
    return false;
  }
  std::set<std::string> names;
  for (const ojson& p : meta["params"]) {
    const std::string name = p.value("name", std::string{});
    if (!post::is_valid_declared_name(name)) {
      error = "invalid parameter name \"" + name + "\" (a GLSL identifier, not reserved)";
      return false;
    }
    if (!names.insert(name).second) {
      error = "duplicate parameter \"" + name + "\"";
      return false;
    }
    const int components = p.value("component_count", 1);
    if (components < 1 || components > 4) {
      error = "parameter \"" + name + "\": component_count must be 1-4";
      return false;
    }
    std::vector<float> value;
    if (p.contains("default_value") && !json_number_array(p["default_value"], value)) {
      error = "parameter \"" + name + "\": default_value must be numbers";
      return false;
    }
    value.resize(static_cast<size_t>(components), 0.0f);
    ojson entry;
    entry["name"] = name;
    entry["component_count"] = components;
    entry["default_value"] = value;
    entry["usage"] = "Custom";
    entry["display_name"] = p.value("display_name", name);
    entry["description"] = p.value("description", std::string{});
    if (p.contains("min"))
      entry["min"] = p["min"].get<float>();
    if (p.contains("max"))
      entry["max"] = p["max"].get<float>();
    entry["kind"] = p.value("kind", std::string{components >= 3 && name.find("color") != std::string::npos
                                                      ? "Color"
                                                      : "Float"});
    if (p.contains("options"))
      entry["options"] = p["options"];
    out.push_back(entry);
    decls.push_back({name, components});
  }
  return true;
}

bool build_textures(const ojson& meta, ojson& out, std::set<std::string>& names, std::string& error) {
  out = ojson::array();
  if (!meta.contains("textures"))
    return true;
  if (!meta["textures"].is_array()) {
    error = "\"textures\" must be an array";
    return false;
  }
  for (const ojson& t : meta["textures"]) {
    const std::string name = t.value("name", std::string{});
    if (!post::is_valid_declared_name(name)) {
      error = "invalid texture name \"" + name + "\"";
      return false;
    }
    if (!names.insert(name).second) {
      error = "duplicate texture \"" + name + "\"";
      return false;
    }
    const std::string filter = t.value("filter", std::string{"Linear"});
    const std::string wrap = t.value("wrap", std::string{"Clamp"});
    if ((filter != "Linear" && filter != "Nearest") || (wrap != "Clamp" && wrap != "Repeat")) {
      error = "texture \"" + name + "\": filter must be Linear/Nearest and wrap Clamp/Repeat";
      return false;
    }
    ojson entry;
    entry["name"] = name;
    entry["default"] = t.value("default", std::string{});
    entry["filter"] = filter;
    entry["wrap"] = wrap;
    entry["display_name"] = t.value("display_name", name);
    entry["description"] = t.value("description", std::string{});
    out.push_back(entry);
  }
  return true;
}

/// @brief Whether @p inputs sample `historyN` with N >= @p history (frames
///        the effect did not declare, so the renderer would not keep them).
bool in_history_without_declaration(const std::vector<std::string>& inputs, int history) {
  for (int k = history; k < 4; ++k) {
    if (std::find(inputs.begin(), inputs.end(), "history" + std::to_string(k)) != inputs.end())
      return true;
  }
  return false;
}

/// @brief Encodes the validated JSON manifest @p manifest as the binary
///        `.postfx` at @p path.
bool write_manifest(const std::filesystem::path& path, const ojson& manifest, std::string& error) {
  const auto bytes = baked::encode_postfx(baked::postfx_from_json(manifest.dump()));
  if (!write_text(path, std::string(bytes.begin(), bytes.end()))) {
    error = "failed writing " + path.string();
    return false;
  }
  return true;
}

} // namespace

postfx_toolchain::postfx_toolchain(std::string glslc_path, std::string glslang_validator_path)
    : glslc_path_(std::move(glslc_path)), glslang_validator_path_(std::move(glslang_validator_path)) {}

bool postfx_toolchain::process(
    const toolchain_input& input, std::vector<std::filesystem::path>& outputs, std::string& error) const {
  std::string meta_text;
  if (input.meta_path.empty() || !read_text(input.meta_path, meta_text)) {
    error = "postfx toolchain needs the .meta path";
    return false;
  }
  ojson meta;
  try {
    meta = ojson::parse(meta_text);
  } catch (const std::exception& e) {
    error = std::string("invalid .meta JSON: ") + e.what();
    return false;
  }

  const std::filesystem::path manifest_path = input.output_dir / (input.output_name + ".postfx");

  // ── Preset ────────────────────────────────────────────────────────────────
  if (auto preset_it = input.sources.find("preset"); preset_it != input.sources.end()) {
    std::string preset_text;
    ojson preset;
    try {
      if (!read_text(preset_it->second, preset_text))
        throw std::runtime_error("unreadable");
      preset = ojson::parse(preset_text);
    } catch (const std::exception& e) {
      error = preset_it->second.string() + ": invalid preset JSON (" + e.what() + ")";
      return false;
    }
    const std::string base = preset.value("base", std::string{});
    if (base.empty()) {
      error = preset_it->second.string() + ": a preset needs \"base\" (the base effect's manifest path)";
      return false;
    }
    ojson manifest;
    manifest["prelude_version"] = post::kPreludeVersion;
    manifest["base"] = base;
    for (const char* key : {"display_name", "description", "category"}) {
      if (preset.contains(key))
        manifest[key] = preset[key];
    }
    manifest["param_values"] = preset.value("param_values", ojson::object());
    manifest["texture_values"] = preset.value("texture_values", ojson::object());
    if (!manifest["param_values"].is_object() || !manifest["texture_values"].is_object()) {
      error = preset_it->second.string() + ": param_values/texture_values must be objects";
      return false;
    }
    for (auto& [name, value] : manifest["param_values"].items()) {
      std::vector<float> numbers;
      if (!json_number_array(value, numbers)) {
        error = preset_it->second.string() + ": param_values." + name + " must be numbers";
        return false;
      }
      value = numbers;
    }
    if (!write_manifest(manifest_path, manifest, error))
      return false;
    outputs.push_back(manifest_path);
    return true;
  }

  // ── Effect declaration ─────────────────────────────────────────────────────
  ojson manifest;
  manifest["prelude_version"] = post::kPreludeVersion;
  manifest["display_name"] = meta.value("display_name", input.output_name);
  manifest["description"] = meta.value("description", std::string{});
  manifest["category"] = meta.value("category", std::string{"Effects"});
  const std::string stage = meta.value("stage", std::string{"Final"});
  if (stage != "Scene" && stage != "Final") {
    error = "\"stage\" must be \"Scene\" or \"Final\"";
    return false;
  }
  manifest["stage"] = stage;
  const int history = meta.value("history", 0);
  if (history < 0 || history > 4) {
    error = "\"history\" must be 0-4";
    return false;
  }
  manifest["history"] = history;
  manifest["feedback"] = meta.value("feedback", false);

  std::vector<post::param_decl> param_decls;
  ojson params_json;
  if (!build_params(meta, params_json, param_decls, error))
    return false;
  manifest["params"] = params_json;

  std::set<std::string> texture_names;
  ojson textures_json;
  if (!build_textures(meta, textures_json, texture_names, error))
    return false;
  manifest["textures"] = textures_json;

  if (!meta.contains("passes") || !meta["passes"].is_array() || meta["passes"].empty()) {
    error = "\"passes\" must be a non-empty array";
    return false;
  }
  const ojson& passes = meta["passes"];
  if (passes.size() > static_cast<size_t>(post::kMaxEffectPasses)) {
    error = "at most " + std::to_string(post::kMaxEffectPasses) + " passes";
    return false;
  }

  // Whether glslangValidator is available (validation is best effort).
  const bool have_validator =
      validator_available(glslang_validator_path_, input.output_dir / (input.output_name + ".validator.log"));

  ojson passes_json = ojson::array();
  std::set<std::string> pass_names;
  for (size_t i = 0; i < passes.size(); ++i) {
    const ojson& pass = passes[i];
    const std::string pass_name = pass.value("name", std::string{});
    if (!post::is_valid_declared_name(pass_name) || texture_names.count(pass_name)) {
      error = "invalid pass name \"" + pass_name + "\"";
      return false;
    }
    if (!pass_names.insert(pass_name).second) {
      error = "duplicate pass \"" + pass_name + "\"";
      return false;
    }
    auto source_it = input.sources.find(pass_name);
    if (source_it == input.sources.end()) {
      error = "pass \"" + pass_name + "\" has no source (a \"sources\" entry with role \"" + pass_name + "\")";
      return false;
    }

    ojson scale = pass.contains("scale") ? pass["scale"] : ojson(1.0);
    if (scale.is_string()) {
      if (scale.get<std::string>() != "viewport") {
        error = "pass \"" + pass_name + "\": scale must be a number or \"viewport\"";
        return false;
      }
    } else if (!scale.is_number() || scale.get<float>() <= 0.0f || scale.get<float>() > 4.0f) {
      error = "pass \"" + pass_name + "\": scale must be in (0, 4]";
      return false;
    }
    const std::string format = pass.value("format", std::string{"Auto"});
    if (format != "Auto" && format != "LDR" && format != "HDR") {
      error = "pass \"" + pass_name + "\": format must be Auto, LDR or HDR";
      return false;
    }

    std::vector<std::string> inputs;
    if (pass.contains("inputs")) {
      if (!pass["inputs"].is_array()) {
        error = "pass \"" + pass_name + "\": inputs must be an array";
        return false;
      }
      for (const ojson& in : pass["inputs"])
        inputs.push_back(in.is_string() ? in.get<std::string>() : std::string{});
    }
    const bool last = i + 1 == passes.size();
    inputs = post::with_required_inputs(std::move(inputs), last);
    std::set<std::string> seen;
    for (const std::string& in : inputs) {
      const bool known = post::is_builtin_input(in) || texture_names.count(in) ||
          (post::is_pass_input(in) && pass_names.count(in.substr(5)) && in.substr(5) != pass_name);
      if (!known) {
        error = "pass \"" + pass_name + "\": unknown input \"" + in +
            "\" (a frame input, a declared texture, or pass:<earlier pass>)";
        return false;
      }
      if (!seen.insert(in).second) {
        error = "pass \"" + pass_name + "\": input \"" + in + "\" listed twice";
        return false;
      }
    }
    if (inputs.size() > static_cast<size_t>(post::kMaxPassInputs)) {
      error = "pass \"" + pass_name + "\": at most " + std::to_string(post::kMaxPassInputs) + " inputs";
      return false;
    }
    if (in_history_without_declaration(inputs, history)) {
      error = "pass \"" + pass_name + "\": samples history beyond \"history\": " + std::to_string(history);
      return false;
    }
    if (std::find(inputs.begin(), inputs.end(), "feedback") != inputs.end() && !manifest["feedback"].get<bool>()) {
      error = "pass \"" + pass_name + "\": samples \"feedback\" but the effect does not declare \"feedback\": true";
      return false;
    }

    std::string author_source;
    if (!read_text(source_it->second, author_source)) {
      error = "could not read " + source_it->second.string();
      return false;
    }
    post::pass_options options{inputs, param_decls, last};
    shader_unit unit;
    unit.glslc_path = glslc_path_;
    unit.validator_path = have_validator ? glslang_validator_path_ : std::string{};
    unit.output_dir = input.output_dir;
    unit.stem = input.output_name + "." + pass_name;
    unit.label = "pass \"" + pass_name + "\"";
    unit.author_path = source_it->second.string();
    std::filesystem::path spv_out, glsl_out;
    if (!compile_spirv(unit, post::build_pass_shader(post::dialect::glsl450, options, author_source), spv_out, error))
      return false;
    outputs.push_back(spv_out);
    if (!write_glsl(unit, post::build_pass_shader(post::dialect::glsl330, options, author_source), glsl_out, error))
      return false;
    outputs.push_back(glsl_out);

    ojson entry;
    entry["name"] = pass_name;
    entry["scale"] = scale;
    entry["format"] = format;
    entry["inputs"] = inputs;
    entry["fragment_spv"] = spv_out.filename().string();
    entry["fragment_glsl"] = glsl_out.filename().string();
    passes_json.push_back(entry);
  }
  manifest["passes"] = passes_json;

  if (!write_manifest(manifest_path, manifest, error))
    return false;
  outputs.insert(outputs.begin(), manifest_path); // primary: names the thumbnail
  return true;
}

void register_postfx_toolchain(toolchain_registry& registry, std::string glslc_path) {
  registry.register_toolchain(std::make_shared<postfx_toolchain>(std::move(glslc_path)));
}

} // namespace bdg::genie::toolchains
