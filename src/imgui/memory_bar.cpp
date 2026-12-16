// MIT License © 2026 Binary Dice Games
/// @file memory_bar.cpp
#include "src/imgui/memory_bar.hpp"
#include "src/imgui/ui_scale.hpp"
#include "src/perf/memory_report.hpp"

#include "src/bison/bison_object.hpp"

#include <imgui.h>

#include <algorithm>
#include <string>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

uint32_t memory_category_color(int category) {
  static constexpr uint32_t kColors[] = {
      IM_COL32(255, 45, 85, 255),   // textures
      IM_COL32(175, 82, 222, 255),  // fonts
      IM_COL32(255, 149, 0, 255),   // render targets
      IM_COL32(52, 199, 89, 255),   // geometry
      IM_COL32(90, 200, 250, 255),  // audio
      IM_COL32(10, 122, 255, 255),  // video
      IM_COL32(255, 204, 0, 255),   // scripts
      IM_COL32(142, 142, 147, 255), // other
  };
  static_assert(std::size(kColors) == perf::kMemoryCategories);
  return category >= 0 && category < static_cast<int>(std::size(kColors)) ? kColors[category] : kColors[7];
}

void register_memory_bar_element() {
  auto proto = dynamic_ptr{"MemoryBar"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("MemoryBar"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("A stacked memory usage bar with a clickable legend."));
  dynamic::addClass("wish"_key, std::move(proto), "Element"_key,
      dynamic::make_factory<wish::ui_element>("wish"_key, "MemoryBar"_key));
}

void render_memory_bar(wish::imgui_renderer&, const wish::ui_element& node, const wish::context& s) {
  const std::string title = node.get_as<std::string>("title"_key, std::string{});
  const std::string total = node.get_as<std::string>("total"_key, std::string{});
  std::vector<float> values = node.get_as<std::vector<float>>("values"_key, {});
  values.resize(perf::kMemoryCategories, 0.0f);
  const int selected = node.get_as<int32_t>("selected"_key, -1);
  float sum = 0.0f;
  int used = 0;
  for (float v : values)
    if (v > 0.0f) {
      sum += v;
      ++used;
    }
  const float capacity = std::max(node.get_as<float>("capacity"_key, 0.0f), sum);

  const float u = ui_scale();
  const float line = ImGui::GetTextLineHeight();
  const float width = std::max(ImGui::GetContentRegionAvail().x, 160.0f * u);
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->AddText(origin, ImGui::GetColorU32(ImGuiCol_Text), title.c_str());
  const float total_width = ImGui::CalcTextSize(total.c_str()).x;
  dl->AddText({origin.x + width - total_width, origin.y}, ImGui::GetColorU32(ImGuiCol_TextDisabled), total.c_str());

  int clicked = -1;
  auto hit = [&](int category, ImVec2 at, ImVec2 size, const char* kind) {
    ImGui::SetCursorScreenPos(at);
    const std::string id = std::string(kind) + std::to_string(category);
    if (ImGui::InvisibleButton(id.c_str(), size))
      clicked = category;
    if (ImGui::IsItemHovered())
      ImGui::SetTooltip("%s: %s", perf::memory_category_label(static_cast<perf::memory_category>(category)),
          perf::format_bytes(static_cast<uint64_t>(values[category])).c_str());
  };

  ImGui::PushID(&node);
  // ── Bar ──
  const float bar_top = origin.y + line + 6.0f * u;
  const float bar_height = 18.0f * u;
  const float gap = std::max(1.5f * u, 1.0f);
  dl->AddRectFilled({origin.x, bar_top}, {origin.x + width, bar_top + bar_height}, IM_COL32(255, 255, 255, 28),
      4.0f * u);
  float x = origin.x;
  int drawn = 0;
  for (int c = 0; c < static_cast<int>(perf::kMemoryCategories) && capacity > 0.0f; ++c) {
    if (values[c] <= 0.0f)
      continue;
    // A small consumer stays visible and clickable.
    const float w = std::min(std::max(width * values[c] / capacity, 4.0f * u), origin.x + width - x);
    if (w <= 0.0f)
      break;
    ++drawn;
    ImDrawFlags corners = ImDrawFlags_RoundCornersNone;
    if (drawn == 1)
      corners = ImDrawFlags_RoundCornersLeft;
    if (drawn == used && x + w >= origin.x + width - 1.0f)
      corners = drawn == 1 ? ImDrawFlags_RoundCornersAll : ImDrawFlags_RoundCornersRight;
    const float right = x + std::max(w - gap, 1.0f);
    ImU32 color = memory_category_color(c);
    if (selected >= 0 && selected != c)
      color = (color & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 130);
    dl->AddRectFilled({x, bar_top}, {right, bar_top + bar_height}, color,
        corners == ImDrawFlags_RoundCornersNone ? 0.0f : 4.0f * u, corners);
    hit(c, {x, bar_top}, {w, bar_height}, "##bar");
    x += w;
  }

  // ── Legend, wrapped ──
  float lx = origin.x;
  float ly = bar_top + bar_height + 6.0f * u;
  const float row = line + 4.0f * u;
  for (int c = 0; c < static_cast<int>(perf::kMemoryCategories); ++c) {
    if (values[c] <= 0.0f)
      continue;
    const std::string label = std::string(perf::memory_category_label(static_cast<perf::memory_category>(c))) + " " +
        perf::format_bytes(static_cast<uint64_t>(values[c]));
    const float dot = 4.0f * u;
    const float item = dot * 2 + 5.0f * u + ImGui::CalcTextSize(label.c_str()).x;
    if (lx > origin.x && lx + item > origin.x + width) {
      lx = origin.x;
      ly += row;
    }
    if (selected == c)
      dl->AddRectFilled({lx - 3.0f * u, ly - 1.0f * u}, {lx + item + 3.0f * u, ly + line + 1.0f * u},
          IM_COL32(255, 255, 255, 36), 4.0f * u);
    dl->AddCircleFilled({lx + dot, ly + line * 0.5f}, dot, memory_category_color(c));
    dl->AddText({lx + dot * 2 + 5.0f * u, ly}, ImGui::GetColorU32(ImGuiCol_Text), label.c_str());
    hit(c, {lx, ly}, {item, line}, "##legend");
    lx += item + 14.0f * u;
  }
  ImGui::PopID();

  ImGui::SetCursorScreenPos(origin);
  ImGui::Dummy({width, ly + row - origin.y});

  if (clicked >= 0) {
    dynamic payload;
    payload["value"_key] = int32_t{clicked};
    wish::enqueue_event(s, node.wish_id(), "changed"_key, std::move(payload));
  }
}

} // namespace bdg::genie
