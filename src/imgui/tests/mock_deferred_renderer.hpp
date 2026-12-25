// MIT License © 2026 Binary Dice Games
/// @file mock_deferred_renderer.hpp
/// @brief Recording `deferred_capable_renderer` shared by the renderer,
///        gizmo and deferred-pipeline tests
///        (spec/28_unified_deferred_rendering/DESIGN.md: every Viewport
///        renders through the deferred pipeline, so every test that renders
///        one needs a deferred-capable renderer).
#pragma once

#include "src/render/deferred_renderer.hpp"

#include <imgui.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace bdg::genie::test {

/// @brief Mirrors genie_ui_renderer.cpp's anonymous-namespace
///        `geometry_vertex` byte for byte (that struct is private to its
///        translation unit), so a captured draw's raw vertex bytes can be
///        decoded. Keep in sync if the production layout changes.
struct captured_geometry_vertex {
  float x, y;
  float u, v;
  float emissive;
  float r, g, b, a; ///< Tint: mesh colour or particle colour.
  float height, upright; ///< Upright sprites: height above the base, 1.
  float normal_x, normal_y; ///< -1 for a mirrored tile's normal map axis.
  float w;                  ///< Clip w: 1, or the depth factor of a ground-perspective flat quad.
};

/// @brief Captures every `begin_gpu_pass()`/`draw_gpu()` call instead of
///        requiring a real GPU backend.
class mock_deferred_renderer : public bdg::wish::imgui_renderer, public deferred_capable_renderer {
 public:
  struct draw_record {
    int pass_index;
    gpu_pipeline_id pipeline;
    std::vector<uint8_t> vertex_bytes;
    int vertex_count;
    std::vector<uint16_t> indices;
    std::vector<ImTextureID> textures;
    std::vector<uint8_t> uniform_bytes;
    std::optional<rect> scissor; ///< set_gpu_scissor() in force (clip space).
  };

  gpu_target_group begin_gpu_pass(const gpu_pass_desc& desc) override {
    pass_descs.push_back(desc);
    current_pass_ = static_cast<int>(pass_descs.size()) - 1;
    scissor_.reset();
    return reinterpret_cast<gpu_target_group>(static_cast<uintptr_t>(pass_descs.size())); // 1-based, never null
  }

  void end_gpu_pass() override { current_pass_ = -1; }

  void set_gpu_scissor(const std::optional<rect>& clip) override {
    scissor_ = clip;
    ++scissor_calls;
  }

  /// Offscreen readback: an opaque green target of the pass's size, counted in
  /// `readbacks`. `fail_readback` makes it report failure.
  bool read_gpu_target(gpu_target_group targets, int color_index, std::vector<uint8_t>& rgba) override {
    rgba.clear();
    auto index = reinterpret_cast<uintptr_t>(targets);
    if (fail_readback || index == 0 || index > pass_descs.size() || color_index < 0 ||
        color_index >= pass_descs[index - 1].color_count)
      return false;
    ++readbacks;
    const auto& desc = pass_descs[index - 1];
    rgba.assign(static_cast<size_t>(desc.width) * desc.height * 4, 0);
    for (size_t i = 0; i < rgba.size(); i += 4) {
      rgba[i + 1] = 255;
      rgba[i + 3] = 255;
    }
    return true;
  }

  gpu_pipeline_id create_gpu_pipeline(const gpu_pipeline_desc& desc) override {
    std::string key;
    key.append(desc.vertex_shader.bytecode.begin(), desc.vertex_shader.bytecode.end());
    key.push_back('|');
    key.append(desc.fragment_shader.bytecode.begin(), desc.fragment_shader.bytecode.end());
    key.push_back('|');
    key += desc.vertex_shader.glsl_desktop_source;
    key.push_back('|');
    key += desc.fragment_shader.glsl_desktop_source;
    key += "|" + std::to_string(desc.vertex_stride) + "|" + std::to_string(desc.color_target_count) + "|" +
           std::to_string(desc.fragment_shader.sampler_count) + "|" +
           std::to_string(desc.fragment_shader.uniform_buffer_size);

    auto it = pipeline_ids_by_key.find(key);
    if (it != pipeline_ids_by_key.end())
      return it->second;

    auto id = reinterpret_cast<gpu_pipeline_id>(static_cast<uintptr_t>(++next_pipeline_id));
    pipeline_ids_by_key[key] = id;
    pipeline_descs_by_id[id] = desc;
    return id;
  }

