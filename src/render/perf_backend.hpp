// MIT License © 2026 Binary Dice Games
/**
 * @file perf_backend.hpp
 * @brief What both genie renderers report to the performance monitor at the
 *        end of a frame (spec/38_performance_panel/DESIGN.md section 5.3).
 */
#pragma once

#include "src/perf/memory_report.hpp"
#include "src/perf/perf_monitor.hpp"
#include "src/render/deferred_renderer.hpp"

#include <imgui.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace bdg::genie {

/// @brief Closes the monitor's frame when the backend's end_frame() returns.
struct perf_frame_closer {
  ~perf_frame_closer() { perf::monitor::instance().end_frame(); }
};

/// @brief Whether a top-level element is the performance panel.
inline bool is_perf_panel(const bdg::bison::dynamic& root) {
  using namespace bdg::bison;
  const auto* marked = root.findField<bool>("__perf_panel"_key);
  return marked && *marked;
}

/**
 * @brief Publishes UI draw calls, resident textures and render target bytes.
 * @param targets  Iterables of (key, group) pairs whose group has `width`,
 *                 `height`, `format` and `color_textures`.
 */
template <typename... Targets>
void report_backend_counters(const ImDrawData* draw_data, size_t textures, uint64_t texture_bytes,
    const Targets&... targets) {
  perf::monitor& m = perf::monitor::instance();
  if (!m.enabled() || !m.in_frame())
    return;
  int ui_draws = 0;
  for (const ImDrawList* list : draw_data->CmdLists)
    ui_draws += list->CmdBuffer.Size;
  m.set(perf::counter_id::ui_draw_calls, ui_draws);
  m.set(perf::counter_id::textures_resident, static_cast<double>(textures));
  m.set(perf::counter_id::texture_bytes, static_cast<double>(texture_bytes));
  uint64_t target_bytes = 0;
  auto add = [&](const auto& groups) {
    for (const auto& [key, group] : groups) {
      const uint64_t pixel = group.format == gpu_target_format::RGBA16F ? 8u : 4u;
      target_bytes += static_cast<uint64_t>(group.width) * static_cast<uint64_t>(group.height) * pixel *
          group.color_textures.size();
    }
  };
  (add(targets), ...);
  m.set(perf::counter_id::target_bytes, static_cast<double>(target_bytes));
}

/// @brief A GPU buffer a backend keeps between frames.
struct perf_gpu_buffer {
  const char* name;
  uint64_t bytes;
};

/**
 * @brief Publishes what holds GPU memory (and the CPU copies ImGui keeps) to
 *        `perf::memory_monitor`, when the performance panel asks.
 * @param textures  src -> (width, height) of the resident image textures.
 * @param dynamic   handle -> (width, height) of the dynamic textures.
 * @param handle_of The `gpu_dynamic_texture` of a @p dynamic key, to find its
 *                  label.
 */
template <typename Textures, typename Dynamic, typename HandleOf, typename... Targets>
void publish_backend_memory(const ImDrawData* draw_data, const Textures& textures, const Dynamic& dynamic,
    HandleOf handle_of, const std::vector<perf_gpu_buffer>& buffers, const Targets&... targets) {
  using perf::memory_category;
  using perf::memory_domain;
  perf::memory_monitor& monitor = perf::memory_monitor::instance();
  if (!monitor.due())
    return;
  std::vector<perf::memory_item> items;
  auto add = [&](memory_domain domain, memory_category category, std::string name, std::string detail,
                 uint64_t bytes) {
    if (bytes > 0)
      items.push_back({domain, category, std::move(name), std::move(detail), bytes});
  };
  auto pixels = [](uint64_t w, uint64_t h) { return std::to_string(w) + " x " + std::to_string(h); };

  for (const auto& [src, size] : textures)
    add(memory_domain::gpu, memory_category::textures, src, pixels(size.first, size.second),
        uint64_t{size.first} * size.second * 4u);

  for (const auto& [key, size] : dynamic) {
    auto [category, name] = monitor.label_of(handle_of(key));
    if (name.empty()) {
      category = memory_category::textures;
      name = "Dynamic texture";
    }
    const uint64_t bytes = uint64_t{size.first} * size.second * 4u;
    add(memory_domain::gpu, category, name, pixels(size.first, size.second), bytes);
    if (category == memory_category::fonts) // glyph pages keep their pixels
      add(memory_domain::system, category, name, "CPU copy", bytes);
  }

  auto add_targets = [&](const auto& groups, const char* kind) {
    for (const auto& [key, group] : groups) {
      const bool hdr = group.format == gpu_target_format::RGBA16F;
      const uint64_t bytes = static_cast<uint64_t>(group.width) * static_cast<uint64_t>(group.height) *
          (hdr ? 8u : 4u) * group.color_textures.size();
      add(memory_domain::gpu, memory_category::render_targets,
          std::string(kind) + " " + pixels(group.width, group.height),
          std::to_string(group.color_textures.size()) + (hdr ? " x RGBA16F" : " x RGBA8"), bytes);
    }
  };
  (add_targets(targets, "Render target"), ...);

  // Dear ImGui's atlas (UI text and icons) and the font files behind it.
  for (const ImTextureData* tex : ImGui::GetPlatformIO().Textures) {
    if (!tex || tex->Status == ImTextureStatus_Destroyed)
      continue;
    const std::string size = pixels(tex->Width, tex->Height);
    const uint64_t bytes = static_cast<uint64_t>(tex->GetSizeInBytes());
    add(memory_domain::gpu, memory_category::fonts, "UI font atlas", size, bytes);
    if (tex->Pixels)
      add(memory_domain::system, memory_category::fonts, "UI font atlas", size + ", CPU copy", bytes);
  }
  for (const ImFontConfig& source : ImGui::GetIO().Fonts->Sources)
    add(memory_domain::system, memory_category::fonts, source.Name, "font file",
        static_cast<uint64_t>(source.FontDataSize > 0 ? source.FontDataSize : 0));

  uint64_t draw_bytes = 0, list_bytes = 0;
  for (const ImDrawList* list : draw_data->CmdLists) {
    draw_bytes += static_cast<uint64_t>(list->VtxBuffer.Size) * sizeof(ImDrawVert) +
        static_cast<uint64_t>(list->IdxBuffer.Size) * sizeof(ImDrawIdx);
    list_bytes += static_cast<uint64_t>(list->VtxBuffer.Capacity) * sizeof(ImDrawVert) +
        static_cast<uint64_t>(list->IdxBuffer.Capacity) * sizeof(ImDrawIdx);
  }
  add(memory_domain::gpu, memory_category::geometry, "Frame vertices and indices", "sprites and UI", draw_bytes);
  add(memory_domain::system, memory_category::geometry, "Draw lists", "sprites and UI", list_bytes);
  for (const perf_gpu_buffer& buffer : buffers)
    add(memory_domain::gpu, memory_category::geometry, buffer.name, "buffer", buffer.bytes);

  monitor.publish(std::move(items));
}

} // namespace bdg::genie
