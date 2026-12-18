// MIT License © 2026 Binary Dice Games
/// @file post_chain.cpp
/// @brief Implements the post-processing chain planner
///        (spec/34_post_processing/DESIGN.md section 4).
#include "src/render/post_chain.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bdg::genie::post {

std::vector<param_decl> effect_definition::param_decls() const {
  std::vector<param_decl> decls;
  decls.reserve(params.size());
  for (const param_def& p : params)
    decls.push_back({p.name, p.components});
  return decls;
}

int effect_definition::find_param(const std::string& name) const {
  for (size_t i = 0; i < params.size(); ++i) {
    if (params[i].name == name)
      return static_cast<int>(i);
  }
  return -1;
}

int effect_definition::find_texture(const std::string& name) const {
  for (size_t i = 0; i < textures.size(); ++i) {
    if (textures[i].name == name)
      return static_cast<int>(i);
  }
  return -1;
}

effect_definition apply_preset(const effect_definition& base, const preset_values& preset,
    const std::string& display_name, const std::string& description, const std::string& category) {
  effect_definition out = base;
  for (const auto& [name, values] : preset.params) {
    const int index = out.find_param(name);
    if (index < 0 || values.size() != static_cast<size_t>(out.params[static_cast<size_t>(index)].components))
      continue;
    auto& dst = out.params[static_cast<size_t>(index)].default_value;
    for (size_t c = 0; c < values.size(); ++c)
      dst[c] = values[c];
  }
  for (const auto& [name, path] : preset.textures) {
    const int index = out.find_texture(name);
    if (index >= 0)
      out.textures[static_cast<size_t>(index)].default_path = path;
  }
  if (!display_name.empty())
    out.display_name = display_name;
  if (!description.empty())
    out.description = description;
  if (!category.empty())
    out.category = category;
  return out;
}

std::array<float, 4> effective_param(const effect_definition& def, size_t index, const slot_state& state) {
  const param_def& param = def.params[index];
  std::array<float, 4> value = param.default_value;
  auto it = state.param_overrides.find(param.name);
  if (it != state.param_overrides.end() && it->second.size() == static_cast<size_t>(param.components)) {
    for (size_t c = 0; c < it->second.size(); ++c)
      value[c] = it->second[c];
  }
  return value;
}

namespace {

/// @brief Std140 bytes of @p def's params for @p state (without the
///        built-in block in front of them).
std::vector<uint8_t> pack_params(const effect_definition& def, const slot_state& state,
    std::vector<std::string>& warnings, int slot_index) {
  const std::vector<param_decl> decls = def.param_decls();
  const size_t total = uniform_block_size(decls) - sizeof(frame_uniforms);
  std::vector<uint8_t> bytes(total, 0);
  const std::vector<size_t> offsets = param_offsets(decls);
  for (size_t i = 0; i < def.params.size(); ++i) {
    const std::array<float, 4> value = effective_param(def, i, state);
    std::memcpy(bytes.data() + (offsets[i] - sizeof(frame_uniforms)), value.data(),
        static_cast<size_t>(def.params[i].components) * sizeof(float));
  }
  for (const auto& [name, value] : state.param_overrides) {
    const int index = def.find_param(name);
    if (index < 0)
      warnings.push_back("slot " + std::to_string(slot_index) + ": unknown parameter \"" + name + "\" ignored");
    else if (value.size() != static_cast<size_t>(def.params[static_cast<size_t>(index)].components))
      warnings.push_back("slot " + std::to_string(slot_index) + ": parameter \"" + name + "\" has " +
          std::to_string(value.size()) + " values, expected " +
          std::to_string(def.params[static_cast<size_t>(index)].components) + "; ignored");
  }
  return bytes;
}

input_binding bind_input(const std::string& name, const effect_definition& def, const slot_state& state,
    const pass_def& pass) {
  input_binding b;
  if (name == "source") {
    b.kind = input_kind::source;
  } else if (name == "scene") {
    b.kind = input_kind::scene;
  } else if (name == "albedo") {
    b.kind = input_kind::albedo;
  } else if (name == "normal") {
    b.kind = input_kind::normal;
  } else if (name == "light") {
    b.kind = input_kind::light;
  } else if (name == "motion") {
    b.kind = input_kind::motion;
  } else if (name == "depth") {
    b.kind = input_kind::depth;
  } else if (name == "mask") {
    b.kind = input_kind::mask;
  } else if (name == "sight") {
    b.kind = input_kind::sight;
  } else if (name == "feedback") {
    b.kind = input_kind::feedback;
  } else if (name.rfind("history", 0) == 0 && name.size() == 8) {
    b.kind = input_kind::history;
    b.index = name[7] - '0';
  } else if (is_pass_input(name)) {
    b.kind = input_kind::pass;
    const std::string pass_name = name.substr(5);
    for (size_t i = 0; i < def.passes.size(); ++i) {
      if (def.passes[i].name == pass_name)
        b.index = static_cast<int>(i);
    }
  } else {
    b.kind = input_kind::texture;
    b.index = def.find_texture(name);
    if (b.index >= 0) {
      const texture_def& tex = def.textures[static_cast<size_t>(b.index)];
      auto it = state.texture_overrides.find(tex.name);
      b.texture_path = it != state.texture_overrides.end() ? it->second : tex.default_path;
      b.sampler = gpu_sampler_state{tex.filter, tex.wrap};
    }
  }
  (void)pass;
  return b;
}

int scaled(int size, float scale) {
  return std::max(1, static_cast<int>(std::lround(static_cast<float>(size) * scale)));
}

} // namespace

