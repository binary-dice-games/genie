// MIT License © 2026 Binary Dice Games
//
// Deferred rendering lighting pass -- fragment shader
// (spec/07_rendering/DESIGN.md's "Lighting pass" section).
//
// Samples the geometry pass's three G-buffer targets and combines them with the
// scene's light_components (packed into the uniform block below by
// render_viewport_deferred()). The fragment's world position is
// reconstructed from screen UV + the camera uniforms below (the inverse of
// view_2d's world -> screen mapping). The scene is a plane at z = 0 and
// each light sits at its pose depth above it, giving point lights a
// pseudo-3D falloff (spec/28_unified_deferred_rendering/DESIGN.md 3.4).
//
// The uniform block's std140 layout mirrors gpu_light_uniform/
// gpu_lighting_uniforms in src/render/viewport_pipelines.hpp -- keep both in
// sync.

// Compile-time variants (lighting_variant in src/render/viewport_pipelines.hpp,
// spec/66 GPU-4). All draw the same image:
//   0 every target and the debug views
//   1 every target
//   2 the lit image only
//   3 the lit image only, lit by nothing but ambient lights
#ifndef LIGHTING_VARIANT
#define LIGHTING_VARIANT 0
#endif
#define DEBUG_VIEWS (LIGHTING_VARIANT == 0)
#define EXTRA_TARGETS (LIGHTING_VARIANT < 2)
#define AMBIENT_ONLY (LIGHTING_VARIANT == 3)

#define MAX_LIGHTS 16
#define LIGHT_TYPE_POINT 0
#define LIGHT_TYPE_DIRECTIONAL 1
#define LIGHT_TYPE_AMBIENT 2