  void draw_gpu(gpu_pipeline_id pipeline, const void* vertex_data, int vertex_count, const uint16_t* indices,
      int index_count, const std::vector<ImTextureID>& textures, const void* uniform_data,
      size_t uniform_bytes) override {
    draw_record rec;
    rec.pass_index = current_pass_;
    rec.pipeline = pipeline;
    rec.vertex_count = vertex_count;
    auto stride_it = pipeline_descs_by_id.find(pipeline);
    ASSERT_NE(stride_it, pipeline_descs_by_id.end());
    size_t stride = stride_it->second.vertex_stride;
    auto* bytes = static_cast<const uint8_t*>(vertex_data);
    rec.vertex_bytes.assign(bytes, bytes + stride * static_cast<size_t>(vertex_count));
    rec.indices.assign(indices, indices + index_count);
    rec.textures = textures;
    rec.scissor = scissor_;
    if (uniform_data && uniform_bytes > 0) {
      auto* ubytes = static_cast<const uint8_t*>(uniform_data);
      rec.uniform_bytes.assign(ubytes, ubytes + uniform_bytes);
    }
    draws.push_back(std::move(rec));
  }

  ImTextureID gpu_target_texture(gpu_target_group targets, int color_index) override {
    return ImTextureID{(reinterpret_cast<uintptr_t>(targets) << 8) | static_cast<uintptr_t>(color_index)};
  }

  void release_gpu_targets(uint64_t target_id) override { released_targets.push_back(target_id); }

  ImTextureID create_solid_texture(uint8_t r, uint8_t g, uint8_t b, uint8_t a) override {
    uint32_t key = (uint32_t(r) << 24) | (uint32_t(g) << 16) | (uint32_t(b) << 8) | uint32_t(a);
    auto it = solid_textures.find(key);
    if (it != solid_textures.end())
      return it->second;
    ImTextureID id{0x50000000u + key};
    solid_textures[key] = id;
    return id;
  }

  ImTextureID get_or_load_texture(const std::string& src, const std::filesystem::path&,
      const std::unordered_map<std::string, uint32_t>*) override {
    auto it = texture_ids.find(src);
    if (it != texture_ids.end())
      return it->second;
    ImTextureID id{next_texture_id++};
    texture_ids[src] = id;
    return id;
  }

  // Video's dynamic-texture primitive (spec/16_video/DESIGN.md): fake
  // handles only, never a real GPU.
  gpu_dynamic_texture create_dynamic_texture(int width, int height) override {
    auto handle = reinterpret_cast<gpu_dynamic_texture>(static_cast<uintptr_t>(++next_dynamic_texture_id_));
    dynamic_texture_dims[handle] = {width, height};
    return handle;
  }
  void update_dynamic_texture(gpu_dynamic_texture tex, const uint8_t*) override {
    ASSERT_TRUE(dynamic_texture_dims.count(tex));
    ++dynamic_texture_updates;
  }
  ImTextureID dynamic_texture_handle(gpu_dynamic_texture tex) override {
    return ImTextureID{0x60000000u + static_cast<uint32_t>(reinterpret_cast<uintptr_t>(tex))};
  }
  void destroy_dynamic_texture(gpu_dynamic_texture tex) override { dynamic_texture_dims.erase(tex); }
  /// @brief Dynamic textures created and not destroyed.
  size_t live_dynamic_textures() const { return dynamic_texture_dims.size(); }

  // A real, already-`Build()`'d font from the test's own ImGui context,
  // regardless of path/size, so render_text_overlay()'s AddText() call
  // produces real glyph vertices instead of dereferencing a fake ImFont*.
  ImFont* get_or_load_font(const std::string&, float) override {
    auto& fonts = ImGui::GetIO().Fonts->Fonts;
    return fonts.empty() ? nullptr : fonts[0];
  }

