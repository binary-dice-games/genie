// MIT License © 2026 Binary Dice Games
/// @file sprite_shader_prelude.cpp
/// @brief Implements the sprite shader prelude
///        (spec/63_shader_thumbnails/DESIGN.md section 3.1).
#include "src/render/sprite_shader_prelude.hpp"

#include <algorithm>
#include <array>
#include <sstream>

namespace bdg::genie::sprite_shader {

namespace {

constexpr std::array<const char*, 13> kDeclaredNames = {
    "v_uv", "v_emissive", "v_color", "v_facing", "v_normal_sign", "v_normal_turn", "v_material",
    "albedo_tex", "normal_tex", "out_albedo", "out_normal", "out_facing", "main"};

// The bodies follow geometry.frag.glsl, in the common subset of GLSL 4.50,
// 3.30 and ES 3.00.
// genie_filtered() is texture_slots.glsl's places_to_read() and slot_filtered(), with the bound
// sampler doing nearest filtering and the footprint taken from v_uv, so a
// shader's jumps in uv do not select a mipmap.
constexpr const char* kSpriteHelpers = R"GLSL(vec4 genie_filtered(sampler2D tex, vec2 uv) {
  uint filtering = (v_material >> 10u) & 3u;
  float max_level = float((v_material >> 12u) & 7u);
  if (filtering == 1u)
    return textureLod(tex, uv, 0.0);
  vec2 texels = vec2(textureSize(tex, 0));
  vec2 dx = dFdx(v_uv) * texels;
  vec2 dy = dFdy(v_uv) * texels;
  if (filtering == 2u) {
    vec2 at = uv * texels;
    vec2 edge = floor(at + 0.5);
    vec2 width = clamp(sqrt(dx * dx + dy * dy), vec2(0.0001), vec2(1.0));
    uv = (edge + clamp((at - edge) / width, vec2(-0.5), vec2(0.5))) / texels;
  }
  // A pixel's footprint is a stretched ellipse on tilted ground: read up to
  // four places along it, from the mipmap as wide as what is left. Done here,
  // not by the sampler's anisotropy, so that neither leaves the image's padding.
  float along = dot(dx, dx), across = dot(dy, dy);
  vec2 axis = along > across ? dx : dy;
  float major = sqrt(max(along, across));
  if (major <= 1.0 || max_level < 0.5)
    return textureLod(tex, uv, 0.0);
  float minor = max(abs(dx.x * dy.y - dx.y * dy.x) / major, 1.0);
  float count = clamp(ceil(major / minor - 0.01), 1.0, 4.0);
  float level = clamp(log2(max(major / count, minor)), 0.0, max_level);
  axis *= min(1.0, exp2(max_level) / major) / texels;
  vec4 sum = vec4(0.0);
  for (float i = 0.5; i < count; i += 1.0)
    sum += textureLod(tex, uv + axis * (i / count - 0.5), level);
  return sum / count;
}
vec4 genie_sprite_albedo(vec2 uv) { return v_color * genie_filtered(albedo_tex, uv); }
vec2 genie_sprite_normal(vec2 uv) {
  vec2 n = genie_filtered(normal_tex, uv).xy - 0.5;
  int turn = int(v_normal_turn + 0.5);
  if (turn == 1 || turn == 3)
    n = n.yx;
  n *= v_normal_sign;
  if (turn >= 2)
    n = vec2(n.x - n.y, n.x + n.y) * 0.70710678;
  return n + 0.5;
}
void genie_finish(vec4 albedo, vec2 normal_xy, float emissive) {
  if (albedo.a < 0.001)
    discard;
  out_albedo = albedo;
  out_normal = vec4(normal_xy, emissive, albedo.a);
  float height_scaled = clamp(v_facing.x, 0.0, 1.0) * 255.0;
  float height_coarse = floor(height_scaled);
  out_facing = v_facing.y > 1.5
      ? vec4(floor(height_scaled + 0.5) / 255.0, 254.0 / 255.0, v_facing.y - 2.0, albedo.a)
      : vec4(height_coarse / 255.0, v_facing.y, height_scaled - height_coarse, albedo.a);
}
)GLSL";

} // namespace

std::vector<std::string> sampler_names(const std::vector<std::string>& textures) {
  std::vector<std::string> names{"albedo_tex", "normal_tex"};
  names.insert(names.end(), textures.begin(), textures.end());
  return names;
}

bool is_valid_declared_name(const std::string& name) {
  if (!post::is_glsl_identifier(name) || name.rfind("genie_", 0) == 0 || name.rfind("gl_", 0) == 0)
    return false;
  return std::find(kDeclaredNames.begin(), kDeclaredNames.end(), name) == kDeclaredNames.end();
}

bool is_complete_shader(std::string_view source) {
  size_t i = 0;
  while (i < source.size()) {
    if (std::string_view(" \t\r\n").find(source[i]) != std::string_view::npos) {
      ++i;
    } else if (source.substr(i, 2) == "//") {
      i = source.find('\n', i);
    } else if (source.substr(i, 2) == "/*") {
      i = source.find("*/", i + 2);
      if (i != std::string_view::npos)
        i += 2;
    } else {
      return source.substr(i, 8) == "#version";
    }
  }
  return false; // also when a comment never ends (npos)
}

std::string build_shader(post::dialect target, const options& opts, const std::string& author_source) {
  std::ostringstream out;
  const bool spirv = target == post::dialect::glsl450;
  out << (spirv ? "#version 450\n" : "#version 330 core\n");
  out << "// genie sprite shader prelude v" << kPreludeVersion
      << " (spec/63_shader_thumbnails/DESIGN.md section 3.1)\n";

  // GL matches varyings by name, SPIR-V by location.
  constexpr std::array<const char*, 7> varyings = {"in vec2 v_uv", "in float v_emissive", "in vec4 v_color",
      "in vec2 v_facing", "in vec2 v_normal_sign", "flat in float v_normal_turn", "flat in uint v_material"};
  for (size_t i = 0; i < varyings.size(); ++i) {
    if (spirv)
      out << "layout(location = " << i << ") ";
    out << varyings[i] << ";\n";
  }
  out << "layout(location = 0) out vec4 out_albedo;\n"
         "layout(location = 1) out vec4 out_normal;\n"
         "layout(location = 2) out vec4 out_facing;\n";

  const std::vector<std::string> samplers = sampler_names(opts.textures);
  for (size_t i = 0; i < samplers.size(); ++i) {
    if (spirv)
      out << "layout(set = 2, binding = " << i << ") ";
    out << "uniform sampler2D " << samplers[i] << ";\n";
  }

  if (!opts.params.empty()) { // an empty block is invalid GLSL
    out << (spirv ? "layout(set = 3, binding = 0, std140)" : "layout(std140)") << " uniform " << kUniformBlock
        << " {\n";
    for (const post::param_decl& param : opts.params)
      out << "  " << post::glsl_type(param.components) << " " << param.name << ";\n";
    out << "};\n";
  }
  out << kSpriteHelpers << post::shared_helpers() << "#line 1\n" << author_source;
  return out.str();
}

} // namespace bdg::genie::sprite_shader