VARYING(0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
#if EXTRA_TARGETS
// Illumination only (the post-processing `light` input, spec/34 DESIGN 3.3);
// discarded when the pass binds a single target.
layout(location = 1) out vec4 out_light;
// The `sight` buffer (spec/52_visibility/DESIGN.md 3.6): visible, explored,
// recency, illuminated. Discarded unless the pass binds a third target.
layout(location = 2) out vec4 out_sight;
#endif

SAMPLER(0) uniform sampler2D albedo_tex;
SAMPLER(1) uniform sampler2D normal_tex;
// Shadow mask (spec/33_2d_shadows/DESIGN.md section 3.4): one channel per
// shadow-casting light, 0 = lit, 1 = fully shadowed.
SAMPLER(2) uniform sampler2D shadow_tex;
// Third G-buffer: (height above the ground as (h + 64) / 512, upright).
SAMPLER(3) uniform sampler2D facing_tex;
// Light occlusion map (spec/50_light_occlusion): one row per occluded light.
SAMPLER(4) uniform sampler2D occlusion_tex;
#define OCC_TEX occlusion_tex
// Ground window of the vision map: red explored, green recency.
SAMPLER(5) uniform sampler2D sight_tex;

// Mirrors gpu_sight_viewer (sight_pass.hpp).
struct sight_viewer {
  vec4 pos;    // floor xy, range, near radius
  vec4 facing; // unit xy, cos(half fov), requires light
  vec4 occ;    // row + 1 (0 = none), softness, reach, light threshold
};

// One entry's layout mirrors gpu_light_uniform exactly (seven vec4-sized
// 16-byte groups, 112 bytes, so no implicit std140 padding surprises):
//   pos.xyz = world position (z = the light's pose depth: its height
//             above the z = 0 scene plane), pos.w = shadow mask channel
//             (0-3, or -1 for a light that casts no shadow)
//   dir.xy  = direction * cos(elevation), dir.z = sin(elevation) (Directional only),
//   dir.w   = shadow strength (0-1)
//   color_intensity.rgb = light color, .a = intensity
//   range = outer radius, light_type = 0 Point, 1 Directional, 2 Ambient (an int)
//   Point lights also carry a spot cone (Unity 2D point light model):
//   dir.xy = unit forward direction, dir.z = inner radius (full brightness
//   inside it, linear fade to 0 at `range`), cone.x/.y = 1 + cos(half outer
//   angle) / 1 + cos(half inner angle); cone.x == 0 means a full circle (no
//   cone), so a zeroed struct is an ordinary point light.
// range + light_type are declared as float + int, exactly as C++ writes
// them (gpu_light_uniform::light_type is an int32_t): reading the int's bit
// pattern through a vec4 component made every light a Point light (a
// denormal float truncates to 0). Same std140 layout: one 16-byte group.
struct gpu_light {
  vec4 pos;
  vec4 dir;
  vec4 color_intensity;
  float range;
  int light_type;
  vec2 cone;
  vec4 occ;   // row + 1 (0 = not occluded), strength, source size, reach
  vec4 occ_a; // directional: frame origin.xy, travel.xy; Point: x = height of the floor it stands on
  vec4 occ_b; // directional: s_min, s_max
};

UNIFORM_BLOCK uniform LightingUniforms {
  vec4 camera; // x, y, zoom, ground perspective strength (0 = none)
  vec4 viewport_size; // width, height, debug view (1 = normals), occlusion bias
  ivec4 light_count; // x = count, y = occlusion row length, z = occlusion taps
  // x = screen height of a unit of ground depth (spec/61; 1 = none), y = minus
  // the camera's height, z = how much height converges under perspective,
  // w = how much of a light behind a standing sprite reaches it
  vec4 ground;
  gpu_light lights[MAX_LIGHTS];
  ivec4 sight_info;  // x = write sight, y = viewers, z = has map, w = taps
  vec4 sight_window; // ground origin.xy, size.xy
  sight_viewer viewers[4];
} u;

#if !AMBIENT_ONLY
// ---- Light occlusion (spec/50_light_occlusion/DESIGN.md 3.4) ----------------
// One row of the occlusion map per occluded light; texel = (enter, exit) of
// the first solid along that ray, 16 bits each, normalised by the light's reach.
vec2 occ_fetch(int row, int col, float reach) {
  vec4 t = floor(texelFetch(OCC_TEX, ivec2(col, row), 0) * 255.0 + 0.5);
  float e = t.r * 256.0 + t.g;
  float x = t.b * 256.0 + t.a;
  return vec2(e >= 65535.0 ? 1.0e9 : e / 65534.0 * reach, x >= 65535.0 ? 1.0e9 : x / 65534.0 * reach);
}

// Lit (1) or occluded (0) at fractional ray index f, blending the two nearest rays.
float occ_tap(int row, float f, float dist, float bias, float reach, int n, bool wrap_rays) {
  float fl = floor(f);
  float w = f - fl;
  int k0;
  int k1;
  if (wrap_rays) {
    float nf = float(n);
    k0 = int(fl - nf * floor(fl / nf));
    k1 = k0 + 1 >= n ? 0 : k0 + 1;
  } else {
    k0 = clamp(int(fl), 0, n - 1);
    k1 = clamp(int(fl) + 1, 0, n - 1);
  }
  float v0 = dist <= occ_fetch(row, k0, reach).y + bias ? 1.0 : 0.0;
  float v1 = dist <= occ_fetch(row, k1, reach).y + bias ? 1.0 : 0.0;
  return mix(v0, v1, w);
}

// a = (row + 1, strength, source size, reach); fa = (origin, travel) and
// fb = (s_min, s_max) for a directional light. Returns 1 lit .. 0 occluded.
float occ_visibility(vec4 a, vec4 fa, vec4 fb, bool directional, vec2 light_pos, vec2 ground, int n, float bias, int taps) {
  int row = int(a.x + 0.5) - 1;
  float reach = max(a.w, 1.0);
  float nf = float(n);
  float f;
  float dist;
  float per_sample;
  if (directional) {
    vec2 perp = vec2(-fa.w, fa.z);
    vec2 q = ground - fa.xy;
    float width = max(fb.y - fb.x, 0.0001);
    f = (dot(q, perp) - fb.x) / width * nf - 0.5;
    if (f < -0.5 || f > nf - 0.5)
      return 1.0;
    dist = dot(q, fa.zw);
    per_sample = width / nf;
  } else {
    vec2 d = ground - light_pos;
    dist = length(d);
    if (dist < 0.0001)
      return 1.0;
    f = atan(d.y, d.x) / 6.28318530718 * nf - 0.5;
    per_sample = max(dist * 6.28318530718 / nf, 0.0001);
  }
  float soft = a.z;
  if (soft <= 0.0 || taps <= 1)
    return occ_tap(row, f, dist, bias, reach, n, !directional);
  // Blocker search: how far behind the occluder is this point?
  float search = directional ? clamp(soft * dist / 100.0 / per_sample, 1.0, 24.0)
                             : clamp(soft / per_sample, 1.0, 24.0);
  float blocker_sum = 0.0;
  float blockers = 0.0;
  for (int i = 0; i < 5; ++i) {
    float fi = f + (float(i) - 2.0) * 0.5 * search;
    float fl = floor(fi + 0.5);
    int k;
    if (directional) {
      k = clamp(int(fl), 0, n - 1);
    } else {
      k = int(fl - nf * floor(fl / nf));
    }
    vec2 ee = occ_fetch(row, k, reach);
    if (dist > ee.y + bias) {
      blocker_sum += ee.x;
      blockers += 1.0;
    }
  }
  if (blockers < 0.5)
    return occ_tap(row, f, dist, bias, reach, n, !directional);
  float blocker = blocker_sum / blockers;
  float pen = directional ? soft * max(dist - blocker, 0.0) / 100.0
                          : soft * max(dist - blocker, 0.0) / max(blocker, 1.0);
  float half_w = clamp(pen / per_sample * 0.5, 0.0, 48.0);
  if (half_w < 0.5)
    return occ_tap(row, f, dist, bias, reach, n, !directional);
  float sum = 0.0;
  for (int i = 0; i < 13; ++i) {
    if (i >= taps)
      break;
    float t = taps > 1 ? float(i) / float(taps - 1) * 2.0 - 1.0 : 0.0;
    sum += occ_tap(row, f + t * half_w, dist, bias, reach, n, !directional);
  }
  return sum / float(taps);
}
#endif

#if EXTRA_TARGETS

// Bilinear sample of the ground window, independent of the sampler state.
vec2 window_sample(vec2 uv) {
  ivec2 size = textureSize(sight_tex, 0);
  vec2 p = clamp(uv * vec2(size) - 0.5, vec2(0.0), vec2(size - 1));
  ivec2 a = ivec2(floor(p));
  ivec2 b = min(a + 1, size - 1);
  vec2 f = p - vec2(a);
  vec2 top = mix(texelFetch(sight_tex, a, 0).rg, texelFetch(sight_tex, ivec2(b.x, a.y), 0).rg, f.x);
  vec2 bottom = mix(texelFetch(sight_tex, ivec2(a.x, b.y), 0).rg, texelFetch(sight_tex, b, 0).rg, f.x);
  return mix(top, bottom, f.y);
}

vec4 sight_value(vec2 ground, float illumination) {
  float seen = 0.0;
  for (int i = 0; i < u.sight_info.y && i < 4; ++i) {
    sight_viewer v = u.viewers[i];
    vec2 d = ground - v.pos.xy;
    float dist = length(d);
    if (dist > v.pos.z)
      continue;
    if (v.facing.z > -1.0 && dist > max(v.pos.w, 0.0001) && dot(d, v.facing.xy) / dist < v.facing.z - 0.00001)
      continue;
    if (v.facing.w > 0.5 && illumination < v.occ.w)
      continue;
    float s = 1.0;
    if (v.occ.x > 0.5 && u.light_count.y > 0)
      s = occ_visibility(vec4(v.occ.x, 1.0, v.occ.y, v.occ.z), vec4(0.0), vec4(0.0), false, v.pos.xy, ground,
          u.light_count.y, u.viewport_size.w, u.sight_info.w);
    seen = max(seen, s);
  }
  vec2 memory = u.sight_info.z != 0 ? window_sample((ground - u.sight_window.xy) / u.sight_window.zw) : vec2(seen);
  return vec4(seen, max(memory.x, seen), max(memory.y, seen), clamp(illumination, 0.0, 1.0));
}
#endif

void main() {
#if EXTRA_TARGETS
  out_sight = vec4(0.0);
#endif
  // Both targets were blended "over" a cleared (0,0,0,0) target, so their
  // colour channels hold coverage-weighted values: divide by coverage
  // (spec/28_unified_deferred_rendering/DESIGN.md sections 3.2-3.4).
  vec4 albedo_sample = texture(albedo_tex, v_uv);
  vec4 normal_sample = texture(normal_tex, v_uv);
  float coverage = albedo_sample.a;
  float inv_coverage = coverage > 0.0001 ? 1.0 / coverage : 0.0;
  vec3 albedo = albedo_sample.rgb * inv_coverage;
  vec2 normal_xy = normal_sample.rg * inv_coverage * 2.0 - 1.0;
  vec3 normal = vec3(normal_xy, sqrt(max(0.0, 1.0 - dot(normal_xy, normal_xy))));
  float emissive = clamp(normal_sample.b * inv_coverage, 0.0, 1.0);
#if DEBUG_VIEWS
  // viewport_size.z = 1: the editor's "Normal Buffer" debug view.
  if (u.viewport_size.z > 0.5 && u.viewport_size.z < 1.5) {
    out_color = vec4(normal * 0.5 + 0.5, coverage);
    out_light = vec4(0.0, 0.0, 0.0, coverage);
    return;
  }
  // viewport_size.z = 2: the "Lighting" debug view -- illumination only, so
  // the surface colour is white and emissive is ignored.
  if (u.viewport_size.z > 1.5) {
    albedo = vec3(1.0);
    emissive = 0.0;
  }
#endif

#if !EXTRA_TARGETS
  // A pixel with nothing drawn or an unlit one needs no light at all; the
  // other targets are written for every pixel. albedo is zero where nothing is
  // drawn.
  if (coverage == 0.0 || emissive >= 1.0) {
    out_color = vec4(albedo, coverage);
    return;
  }
#endif

#if AMBIENT_ONLY
  vec3 lit = vec3(0.0);
  for (int i = 0; i < u.light_count.x && i < MAX_LIGHTS; ++i)
    lit += u.lights[i].color_intensity.rgb * u.lights[i].color_intensity.a;
#else
  // Inverse of render_viewport_deferred()'s world -> screen mapping:
  // screen = (world - camera) * zoom + viewport_size * 0.5.
  vec2 screen_px = v_uv * u.viewport_size.xy;
  // With ground perspective (u.camera.w = strength, spec/49_fake_perspective)
  // the mapping is the plane homography; k is its depth slope per world unit.
  vec2 sp = (screen_px - u.viewport_size.xy * 0.5) / u.camera.z;
  float persp_k = u.camera.w * 2.0 / u.viewport_size.y * u.camera.z;
  float ground_w = 1.0 / max(1.0 + persp_k * sp.y, 0.02);
  // An isometric view foreshortens the ground's depth (spec/61_isometric_view).
  float squash = max(u.ground.x, 0.01);
  vec2 world_xy = u.camera.xy + vec2(sp.x, sp.y / squash) * ground_w;

  vec4 shadow_mask = texture(shadow_tex, v_uv);
#if DEBUG_VIEWS
  // viewport_size.z = 3: the "Shadow Buffer" debug view (the mask itself).
  if (u.viewport_size.z > 2.5 && u.viewport_size.z < 3.5) {
    out_color = vec4(max(shadow_mask.rgb, vec3(shadow_mask.a)), 1.0);
    out_light = vec4(0.0, 0.0, 0.0, 1.0);
    return;
  }
#endif
  // Where the sprite at this pixel stands: an upright card shows the side
  // facing down the screen, so a light farther up than its base is behind it.
  vec4 facing = texture(facing_tex, v_uv);
  float inv_facing = facing.a > 0.0001 ? 1.0 / facing.a : 0.0;
  float upright = clamp(facing.g * inv_facing, 0.0, 1.0);
  float back_weight = 1.0; // how much a light from behind darkens it
  // Height = coarse (R) + remainder (B, in 1/255 steps), see geometry.frag.glsl.
  // g = 254/255: an upright card judged at its own occluder; b then holds the
  // column's offset from that x, in 2 unit steps, instead of fine height.
  bool offset_card = abs(facing.g * inv_facing * 255.0 - 254.0) < 0.5;
  float column_offset = offset_card ? (facing.b * inv_facing * 255.0 - 128.0) * 2.0 : 0.0;
  float height_enc = (facing.r + (offset_card ? 0.0 : facing.b / 255.0)) * inv_facing;
  float height = height_enc * 512.0 - 64.0;
  // g = 253/255 or 252/255: a wall of an isometric view facing down-right or
  // down-left; every other upright surface faces down the screen.
  float facing_code = facing.g * inv_facing * 255.0;
  vec2 front = abs(facing_code - 253.0) < 0.5 ? vec2(0.70710678, 0.70710678)
      : abs(facing_code - 252.0) < 0.5 ? vec2(-0.70710678, 0.70710678) : vec2(0.0, 1.0);
  // g = 251/255, or 254/255 as above: a standing sprite, not a wall.
  if (offset_card || abs(facing_code - 251.0) < 0.5) {
    upright = 1.0;
    back_weight = 1.0 - u.ground.w;
  }
  // g = 64 + azimuth in 64 steps from down the screen toward its right, + 64
  // for a slope: a face of a block (spec/71_block_shapes DESIGN 5.1).
  if (facing_code > 63.5 && facing_code < 191.5) {
    float code = floor(facing_code + 0.5) - 64.0;
    float turn = mod(code, 64.0) / 64.0 * 6.28318530718;
    front = vec2(sin(turn), cos(turn));
    back_weight = code > 63.5 ? 0.5 : 1.0;
    upright = 1.0;
  }
  // g = 32/255: lying flat above the ground, as a raised floor or a block's top
  // (spec/54_tilemap_levels DESIGN 3.6).
  bool raised = abs(facing_code - 32.0) < 0.5;
  if (raised)
    upright = 0.0;
  bool has_height = raised || upright > 0.5;
  float base_y = world_xy.y + height;
  float lift = u.ground.y; // the camera's own height moves the ground down the screen
  if (raised || lift != 0.0 || ((persp_k != 0.0 || squash < 1.0) && upright > 0.5)) {
    // The pixel lies or stands over a ground base point; its screen offset above
    // the base is height scaled by the ground scale there. Solve for the base.
    float rise = (has_height ? height : 0.0) + lift;
    float base_sy = (sp.y + rise) / max(1.0 - persp_k * rise, 0.02);
    float base_w = 1.0 / max(1.0 + persp_k * base_sy, 0.02);
    base_y = u.camera.y + base_sy * base_w / squash;
    if (upright <= 0.5)
      base_w = max(base_w - u.ground.z * persp_k * rise, 0.02);
    world_xy = vec2(u.camera.x + sp.x * base_w, upright > 0.5 ? base_y - height : base_y);
  }
  float above_ground = has_height ? max(height, 0.0) : 0.0;
  vec3 lit = vec3(0.0);
  float occlusion_debug = 1.0;
  float illumination = 0.0;
  vec2 ground_point = upright > 0.5 ? vec2(world_xy.x - column_offset, base_y) : world_xy;
  int count = u.light_count.x;
  for (int i = 0; i < count && i < MAX_LIGHTS; ++i) {
    gpu_light light = u.lights[i];
    int light_type = light.light_type;

    if (light_type == LIGHT_TYPE_AMBIENT) {
      lit += light.color_intensity.rgb * light.color_intensity.a;
      illumination += dot(light.color_intensity.rgb, vec3(0.2126, 0.7152, 0.0722)) * light.color_intensity.a;
      continue;
    }

    // A light on a raised floor stands that much above what lies lower; what
    // stands on its floor is measured from there.
    float light_floor = light_type == LIGHT_TYPE_POINT ? light.occ_a.x : 0.0;
    float light_height = light.pos.z + max(light_floor - above_ground, 0.0);
    vec3 frag_pos = vec3(world_xy, 0.0);
    if (upright > 0.5)
      frag_pos.y += min(above_ground, light_floor);
    vec3 light_pos = vec3(light.pos.xy, light_height);

    // Out of range adds nothing: neither the surface (frag_pos) nor its place
    // on the ground, which differ on an upright sprite, is inside. The
    // occlusion view counts every light.
    if (light_type == LIGHT_TYPE_POINT && u.viewport_size.z < 3.5) {
      float reach = max(light.range, 0.0001) + 0.001;
      vec3 to_surface = light_pos - frag_pos;
      vec3 to_ground = vec3(ground_point - light.pos.xy, light_height);
      if (dot(to_surface, to_surface) >= reach * reach && dot(to_ground, to_ground) >= reach * reach)
        continue;
    }

    vec3 light_dir;
    float attenuation = 1.0;
    if (light_type == LIGHT_TYPE_DIRECTIONAL) {
      // dir.xy = travel direction scaled by cos(elevation), dir.z =
      // sin(elevation): elevation 0 is the purely horizontal light of old.
      light_dir = normalize(vec3(-light.dir.xy, light.dir.z));
    } else {
      vec3 to_light = light_pos - frag_pos;
      float dist = length(to_light);
      light_dir = dist > 0.0001 ? to_light / dist : vec3(0.0, 0.0, 1.0);
      float range = max(light.range, 0.0001);
      float inner = clamp(light.dir.z, 0.0, range);
      attenuation = 1.0 - clamp((dist - inner) / max(range - inner, 0.0001), 0.0, 1.0);
      if (light.cone.x > 0.0001) {
        vec2 away = frag_pos.xy - light.pos.xy;
        float away_length = length(away);
        float c = away_length > 0.0001 ? dot(away / away_length, light.dir.xy) + 1.0 : 2.0;
        attenuation *= clamp((c - light.cone.x) / max(light.cone.y - light.cone.x, 0.0001), 0.0, 1.0);
      }
    }

    float visibility = 1.0;
    float reached = 1.0; // by the occluders
    if (light.pos.w > -0.5) {
      int ch = int(light.pos.w + 0.5);
      float m = ch == 0 ? shadow_mask.r : (ch == 1 ? shadow_mask.g : (ch == 2 ? shadow_mask.b : shadow_mask.a));
      visibility = 1.0 - clamp(light.dir.w, 0.0, 1.0) * m;
    }
    if (light.occ.x > 0.5 && u.light_count.y > 0) {
      // Occluders block the light at the point's place on the ground (an
      // upright card stands on its base).
      vec2 ground = ground_point;
      float ov = occ_visibility(light.occ, light.occ_a, light.occ_b, light_type == LIGHT_TYPE_DIRECTIONAL, light.pos.xy,
          ground, u.light_count.y, u.viewport_size.w, u.light_count.z);
      visibility *= 1.0 - clamp(light.occ.y, 0.0, 1.0) * (1.0 - ov);
      occlusion_debug *= 1.0 - clamp(light.occ.y, 0.0, 1.0) * (1.0 - ov);
      reached = 1.0 - clamp(light.occ.y, 0.0, 1.0) * (1.0 - ov);
    }
    // Illumination level (spec/52 3.3): no normals, facing or height shadows.
    float level = dot(light.color_intensity.rgb, vec3(0.2126, 0.7152, 0.0722)) * light.color_intensity.a * reached;
    if (light_type != LIGHT_TYPE_DIRECTIONAL) {
      vec2 away = ground_point - light.pos.xy;
      float range = max(light.range, 0.0001);
      float inner = clamp(light.dir.z, 0.0, range);
      float dist = length(vec3(away, light_height));
      level *= 1.0 - clamp((dist - inner) / max(range - inner, 0.0001), 0.0, 1.0);
      if (light.cone.x > 0.0001) {
        float away_length = length(away);
        float c = away_length > 0.0001 ? dot(away / away_length, light.dir.xy) + 1.0 : 2.0;
        level *= clamp((c - light.cone.x) / max(light.cone.y - light.cone.x, 0.0001), 0.0, 1.0);
      }
    }
    illumination += level;
    // Direction the light travels along the floor to reach the sprite's base;
    // along its front (down the screen) means it arrives from behind.
    vec2 travel = light_type == LIGHT_TYPE_DIRECTIONAL ? light.dir.xy : vec2(world_xy.x, base_y) - light.pos.xy;
    float travel_length = length(travel);
    if (travel_length > 0.0001)
      visibility *= 1.0 - upright * back_weight * smoothstep(0.0, 0.4, dot(travel, front) / travel_length);
    float ndotl = max(dot(normal, light_dir), 0.0);
    lit += light.color_intensity.rgb * light.color_intensity.a * ndotl * attenuation * visibility;
  }

#endif // !AMBIENT_ONLY
#if EXTRA_TARGETS
  if (u.sight_info.x != 0)
    out_sight = sight_value(ground_point, illumination);
#endif
#if DEBUG_VIEWS
  // viewport_size.z = 5: the "Sight" debug view (red visible, green explored,
  // blue illuminated).
  if (u.viewport_size.z > 4.5) {
    out_color = vec4(out_sight.r, out_sight.g, out_sight.a, 1.0);
    out_light = vec4(0.0, 0.0, 0.0, 1.0);
    return;
  }
  // viewport_size.z = 4: the "Occlusion" debug view (1 = every light reaches, 0 = blocked).
  if (u.viewport_size.z > 3.5) {
    out_color = vec4(vec3(occlusion_debug), 1.0);
    out_light = vec4(0.0, 0.0, 0.0, 1.0);
    return;
  }
#endif
  out_color = vec4(mix(albedo * lit, albedo, emissive), coverage);
#if EXTRA_TARGETS
  out_light = vec4(lit, coverage);
#endif
}