  /// @brief Vertices drawn with the font shader (spec/34_post_processing
  ///        section 3.8) in pass @p pass_index.
  int text_vertex_count(int pass_index = 0) const {
    int n = 0;
    for (const draw_record& d : draws) {
      const gpu_pipeline_desc* desc = pipeline_desc(d.pipeline);
      if (d.pass_index == pass_index && desc && desc->fragment_shader.glsl_uniform_block == "TextUniforms")
        n += d.vertex_count;
    }
    return n;
  }

  /// @brief The pipeline description a captured draw used.
  const gpu_pipeline_desc* pipeline_desc(gpu_pipeline_id id) const {
    auto it = pipeline_descs_by_id.find(id);
    return it == pipeline_descs_by_id.end() ? nullptr : &it->second;
  }

  std::vector<gpu_pass_desc> pass_descs;
  std::vector<uint64_t> released_targets;
  bool hdr_supported = true;
  int readbacks = 0;
  int scissor_calls = 0;
  bool fail_readback = false;
  std::vector<draw_record> draws;
  int dynamic_texture_updates = 0; ///< `update_dynamic_texture()` calls.
  std::unordered_map<std::string, ImTextureID> texture_ids;
  uint64_t next_texture_id = 1;

 protected:
  bool backend_supports_target_format(gpu_target_format) const override { return hdr_supported; }

 private:
  int current_pass_ = -1;
  std::optional<rect> scissor_;
  std::unordered_map<std::string, gpu_pipeline_id> pipeline_ids_by_key;
  std::unordered_map<gpu_pipeline_id, gpu_pipeline_desc> pipeline_descs_by_id;
  uint64_t next_pipeline_id = 0;
  std::unordered_map<uint32_t, ImTextureID> solid_textures;
  std::unordered_map<gpu_dynamic_texture, std::pair<int, int>> dynamic_texture_dims;
  uint64_t next_dynamic_texture_id_ = 0;
};

/// @brief One geometry-pass quad, decoded back into Viewport-local screen
///        pixels (top-left origin), in submission order.
struct captured_quad {
  ImVec2 center;
  ImVec2 p1, p2, p3, p4;
  ImVec2 uv1, uv3;
  ImTextureID albedo = ImTextureID{};
  captured_geometry_vertex v0{};
};

/// @brief Every quad the geometry pass (the first pass of the frame)
///        submitted, in order, for a @p width x @p height Viewport.
inline std::vector<captured_quad> geometry_quads(const mock_deferred_renderer& r, float width, float height) {
  std::vector<captured_quad> quads;
  auto to_screen = [&](const captured_geometry_vertex& v) {
    return ImVec2((v.x + 1.0f) * 0.5f * width, (v.y + 1.0f) * 0.5f * height);
  };
  for (const auto& d : r.draws) {
    if (d.pass_index != 0)
      continue;
    std::vector<captured_geometry_vertex> verts(static_cast<size_t>(d.vertex_count));
    if (d.vertex_bytes.size() != verts.size() * sizeof(captured_geometry_vertex))
      continue;
    std::memcpy(verts.data(), d.vertex_bytes.data(), d.vertex_bytes.size());
    for (size_t i = 0; i + 3 < verts.size(); i += 4) {
      captured_quad q;
      q.p1 = to_screen(verts[i]);
      q.p2 = to_screen(verts[i + 1]);
      q.p3 = to_screen(verts[i + 2]);
      q.p4 = to_screen(verts[i + 3]);
      q.uv1 = ImVec2(verts[i].u, verts[i].v);
      q.uv3 = ImVec2(verts[i + 2].u, verts[i + 2].v);
      q.center = ImVec2((q.p1.x + q.p3.x) * 0.5f, (q.p1.y + q.p3.y) * 0.5f);
      q.albedo = d.textures.empty() ? ImTextureID{} : d.textures[0];
      q.v0 = verts[i];
      quads.push_back(q);
    }
  }
  return quads;
}

} // namespace bdg::genie::test
