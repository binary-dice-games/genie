// MIT License © 2026 Binary Dice Games
/**
 * @file memory_bar.hpp
 * @brief The `"MemoryBar"` element: one stacked usage bar with a clickable
 *        legend (spec/38_performance_panel/DESIGN.md section 8).
 */
#pragma once

#include <context/context.hpp>
#include <imgui/imgui_renderer.hpp>
#include <ui/ui_element.hpp>

#include <cstdint>

namespace bdg::genie {

/// @brief The color of a `perf::memory_category`'s segment, as ImGui packs it.
uint32_t memory_category_color(int category);

/// @brief Registers `"MemoryBar"` in the `"wish"` bison namespace.
void register_memory_bar_element();

/**
 * @brief Draw a `"MemoryBar"`. Fields: `title` and `total` (the header),
 *        `values` (bytes per `perf::memory_category`), `capacity` (bytes the
 *        whole bar stands for; 0 or less than the sum: the sum) and
 *        `selected` (category, -1 for none). Clicking a segment or a legend
 *        entry enqueues `"changed"` with `value` = the category.
 */
void render_memory_bar(bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

} // namespace bdg::genie
