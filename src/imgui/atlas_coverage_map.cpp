// MIT License © 2026 Binary Dice Games
/// @file atlas_coverage_map.cpp
#include "src/imgui/atlas_coverage_map.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/baked/baked_file.hpp"
#include "src/bison/bison_object.hpp"
#include "src/editor/atlas_coverage.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/server/genie_context.hpp"

#include <imgui.h>

#include <algorithm>
#include <filesystem>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr ImU32 kSprite = IM_COL32(80, 180, 120, 255);
constexpr ImU32 kPadding = IM_COL32(230, 170, 50, 255);
constexpr ImU32 kUnused = IM_COL32(120, 30, 90, 255);
constexpr ImU32 kHatch = IM_COL32(230, 70, 170, 255);
constexpr ImU32 kBacking = IM_COL32(48, 52, 62, 255);
constexpr ImU32 kSelected = IM_COL32(255, 255, 255, 255);
constexpr float kBarHeight = 14.0f;
constexpr float kMaxPage = 512.0f;

/// @brief The manifest last read, kept until the file changes.
class coverage_map_state : public bison::userdata {
 public:
  std::filesystem::path file;
  std::filesystem::file_time_type time{};
  baked::atlas_data data;
  atlas_coverage coverage;
  int32_t padding = 1;
  bool valid = false;
};

coverage_map_state& state_of(const wish::ui_element& node) {
  auto state = std::dynamic_pointer_cast<coverage_map_state>(node.getUserdata());
  if (!state) {
    state = std::make_shared<coverage_map_state>();
    const_cast<wish::ui_element&>(node).setUserdata(state);
  }
  return *state;
}

void refresh(coverage_map_state& state, context& gs, const std::string& atlas_path) {
  const std::filesystem::path file = gs.resource_dir / atlas_path;
  std::error_code ec;
  const auto time = std::filesystem::last_write_time(file, ec);
  if (!ec && file == state.file && time == state.time)
    return;
  state.file = file;
  state.time = time;
  state.valid = false;
  try {
    const auto bytes = baked::read_file(file);
    state.data = baked::decode_atlas(bytes.data(), bytes.size());
  } catch (const std::exception&) {
    return;
  }
  state.padding = atlas_padding(gs, atlas_path);
  state.coverage = measure_atlas(state.data, state.padding);
  state.valid = state.data.page_width > 0 && state.data.page_height > 0;
}

/// @brief A swatch and its label, on the current line.
void legend(ImU32 color, const char* text) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float side = ImGui::GetTextLineHeight();
  ImGui::GetWindowDrawList()->AddRectFilled(at, {at.x + side, at.y + side}, color);
  ImGui::Dummy({side, side});
  ImGui::SameLine(0.0f, 4.0f);
  ImGui::TextUnformatted(text);
}

} // namespace