post_plan plan_post_chain(const std::vector<resolved_slot>& slots, const plan_settings& settings) {
  post_plan plan;
  plan.scene_width = std::max(1, settings.scene_width);
  plan.scene_height = std::max(1, settings.scene_height);
  plan.hdr = settings.hdr_requested && settings.hdr_supported;
  plan.hdr_fallback = settings.hdr_requested && !settings.hdr_supported;
  plan.scene_format = plan.hdr ? gpu_target_format::RGBA16F : gpu_target_format::RGBA8;

  // Stable partition: Scene-stage slots, then Final-stage ones.
  std::vector<int> order[2];
  for (size_t i = 0; i < slots.size(); ++i) {
    const resolved_slot& slot = slots[i];
    if (!slot.state.enabled)
      continue;
    if (static_cast<int>(i) >= kMaxSlots) {
      plan.warnings.push_back("slot " + std::to_string(i) + ": over the " + std::to_string(kMaxSlots) +
          "-slot limit; skipped");
      continue;
    }
    if (!slot.definition || slot.definition->passes.empty()) {
      plan.warnings.push_back("slot " + std::to_string(i) + ": effect \"" + slot.state.effect +
          "\" is not loaded or invalid; skipped");
      continue;
    }
    order[slot.definition->stage == effect_stage::Scene ? 0 : 1].push_back(static_cast<int>(i));
  }

  const bool any_slot = !order[0].empty() || !order[1].empty();
  plan.runs = any_slot || plan.hdr || settings.internal_resolution || settings.force_resolve;
  if (!plan.runs)
    return plan;

  int input_w = plan.scene_width;
  int input_h = plan.scene_height;
  int chain_slot = 0;
  auto plan_slot = [&](int slot_index, bool scene_stage) {
    const resolved_slot& slot = slots[static_cast<size_t>(slot_index)];
    const effect_definition& def = *slot.definition;
    const std::vector<uint8_t> params = pack_params(def, slot.state, plan.warnings, slot_index);
    const float weight = std::clamp(slot.state.weight, 0.0f, 1.0f);
    int out_w = input_w;
    int out_h = input_h;
    for (size_t p = 0; p < def.passes.size(); ++p) {
      const pass_def& pass = def.passes[p];
      planned_pass pp;
      pp.slot_index = slot_index;
      pp.pass_index = static_cast<int>(p);
      pp.chain_slot = chain_slot;
      pp.definition = slot.definition;
      if (pass.viewport_scale) {
        pp.width = std::max(1, settings.viewport_width);
        pp.height = std::max(1, settings.viewport_height);
      } else {
        pp.width = scaled(input_w, pass.scale);
        pp.height = scaled(input_h, pass.scale);
      }
      switch (pass.format) {
        case pass_format::LDR:
          pp.format = gpu_target_format::RGBA8;
          break;
        case pass_format::HDR:
          pp.format = settings.hdr_supported ? gpu_target_format::RGBA16F : gpu_target_format::RGBA8;
          break;
        default:
          pp.format = scene_stage ? plan.scene_format : gpu_target_format::RGBA8;
      }
      pp.last_in_slot = p + 1 == def.passes.size();
      pp.weight = weight;
      pp.param_bytes = params;
      for (const std::string& name : pass.inputs) {
        input_binding b = bind_input(name, def, slot.state, pass);
        switch (b.kind) {
          case input_kind::light:
            plan.needs_light = true;
            break;
          case input_kind::motion:
            plan.needs_motion = true;
            plan.needs_aux = true;
            break;
          case input_kind::depth:
            plan.needs_aux = true;
            break;
          case input_kind::mask:
            plan.needs_mask = true;
            plan.needs_aux = true;
            break;
          case input_kind::sight:
            plan.needs_sight = true;
            break;
          case input_kind::history:
            plan.history_depth = std::max(plan.history_depth, b.index + 1);
            break;
          default:
            break;
        }
        pp.inputs.push_back(std::move(b));
      }
      if (pp.last_in_slot) {
        out_w = pp.width;
        out_h = pp.height;
      }
      plan.passes.push_back(std::move(pp));
    }
    if (slot.state.region != effect_region::All) {
      planned_pass blend;
      blend.slot_index = slot_index;
      blend.chain_slot = chain_slot;
      blend.region = slot.state.region;
      blend.width = out_w;
      blend.height = out_h;
      blend.format = plan.passes.back().format;
      plan.passes.push_back(std::move(blend));
      plan.needs_sight = true;
    }
    plan.history_depth = std::max(plan.history_depth, def.history);
    if (def.feedback)
      plan.feedback_slots.push_back(chain_slot);
    input_w = out_w;
    input_h = out_h;
    ++chain_slot;
  };

  for (int index : order[0])
    plan_slot(index, true);

  planned_pass resolve;
  resolve.width = input_w;
  resolve.height = input_h;
  resolve.format = gpu_target_format::RGBA8;
  resolve.inputs.push_back(input_binding{input_kind::source, 0, {}, {}});
  plan.resolve_index = plan.passes.size();
  plan.passes.push_back(std::move(resolve));

  for (int index : order[1])
    plan_slot(index, false);
  return plan;
}

} // namespace bdg::genie::post
