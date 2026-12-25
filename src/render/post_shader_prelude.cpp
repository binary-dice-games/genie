// MIT License © 2026 Binary Dice Games
/// @file post_shader_prelude.cpp
/// @brief Implements the post-processing shader prelude
///        (spec/34_post_processing/DESIGN.md section 5.4).
#include "src/render/post_shader_prelude.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <sstream>

namespace bdg::genie::post {

namespace {

constexpr std::array<const char*, 13> kBuiltinInputs = {
    "source", "scene", "albedo", "normal", "light", "motion", "depth", "mask",
    "sight",
    "history0", "history1", "history2", "history3"};

size_t std140_align(int32_t components) {
  switch (std::clamp(components, 1, 4)) {
    case 1:
      return 4;
    case 2:
      return 8;
    default:
      return 16;
  }
}

size_t align_up(size_t value, size_t alignment) {
  return (value + alignment - 1) / alignment * alignment;
}

bool has_input(const std::vector<std::string>& inputs, const char* name) {
  return std::find(inputs.begin(), inputs.end(), name) != inputs.end();
}

/// @brief Everything before the author's source except the `#line` reset.
std::string prelude_text(dialect target, const pass_options& options) {
  std::ostringstream out;
  const bool spirv = target == dialect::glsl450;
  out << (spirv ? "#version 450\n" : "#version 330 core\n");
  out << "// genie post-processing prelude v" << kPreludeVersion
      << " (spec/34_post_processing/DESIGN.md section 5.4)\n";
  out << "#define PP_LAST_PASS " << (options.last_pass ? 1 : 0) << "\n";
  if (spirv) {
    out << "layout(location = 0) in vec2 v_uv;\n";
  } else {
    out << "in vec2 v_uv;\n";
  }
  out << "layout(location = 0) out vec4 pp_out_color;\n";

  for (size_t i = 0; i < options.inputs.size(); ++i) {
    const std::string name = sampler_glsl_name(options.inputs[i]);
    if (spirv)
      out << "layout(set = 2, binding = " << i << ") uniform sampler2D " << name << ";\n";
    else
      out << "uniform sampler2D " << name << ";\n";
  }

  out << (spirv ? "layout(set = 3, binding = 0, std140) uniform PostUniforms {\n"
                : "layout(std140) uniform PostUniforms {\n");
  out << "  vec4 pp_output_size;\n"
         "  vec4 pp_source_size;\n"
         "  vec4 pp_scene_size;\n"
         "  vec4 pp_viewport_size;\n"
         "  vec4 pp_time;\n"
         "  vec4 pp_camera;\n"
         "  vec4 pp_prev_camera;\n"
         "  vec4 pp_pointer;\n"
         "  vec4 pp_misc;\n"
         "  vec4 pp_distance_range;\n"
         "  vec4 pp_light_count;\n"
      << "  vec4 pp_lights[" << 2 * kMaxPostLights << "];\n";
  for (const param_decl& param : options.params)
    out << "  " << glsl_type(param.components) << " " << param.name << ";\n";
  out << "};\n";

  out << "#define pp_weight pp_misc.x\n"
         "#define pp_history_valid pp_misc.y\n"
         "#define pp_seed pp_misc.z\n"
         "#define pp_hdr pp_misc.w\n"
         "#define PP_MAX_LIGHTS " << kMaxPostLights << "\n";

  // Helpers that need a bound input are emitted only with it.
  const auto& in = options.inputs;
  if (has_input(in, "albedo")) {
    out << "vec3 genie_albedo(vec2 uv) {\n"
           "  vec4 a = texture(albedo, uv);\n"
           "  return a.a > 0.0 ? a.rgb / a.a : vec3(0.0);\n"
           "}\n"
           "float genie_coverage(vec2 uv) { return texture(albedo, uv).a; }\n";
  }
  if (has_input(in, "normal")) {
    out << "vec3 genie_normal(vec2 uv) {\n"
           "  vec4 n = texture(normal, uv);\n"
           "  if (n.a <= 0.0) return vec3(0.0, 0.0, 1.0);\n"
           "  vec2 xy = n.rg / n.a * 2.0 - 1.0;\n"
           "  return vec3(xy, sqrt(max(0.0, 1.0 - dot(xy, xy))));\n"
           "}\n"
           "float genie_emissive(vec2 uv) {\n"
           "  vec4 n = texture(normal, uv);\n"
           "  return n.a > 0.0 ? n.b / n.a : 0.0;\n"
           "}\n";
    if (!has_input(in, "albedo"))
      out << "float genie_coverage(vec2 uv) { return texture(normal, uv).a; }\n";
  }
  if (has_input(in, "light"))
    out << "vec3 genie_light(vec2 uv) { return texture(light, uv).rgb; }\n";
  if (has_input(in, "motion")) {
    out << "vec2 genie_velocity(vec2 uv) {\n"
           "  vec4 m = texture(motion, uv);\n"
           "  return m.a > 0.0 ? (m.rg / m.a - 0.5) * 128.0 : vec2(0.0);\n"
           "}\n";
  }
  if (has_input(in, "motion") || has_input(in, "depth")) {
    const char* tex = has_input(in, "depth") ? "depth" : "motion";
    out << "float genie_distance(vec2 uv) {\n"
           "  vec4 m = texture(" << tex << ", uv);\n"
           "  return m.a > 0.0 ? m.b / m.a : 1.0;\n"
           "}\n";
  }
  if (has_input(in, "sight")) {
    out << "float genie_visible(vec2 uv) { return texture(sight, uv).r; }\n"
           "float genie_explored(vec2 uv) { return texture(sight, uv).g; }\n"
           "float genie_recency(vec2 uv) { return texture(sight, uv).b; }\n"
           "float genie_illumination(vec2 uv) { return texture(sight, uv).a; }\n";
  }
  if (has_input(in, "mask")) {
    out << "vec3 genie_mask(vec2 uv) {\n"
           "  vec4 k = texture(mask, uv);\n"
           "  return k.a > 0.0 ? k.rgb / k.a : vec3(0.0);\n"
           "}\n";
  }
  out << "vec2 genie_uv_to_world(vec2 uv) {\n"
         "  return pp_camera.xy + (uv - 0.5) * pp_scene_size.xy / max(pp_camera.z, 1e-6);\n"
         "}\n"
         "vec2 genie_world_to_uv(vec2 p) {\n"
         "  return (p - pp_camera.xy) * pp_camera.z / pp_scene_size.xy + 0.5;\n"
         "}\n";
  out << shared_helpers();
  if (options.last_pass && has_input(in, "source")) {
    out << "void pp_finish(vec4 c) { pp_out_color = mix(texture(source, v_uv), c, pp_weight); }\n";
  } else {
    out << "void pp_finish(vec4 c) { pp_out_color = c; }\n";
  }
  return out.str();
}

} // namespace

const char* glsl_type(int32_t components) {
  switch (std::clamp(components, 1, 4)) {
    case 1:
      return "float";
    case 2:
      return "vec2";
    case 3:
      return "vec3";
    default:
      return "vec4";
  }
}

const char* shared_helpers() {
  return "float genie_luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }\n"
         "float genie_hash(vec2 p) {\n"
         "  p = fract(p * vec2(123.34, 456.21));\n"
         "  p += dot(p, p + 45.32);\n"
         "  return fract(p.x * p.y);\n"
         "}\n"
         "float genie_noise(vec2 p) {\n"
         "  vec2 i = floor(p);\n"
         "  vec2 f = fract(p);\n"
         "  vec2 u = f * f * (3.0 - 2.0 * f);\n"
         "  float a = genie_hash(i);\n"
         "  float b = genie_hash(i + vec2(1.0, 0.0));\n"
         "  float c = genie_hash(i + vec2(0.0, 1.0));\n"
         "  float d = genie_hash(i + vec2(1.0, 1.0));\n"
         "  return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);\n"
         "}\n";
}

std::vector<size_t> param_offsets(const std::vector<param_decl>& params) {
  std::vector<size_t> offsets;
  offsets.reserve(params.size());
  size_t offset = sizeof(frame_uniforms);
  for (const param_decl& param : params) {
    const int32_t components = std::clamp(param.components, 1, 4);
    offset = align_up(offset, std140_align(components));
    offsets.push_back(offset);
    offset += static_cast<size_t>(components) * 4;
  }
  return offsets;
}

size_t uniform_block_size(const std::vector<param_decl>& params) {
  size_t end = sizeof(frame_uniforms);
  std::vector<size_t> offsets = param_offsets(params);
  if (!params.empty())
    end = offsets.back() + static_cast<size_t>(std::clamp(params.back().components, 1, 4)) * 4;
  return align_up(end, 16);
}

bool is_builtin_input(const std::string& name) {
  if (name == "feedback")
    return true;
  return std::find(kBuiltinInputs.begin(), kBuiltinInputs.end(), name) != kBuiltinInputs.end();
}

bool is_pass_input(const std::string& name) {
  return name.size() > 5 && name.compare(0, 5, "pass:") == 0;
}

std::string sampler_glsl_name(const std::string& input) {
  return is_pass_input(input) ? "pass_" + input.substr(5) : input;
}

bool is_glsl_identifier(const std::string& name) {
  if (name.empty() || name.size() > 48)
    return false;
  if (!(std::isalpha(static_cast<unsigned char>(name[0])) || name[0] == '_'))
    return false;
  for (char c : name) {
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_'))
      return false;
  }
  return name.find("__") == std::string::npos; // reserved in GLSL
}

bool is_valid_declared_name(const std::string& name) {
  if (!is_glsl_identifier(name))
    return false;
  for (const char* prefix : {"pp_", "genie_", "gl_", "pass_"}) {
    if (name.rfind(prefix, 0) == 0)
      return false;
  }
  return !is_builtin_input(name) && name != "feedback";
}

std::vector<std::string> with_required_inputs(std::vector<std::string> inputs, bool last_pass) {
  if (last_pass && std::find(inputs.begin(), inputs.end(), "source") == inputs.end())
    inputs.push_back("source");
  return inputs;
}

std::string build_pass_shader(dialect target, const pass_options& options, const std::string& author_source) {
  // `#line 1` makes the line after it line 1 in both dialects' diagnostics
  // (GLSL 3.30+ and SPIR-V front ends follow the C preprocessor rule).
  return prelude_text(target, options) + "#line 1\n" + author_source;
}

int prelude_line_count(dialect target, const pass_options& options) {
  const std::string text = prelude_text(target, options);
  return static_cast<int>(std::count(text.begin(), text.end(), '\n')) + 1;
}

} // namespace bdg::genie::post