void register_atlas_coverage_map_element() {
  auto proto = dynamic_ptr{"AtlasCoverageMap"_rkey, {}};
  proto->addField("image"_rkey,
      field{std::string{}, attr<DisplayName>("Image"),
          attr<Description>("\"<atlas path>#<image name>\": the atlas shown and the image outlined."),
          attr<Category>("Data")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Atlas Coverage Map"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("An atlas's pages with sprites, padding and unused space told apart (Inspector)."));
  dynamic::addClass("wish"_key, std::move(proto), "Element"_key,
      dynamic::make_factory<wish::ui_element>("wish"_key, "AtlasCoverageMap"_key));
}

void render_atlas_coverage_map(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  const std::string path = node.get_as<std::string>("image"_key, std::string{});
  const auto ref = split_atlas_reference(path);
  if (!ref)
    return;
  coverage_map_state& state = state_of(node);
  refresh(state, gs, ref->first);
  if (!state.valid) {
    ImGui::TextUnformatted("The atlas is not baked.");
    return;
  }
  const atlas_coverage& c = state.coverage;

  atlas_asset* atlas = nullptr;
  asset_ptr held;
  if (gs.asset_manager) {
    try {
      held = gs.asset_manager->load(ref->first, "AtlasAsset"_key);
      atlas = dynamic_cast<atlas_asset*>(held.get());
    } catch (const std::exception&) {
    }
  }
  const bool textured = atlas && atlas->state() == "loaded"_key;

  // ── Stacked bar and legend ─────────────────────────────────────────────
  const float width = std::max(ImGui::GetContentRegionAvail().x, 64.0f);
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImVec2 at = ImGui::GetCursorScreenPos();
  ImGui::Dummy({width, kBarHeight});
  dl->AddRectFilled(at, {at.x + width, at.y + kBarHeight}, kUnused);
  const float sprite_w = width * static_cast<float>(c.fraction(c.sprite_px));
  const float padding_w = width * static_cast<float>(c.fraction(c.padding_px));
  dl->AddRectFilled(at, {at.x + sprite_w, at.y + kBarHeight}, kSprite);
  dl->AddRectFilled({at.x + sprite_w, at.y}, {at.x + sprite_w + padding_w, at.y + kBarHeight}, kPadding);
  legend(kSprite, "sprites");
  ImGui::SameLine();
  legend(kPadding, "padding");
  ImGui::SameLine();
  legend(kHatch, "unused");

  // ── Pages ───────────────────────────────────────────────────────────────
  const float page_w = static_cast<float>(state.data.page_width);
  const float page_h = static_cast<float>(state.data.page_height);
  // Fitted to the width, and no larger than kMaxPage either way.
  const float scale = std::min(std::min(width, kMaxPage) / page_w, kMaxPage / page_h);
  const ImVec2 extent{page_w * scale, page_h * scale};
  const float inv_w = 1.0f / page_w, inv_h = 1.0f / page_h;
  for (int32_t page = 0; page < c.pages; ++page) {
    ImGui::Text("Page %d of %d: %d x %d", page + 1, c.pages, state.data.page_width, state.data.page_height);
    at = ImGui::GetCursorScreenPos();
    ImGui::PushID(page);
    const bool clicked = ImGui::InvisibleButton("##atlas_page", extent);
    ImGui::PopID();
    if (!ImGui::IsItemVisible())
      continue;
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const ImVec2 end{at.x + extent.x, at.y + extent.y};
    dl->PushClipRect(at, end, true);
    dl->AddRectFilled(at, end, kUnused);
    for (float d = 0.0f; d < extent.x + extent.y; d += 9.0f)
      dl->AddLine({at.x + d, at.y}, {at.x + d - extent.y, at.y + extent.y}, kHatch, 1.0f);
    const ImTextureID tex = textured ? atlas_albedo_page_texture(r, *atlas, ref->first, page, s) : ImTextureID{};
    auto corner = [&](int32_t x, int32_t y) {
      return ImVec2{at.x + static_cast<float>(x) * scale, at.y + static_cast<float>(y) * scale};
    };
    const int32_t pad = state.padding;
    for (const auto& image : state.data.images)
      if (image.page == page)
        dl->AddRectFilled(corner(image.x - pad, image.y - pad), corner(image.x + image.w + pad, image.y + image.h + pad),
            kPadding);
    const baked::atlas_image_record* hot = nullptr;
    const baked::atlas_image_record* selected = nullptr;
    for (const auto& image : state.data.images) {
      if (image.page != page)
        continue;
      const ImVec2 a = corner(image.x, image.y), b = corner(image.x + image.w, image.y + image.h);
      // Transparent texels of a sprite are still its pixels: back them.
      dl->AddRectFilled(a, b, tex ? kBacking : kSprite);
      if (tex)
        dl->AddImage(tex, a, b, {static_cast<float>(image.x) * inv_w, static_cast<float>(image.y) * inv_h},
            {static_cast<float>(image.x + image.w) * inv_w, static_cast<float>(image.y + image.h) * inv_h});
      if (hovered && mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y)
        hot = &image;
      if (image.name == ref->second)
        selected = &image;
    }
    for (const auto* image : {selected, hot})
      if (image)
        dl->AddRect(corner(image->x, image->y), corner(image->x + image->w, image->y + image->h), kSelected, 0.0f, 0,
            2.0f);
    dl->PopClipRect();
    if (hot) {
      ImGui::SetTooltip("%s: %d x %d", hot->name.c_str(), hot->w, hot->h);
      if (clicked && gs.editor_manager)
        gs.editor_manager->select_asset("AtlasImage", ref->first + "#" + hot->name);
    }
  }
}

} // namespace bdg::genie
