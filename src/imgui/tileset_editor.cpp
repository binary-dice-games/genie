// MIT License © 2026 Binary Dice Games
/// @file tileset_editor.cpp
#include "src/imgui/tileset_editor.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/bison/bison_object.hpp"
#include "src/editor/asset_settings_commands.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/tileset_meta.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/math/tile_grid.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/server/genie_context.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

namespace fs = std::filesystem;
using tileset_meta::ojson;

constexpr ImU32 kBacking = IM_COL32(38, 42, 50, 255);
constexpr ImU32 kSolid = IM_COL32(230, 70, 70, 255);
constexpr ImU32 kRamp = IM_COL32(240, 150, 40, 255);
constexpr ImU32 kSprite = IM_COL32(70, 200, 110, 255);
constexpr ImU32 kOccluder = IM_COL32(250, 220, 60, 255);
constexpr ImU32 kSelected = IM_COL32(255, 255, 255, 255);
constexpr ImU32 kText = IM_COL32(235, 235, 235, 255);
constexpr float kGap = 4.0f;

/// @brief Filter values beyond group ids.
constexpr int32_t kFilterAll = 0;
constexpr int32_t kFilterTransitions = -1;
constexpr int32_t kFilterLoose = -2;

constexpr const char* kWeight = "weight";

/// @brief The editor of one tileset in one session. Kept outside the widget
///        node because every edit rebuilds the Inspector (and its widgets).
struct editor_state {
  std::string path;
  asset_ptr tileset_hold;
  asset_ptr atlas_hold;
  tileset_definition def;       ///< The baked definition with the `.meta`'s edits applied.
  std::vector<ImVec2> outline;  ///< The cell polygon in a unit square.
  tileset_meta::source_info source;
  bool editable = false;
  bool valid = false;
  bool dirty = true;
  int32_t revision = -1;
  uint64_t history = ~uint64_t{0};  ///< `history_serial()` the definition was read at.
  fs::file_time_type meta_time{};
  std::string message;

  // The brush and the view.
  std::string property = "collision";
  bool eraser = false;
  std::map<std::string, tile_property_value> values;
  float weight = 1.0f;
  bool group_mode = false;
  int32_t filter = kFilterAll;
  int32_t cell = 56;

  // Interaction.
  int32_t selected = 0;
  bool stroking = false;
  int32_t last_painted = 0;
  uint64_t stroke = 0;
};

using state_key = std::pair<const void*, std::string>;

editor_state& state_for(const context& gs, const std::string& path) {
  static std::map<state_key, editor_state> states;
  editor_state& st = states[{&gs, path}];
  st.path = path;
  return st;
}

uint64_t next_stroke_id() {
  static uint64_t counter = 0;
  return 0x7115e7000000ULL + ++counter;
}

// ── Loading ──────────────────────────────────────────────────────────────────

/// @brief Reloads the definition when the tileset, its `.meta` or an edit changed.
void refresh(editor_state& st, context& gs) {
  st.valid = false;
  st.message.clear();
  if (!gs.asset_manager) {
    st.message = "No asset manager.";
    return;
  }
  // Any command or undo may have rewritten the source.
  if (gs.editor_manager && gs.editor_manager->history_serial() != st.history) {
    st.history = gs.editor_manager->history_serial();
    st.dirty = true;
  }
  const asset_ptr previous = st.tileset_hold;
  try {
    st.tileset_hold = gs.asset_manager->load(st.path, "TilesetAsset"_key);
  } catch (const std::exception& e) {
    st.message = e.what();
    return;
  }
  if (st.tileset_hold != previous) // a reload or a new session: nothing cached is valid
    st.dirty = true;
  auto* ts = dynamic_cast<tileset_asset*>(st.tileset_hold.get());
  if (!ts || ts->state() != "loaded"_key) {
    st.message = "Loading...";
    return;
  }
  if (st.dirty || st.source.kind == tileset_meta::source_kind::None)
    st.source = tileset_meta::classify(gs, st.path);
  std::error_code ec;
  const fs::path& stamp_file = !st.source.json_file.empty() ? st.source.json_file : st.source.meta_file;
  const auto time = stamp_file.empty() ? fs::file_time_type{} : fs::last_write_time(stamp_file, ec);
  if (!st.dirty && ts->revision() == st.revision && time == st.meta_time) {
    st.valid = true;
    return;
  }
  st.editable = st.source.kind != tileset_meta::source_kind::None;
  std::string error;
  if (!tileset_meta::load_definition(gs, st.path, st.source, st.def, error)) {
    st.message = "Cannot read the tileset's source: " + error;
    st.def = ts->definition();
    st.editable = false;
  }
  st.revision = ts->revision();
  st.meta_time = time;
  st.dirty = false;

  // The cell's outline in a unit square, for the overlays.
  const tileset_grid& g = st.def.grid;
  const tile_grid grid(g.orientation, g.tile_size, g.hex_side, g.axis);
  const tile_polygon poly = grid.cell_polygon({0, 0});
  const rect box = grid.cell_bounds({0, 0});
  const vec2 extent{std::max(box.max.x - box.min.x, 1e-3f), std::max(box.max.y - box.min.y, 1e-3f)};
  st.outline.clear();
  for (int i = 0; i < poly.count; ++i)
    st.outline.push_back({(poly.points[i].x - box.min.x) / extent.x, (poly.points[i].y - box.min.y) / extent.y});

  try {
    st.atlas_hold = gs.asset_manager->load(st.def.atlas, "AtlasAsset"_key);
  } catch (const std::exception&) {
    st.atlas_hold.reset();
  }
  st.valid = true;
}

// ── Values ───────────────────────────────────────────────────────────────────

const std::vector<const char*>* key_options(const std::string& name) {
  static const std::vector<const char*> collision{"None", "Full", "RampLeft", "RampRight", "Sprite"};
  static const std::vector<const char*> occluder{"None", "Full", "Collision"};
  static const std::vector<const char*> ambient_occluder{"Auto", "None", "Full"};
  if (name == "collision")
    return &collision;
  if (name == "occluder")
    return &occluder;
  if (name == "ambient_occluder")
    return &ambient_occluder;
  return nullptr;
}

/// @brief The brush's starting value for @p pd: the one that visibly changes a tile.
tile_property_value initial_value(const tile_property_def& pd) {
  if (pd.name == "collision" || pd.name == "occluder" || pd.name == "ambient_occluder")
    return std::string{"Full"};
  if (std::holds_alternative<bool>(pd.default_value))
    return !std::get<bool>(pd.default_value);
  return pd.default_value;
}

std::string value_text(const tile_property_value& v) {
  char buf[64];
  if (const auto* b = std::get_if<bool>(&v))
    return *b ? "true" : "false";
  if (const auto* i = std::get_if<int32_t>(&v))
    return std::to_string(*i);
  if (const auto* f = std::get_if<float>(&v)) {
    std::snprintf(buf, sizeof buf, "%g", static_cast<double>(*f));
    return buf;
  }
  if (const auto* s = std::get_if<std::string>(&v))
    return *s;
  std::string out;
  for (float f : std::get<std::vector<float>>(v)) {
    std::snprintf(buf, sizeof buf, "%g", static_cast<double>(f));
    out += (out.empty() ? "" : ", ") + std::string{buf};
  }
  return out;
}

/// @brief The widget editing @p v. @return Whether it changed.
bool edit_value(const tile_property_def& pd, tile_property_value& v) {
  bool changed = false;
  ImGui::SetNextItemWidth(-1.0f);
  if (pd.type == tile_property_type::Bool && std::holds_alternative<bool>(v)) {
    bool b = std::get<bool>(v);
    if ((changed = ImGui::Checkbox("##value", &b)))
      v = b;
  } else if (pd.type == tile_property_type::Int && std::holds_alternative<int32_t>(v)) {
    int i = std::get<int32_t>(v);
    if ((changed = ImGui::InputInt("##value", &i)))
      v = static_cast<int32_t>(i);
  } else if (pd.type == tile_property_type::Float && std::holds_alternative<float>(v)) {
    float f = std::get<float>(v);
    if ((changed = ImGui::DragFloat("##value", &f, 0.05f, 0.0f, 0.0f, "%.3g")))
      v = f;
  } else if (pd.type == tile_property_type::FloatList && std::holds_alternative<std::vector<float>>(v)) {
    auto list = std::get<std::vector<float>>(v);
    const int n = static_cast<int>(std::clamp<size_t>(list.size(), 1, 4));
    list.resize(static_cast<size_t>(n));
    if ((changed = ImGui::DragScalarN("##value", ImGuiDataType_Float, list.data(), n, 0.02f, nullptr, nullptr, "%.3g")))
      v = list;
  } else if (std::holds_alternative<std::string>(v)) {
    std::string s = std::get<std::string>(v);
    if (const auto* options = key_options(pd.name)) {
      if (ImGui::BeginCombo("##value", s.c_str())) {
        for (const char* option : *options)
          if (ImGui::Selectable(option, s == option)) {
            v = std::string{option};
            changed = true;
          }
        ImGui::EndCombo();
      }
    } else {
      char buf[128];
      std::snprintf(buf, sizeof buf, "%s", s.c_str());
      if ((changed = ImGui::InputText("##value", buf, sizeof buf)))
        v = std::string{buf};
    }
  }
  return changed;
}

// ── Painting ─────────────────────────────────────────────────────────────────

/// @brief Runs @p cmd as part of the current stroke.
bool execute(context& gs, editor_state& st, std::unique_ptr<editor_command> cmd) {
  if (!cmd || !gs.editor_manager)
    return false;
  gs.editor_manager->execute(gs, std::move(cmd), st.stroke);
  st.dirty = true;
  return true;
}

/// @brief Sets (or with @p clear removes) @p property on a tile or, with
///        @p group, a group. Where it is written depends on the tileset's
///        source (spec/51_tileset_editor/DESIGN.md section 2).
bool paint(context& gs, editor_state& st, const tile_def* tile, const tile_group* group, const std::string& property,
    bool clear) {
  if (!st.editable)
    return false;
  const bool weight = property == kWeight;
  if (weight && !tile)
    return false;
  std::optional<tile_property_value> value;
  if (weight)
    value = clear ? 1.0f : st.weight;
  else if (!clear)
    value = st.values[property];
  if (st.source.kind == tileset_meta::source_kind::Generated) {
    return execute(gs, st, make_tileset_meta_command(gs, st.path, property, [&](ojson& meta) {
      if (weight)
        return tileset_meta::set_tile_weight(meta, *tile, std::get<float>(*value));
      return group ? tileset_meta::set_group_property(meta, *group, property, value)
                   : tileset_meta::set_tile_property(meta, *tile, property, value);
    }));
  }
  const tileset_meta::property_edit edit{group != nullptr, group ? group->id : tile->id, property, value};
  return execute(gs, st, make_tileset_definition_command(gs, st.path, property, [&](tileset_definition& def) {
    return tileset_meta::apply_edit(def, edit);
  }));
}

/// @brief The group a tile is painted through in the "Whole groups" target.
const tile_group* owner_group(const tileset_definition& def, const tile_def& tile) {
  for (const auto& g : def.groups)
    if (g.id == tile.group)
      return &g;
  return nullptr;
}

// ── Drawing ──────────────────────────────────────────────────────────────────

const tile_group* find_group(const tileset_definition& def, int32_t id) {
  for (const auto& g : def.groups)
    if (g.id == id)
      return &g;
  return nullptr;
}

std::string group_name(const tileset_definition& def, int32_t id) {
  const tile_group* g = find_group(def, id);
  return g ? g->name : std::string{};
}

/// @brief The cell outline (or a ramp's polygon) scaled into [@p a, @p a + @p size].
void fill_poly(ImDrawList* dl, const std::vector<ImVec2>& unit, ImVec2 a, float size, ImU32 color, bool filled,
    float thickness = 1.5f, float inset = 0.0f) {
  std::vector<ImVec2> pts;
  pts.reserve(unit.size());
  for (const ImVec2& p : unit)
    pts.push_back({a.x + inset + p.x * (size - 2.0f * inset), a.y + inset + p.y * (size - 2.0f * inset)});
  if (pts.size() < 3)
    return;
  if (filled)
    dl->AddConvexPolyFilled(pts.data(), static_cast<int>(pts.size()), (color & 0x00ffffffu) | (90u << 24));
  dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), color, ImDrawFlags_Closed, thickness);
}

/// @brief Draws @p tile's image fitted into the square at @p at.
void draw_image(wish::imgui_renderer& r, const wish::context& s, ImDrawList* dl, editor_state& st, atlas_asset& atlas,
    const tile_def& tile, ImVec2 at, float size) {
  const auto entry = atlas.find_image(tile_frame_image(tile, atlas, ImGui::GetTime()));
  if (!entry)
    return;
  const ImTextureID tex = atlas_albedo_page_texture(r, atlas, st.def.atlas, entry->page, s);
  if (!tex)
    return;
  const vec2 page = atlas.page_size();
  const float w = (entry->uv.max.x - entry->uv.min.x) * page.x;
  const float h = (entry->uv.max.y - entry->uv.min.y) * page.y;
  const float scale = size / std::max(std::max(w, h), 1.0f);
  // Images larger than a cell keep their proportions and sit at the bottom.
  dl->AddImage(tex, {at.x, at.y + size - h * scale}, {at.x + w * scale, at.y + size},
      {entry->uv.min.x, entry->uv.min.y}, {entry->uv.max.x, entry->uv.max.y});
}

std::string number_text(float v) {
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.3g", static_cast<double>(v));
  return buf;
}

/// @brief A badge of text on the tile's lower left.
void badge(ImDrawList* dl, ImVec2 at, float size, const std::string& t, ImU32 color = kText) {
  const ImVec2 extent = ImGui::CalcTextSize(t.c_str());
  const ImVec2 pos{at.x + 2, at.y + size - extent.y - 1};
  dl->AddRectFilled(pos, {pos.x + extent.x + 2, pos.y + extent.y}, IM_COL32(0, 0, 0, 190));
  dl->AddText({pos.x + 1, pos.y}, color, t.c_str());
}

/// @brief The collision shape of @p kind with ramp heights @p lo, @p hi.
void draw_collision(ImDrawList* dl, const editor_state& st, tile_collision kind, float lo, float hi, ImVec2 at,
    float size) {
  switch (kind) {
  case tile_collision::None:
    break;
  case tile_collision::Full:
    fill_poly(dl, st.outline, at, size, kSolid, true);
    break;
  case tile_collision::Sprite:
    fill_poly(dl, {{0, 0}, {1, 0}, {1, 1}, {0, 1}}, at, size, kSprite, true, 1.5f, 2.0f);
    break;
  case tile_collision::RampLeft:
  case tile_collision::RampRight: {
    const bool right = kind == tile_collision::RampRight;
    fill_poly(dl, {{0, 1}, {1, 1}, {1, 1 - (right ? hi : lo)}, {0, 1 - (right ? lo : hi)}}, at, size, kRamp, true);
    break;
  }
  }
}

/// @brief The overlay of the selected tool's property on one tile: what the
///        brush has painted, so a click visibly changes the tile. A dot marks
///        a value the tile sets itself (as opposed to inheriting it).
void draw_overlay(ImDrawList* dl, editor_state& st, const tile_def& tile, ImVec2 at, float size) {
  if (st.property == kWeight) {
    if (std::fabs(tile.weight - 1.0f) > 1e-4f)
      badge(dl, at, size, "w " + number_text(tile.weight), kOccluder);
    return;
  }
  const auto p = tileset_meta::resolve_property(st.def, tile, st.property);
  if (!p)
    return;
  const std::string& name = st.property;
  if (name == "collision" || name == "ramp_heights") {
    float lo = 0.0f, hi = 1.0f;
    if (auto h = tileset_meta::resolve_property(st.def, tile, "ramp_heights");
        h && std::holds_alternative<std::vector<float>>(h->value) &&
        std::get<std::vector<float>>(h->value).size() == 2) {
      lo = std::clamp(std::get<std::vector<float>>(h->value)[0], 0.0f, 1.0f);
      hi = std::clamp(std::get<std::vector<float>>(h->value)[1], 0.0f, 1.0f);
    }
    if (auto c = tileset_meta::resolve_property(st.def, tile, "collision");
        c && std::holds_alternative<std::string>(c->value)) {
      const tile_collision kind = parse_tile_collision(std::get<std::string>(c->value));
      draw_collision(dl, st, kind, lo, hi, at, size);
      if (kind == tile_collision::RampLeft || kind == tile_collision::RampRight)
        badge(dl, at, size, number_text(lo) + "-" + number_text(hi), kRamp);
      else if (kind != tile_collision::None)
        badge(dl, at, size, std::get<std::string>(c->value), kText);
    }
  } else if (name == "occluder") {
    if (std::holds_alternative<std::string>(p->value)) {
      const tile_occluder o = parse_tile_occluder(std::get<std::string>(p->value));
      if (o == tile_occluder::Full)
        fill_poly(dl, st.outline, at, size, kOccluder, true, 2.0f, 2.0f);
      else if (o == tile_occluder::Collision)
        fill_poly(dl, st.outline, at, size, kOccluder, false, 1.5f, 2.0f);
      if (o != tile_occluder::None)
        badge(dl, at, size, std::get<std::string>(p->value), kOccluder);
    }
  } else if (name == "ambient_occluder") {
    if (std::holds_alternative<std::string>(p->value)) {
      const tile_ambient_occluder o = parse_tile_ambient_occluder(std::get<std::string>(p->value));
      if (o == tile_ambient_occluder::Full)
        fill_poly(dl, st.outline, at, size, kOccluder, true, 2.0f, 2.0f);
      if (o != tile_ambient_occluder::Auto)
        badge(dl, at, size, std::get<std::string>(p->value), kOccluder);
    }
  } else if (name == "nav_cost" && std::holds_alternative<float>(p->value)) {
    const float cost = std::get<float>(p->value);
    if (std::fabs(cost - 1.0f) > 1e-4f) {
      // Cheaper than 1 greenish, dearer reddish.
      const ImU32 color = cost > 1.0f ? IM_COL32(230, 80, 60, 255) : IM_COL32(70, 200, 120, 255);
      dl->AddRectFilled(at, {at.x + size, at.y + size}, (color & 0x00ffffffu) | (90u << 24));
      badge(dl, at, size, "x" + number_text(cost), kText);
    }
  } else if (std::holds_alternative<bool>(p->value)) {
    if (std::get<bool>(p->value)) {
      dl->AddRectFilled(at, {at.x + size, at.y + size}, IM_COL32(70, 200, 120, 80));
      badge(dl, at, size, name, kText);
    }
  } else {
    // Custom values: shown where they differ from the schema default.
    const tile_property_def* pd = nullptr;
    for (const auto& d : st.def.schema)
      if (d.name == name)
        pd = &d;
    if (pd && p->value != pd->default_value)
      badge(dl, at, size, value_text(p->value), kText);
  }
  if (p->source == tileset_meta::property_source::Tile)
    dl->AddCircleFilled({at.x + size - 5.0f, at.y + 5.0f}, 3.0f, kSelected);
}

/// @brief What the pointer is over this frame, for the frame's input handling.
struct hit {
  const tile_def* tile = nullptr;
};

/// @brief One tile: thumbnail, overlays, hover/selection frame.
void draw_tile(wish::imgui_renderer& r, const wish::context& s, ImDrawList* dl, editor_state& st, atlas_asset* atlas,
    const tile_def& tile, ImVec2 at, float size, hit& under_pointer) {
  const ImVec2 end{at.x + size, at.y + size};
  dl->AddRectFilled(at, end, kBacking);
  if (atlas)
    draw_image(r, s, dl, st, *atlas, tile, at, size);
  draw_overlay(dl, st, tile, at, size);
  if (tile.id == st.selected)
    dl->AddRect(at, end, kSelected, 0.0f, 0, 2.0f);
  if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(at, end))
    under_pointer.tile = &tile;
}

/// @brief @p tiles as a wrapped grid of thumbnails.
void draw_tile_grid(wish::imgui_renderer& r, const wish::context& s, editor_state& st, atlas_asset* atlas,
    const std::vector<const tile_def*>& tiles, hit& under_pointer) {
  if (tiles.empty()) {
    ImGui::TextDisabled("(none)");
    return;
  }
  const float size = static_cast<float>(st.cell);
  const float avail = std::max(ImGui::GetContentRegionAvail().x, size);
  const int cols = std::max(1, static_cast<int>((avail + kGap) / (size + kGap)));
  const int rows = (static_cast<int>(tiles.size()) + cols - 1) / cols;
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  ImGui::Dummy({avail, static_cast<float>(rows) * (size + kGap)});
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const ImVec2 clip_min = dl->GetClipRectMin(), clip_max = dl->GetClipRectMax();
  for (size_t i = 0; i < tiles.size(); ++i) {
    const ImVec2 at{origin.x + static_cast<float>(static_cast<int>(i) % cols) * (size + kGap),
        origin.y + static_cast<float>(static_cast<int>(i) / cols) * (size + kGap)};
    if (at.y + size < clip_min.y || at.y > clip_max.y)
      continue;
    draw_tile(r, s, dl, st, atlas, *tiles[i], at, size, under_pointer);
  }
}

/// @brief One layout of a stamp, each piece a tile cell.
void draw_stamp_layout(wish::imgui_renderer& r, const wish::context& s, editor_state& st, atlas_asset* atlas,
    const tile_group& g, const std::vector<int32_t>& layout, hit& under_pointer) {
  const int cols = std::max(1, g.size[0]);
  const int rows = std::max(1, g.size[1]);
  const float avail = std::max(ImGui::GetContentRegionAvail().x, 32.0f);
  const float size = std::clamp((avail - kGap * static_cast<float>(cols - 1)) / static_cast<float>(cols), 12.0f,
      static_cast<float>(st.cell));
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  ImGui::Dummy({static_cast<float>(cols) * (size + kGap), static_cast<float>(rows) * (size + kGap)});
  ImDrawList* dl = ImGui::GetWindowDrawList();
  for (size_t i = 0; i < layout.size() && i < static_cast<size_t>(cols * rows); ++i) {
    if (!layout[i])
      continue;
    const tile_def* tile = nullptr;
    for (const auto& t : st.def.tiles)
      if (t.id == layout[i])
        tile = &t;
    if (!tile)
      continue;
    const ImVec2 at{origin.x + static_cast<float>(static_cast<int>(i) % cols) * (size + kGap),
        origin.y + static_cast<float>(static_cast<int>(i) / cols) * (size + kGap)};
    draw_tile(r, s, dl, st, atlas, *tile, at, size, under_pointer);
  }
}

/// @brief "collision=Full, nav_cost=2": the properties a group sets itself.
std::string group_summary(const tile_group& g) {
  std::string out;
  for (const auto& [name, value] : g.properties)
    out += (out.empty() ? "" : ", ") + name + "=" + value_text(value);
  return out;
}

const char* source_name(tileset_meta::property_source source) {
  switch (source) {
  case tileset_meta::property_source::Tile:
    return "tile";
  case tileset_meta::property_source::Group:
    return "group";
  default:
    return "default";
  }
}

void tooltip_for(const editor_state& st, const tile_def& tile) {
  ImGui::BeginTooltip();
  ImGui::Text("%s  (#%d)", tile.image.c_str(), tile.id);
  const std::string group = group_name(st.def, tile.group);
  if (!group.empty())
    ImGui::TextDisabled("group: %s", group.c_str());
  else if (!tile.corners.empty())
    ImGui::TextDisabled("transition tile");
  for (const auto& pd : st.def.schema)
    if (auto p = tileset_meta::resolve_property(st.def, tile, pd.name))
      ImGui::Text("%s: %s  (%s)", pd.name.c_str(), value_text(p->value).c_str(), source_name(p->source));
  ImGui::Text("weight: %s", number_text(tile.weight).c_str());
  ImGui::EndTooltip();
}

} // namespace

void register_tileset_editor_element() {
  auto proto = dynamic_ptr{"TilesetEditor"_rkey, {}};
  proto->addField("tileset"_rkey,
      field{std::string{}, attr<DisplayName>("Tileset"),
          attr<Description>("The tileset (resource-relative path) whose tile properties are edited."),
          attr<Category>("Data")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Tileset Editor"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Paints tile properties onto a tileset's tiles and stamps (Inspector)."));
  dynamic::addClass("wish"_key, std::move(proto), "Element"_key,
      dynamic::make_factory<wish::ui_element>("wish"_key, "TilesetEditor"_key));
}

void render_tileset_editor(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  const std::string path = node.get_as<std::string>("tileset"_key, std::string{});
  if (path.empty())
    return;
  editor_state& st = state_for(gs, path);
  refresh(st, gs);
  if (!st.valid) {
    ImGui::TextUnformatted(st.message.c_str());
    return;
  }
  auto* atlas = dynamic_cast<atlas_asset*>(st.atlas_hold.get());
  if (atlas && atlas->state() != "loaded"_key)
    atlas = nullptr;
  if (!st.message.empty())
    ImGui::TextColored({1.0f, 0.6f, 0.3f, 1.0f}, "%s", st.message.c_str());
  if (!st.editable)
    ImGui::TextWrapped("This tileset has no source folder (a player build?): its properties are read-only.");
  else if (st.source.kind == tileset_meta::source_kind::Unsourced)
    ImGui::TextDisabled("No source yet: the first edit writes a <name>.tileset.json beside the project's assets.");

  // ── Tools: one button per property, drawn like what it paints ───────────
  std::vector<std::string> names;
  for (const auto& pd : st.def.schema) {
    names.push_back(pd.name);
    if (names.size() == builtin_tile_properties().size())
      names.push_back(kWeight);
  }
  if (std::find(names.begin(), names.end(), kWeight) == names.end())
    names.push_back(kWeight);
  if (std::find(names.begin(), names.end(), st.property) == names.end())
    st.property = names.front();

  // The engine's icon for a property: built-ins and weight have their own,
  // footsteps a walking figure, anything else sliders.
  auto icon_stem = [](const std::string& name, bool eraser) -> std::string {
    if (eraser)
      return "tile_erase";
    if (name == "ambient_occluder")
      return "tile_prop_occluder";
    for (const char* known : {"collision", "ramp_heights", "occluder", "nav_cost", "weight"})
      if (name == known)
        return std::string{"tile_prop_"} + known;
    return name.find("foot") != std::string::npos ? "tile_prop_footstep" : "tile_prop_custom";
  };
  const float button = 34.0f;
  auto tool_button = [&](const std::string& name, bool eraser) {
    ImGui::PushID(name.c_str());
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool chosen = eraser ? st.eraser : (!st.eraser && st.property == name);
    if (ImGui::InvisibleButton("##tool", {button, button})) {
      if (eraser)
        st.eraser = !st.eraser;
      else {
        st.property = name;
        st.eraser = false;
      }
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 end{at.x + button, at.y + button};
    const bool hovered = ImGui::IsItemHovered();
    dl->AddRectFilled(at, end,
        ImGui::GetColorU32(chosen ? ImGuiCol_ButtonActive : hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button),
        ImGui::GetStyle().FrameRounding);
    if (chosen)
      dl->AddRect(at, end, ImGui::GetColorU32(ImGuiCol_CheckMark), ImGui::GetStyle().FrameRounding, 0, 1.5f);
    const auto& rs = static_cast<const context&>(s);
    const std::string file = (rs.resource_dir / genie_icon(icon_stem(name, eraser))).string();
    if (const ImTextureID tex = r.get_or_load_texture(file, rs.resource_dir, &rs.embedded_crc32s)) {
      const float pad = 5.0f;
      dl->AddImage(tex, {at.x + pad, at.y + pad}, {end.x - pad, end.y - pad});
    } else {
      const std::string label = name.substr(0, 2);
      const ImVec2 extent = ImGui::CalcTextSize(label.c_str());
      dl->AddText({at.x + (button - extent.x) * 0.5f, at.y + (button - extent.y) * 0.5f}, kText, label.c_str());
    }
    if (hovered)
      ImGui::SetTooltip("%s", eraser ? "Eraser: clear the property so it is inherited again" : name.c_str());
    ImGui::PopID();
  };
  for (const auto& name : names) {
    tool_button(name, false);
    ImGui::SameLine();
  }
  tool_button("eraser", true);

  // The tool's value, and where it is painted.
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(st.eraser ? "Clears" : "Value");
  ImGui::SameLine();
  if (st.eraser) {
    ImGui::TextDisabled("%s on the tiles you click", st.property.c_str());
  } else if (st.property == kWeight) {
    ImGui::SetNextItemWidth(120.0f);
    ImGui::DragFloat("##value", &st.weight, 0.05f, 0.0f, 100.0f, "%.3g");
  } else {
    for (const auto& pd : st.def.schema) {
      if (pd.name != st.property)
        continue;
      auto [it, inserted] = st.values.try_emplace(pd.name, initial_value(pd));
      if (it->second.index() != pd.default_value.index())
        it->second = initial_value(pd);
      ImGui::PushItemWidth(160.0f);
      edit_value(pd, it->second);
      ImGui::PopItemWidth();
    }
  }
  if (ImGui::RadioButton("Tiles", !st.group_mode))
    st.group_mode = false;
  ImGui::SameLine();
  if (ImGui::RadioButton("Whole groups", st.group_mode))
    st.group_mode = true;
  ImGui::SameLine();
  std::string current = "All";
  if (st.filter == kFilterTransitions)
    current = "Transitions";
  else if (st.filter == kFilterLoose)
    current = "Loose tiles";
  else if (st.filter > 0)
    current = group_name(st.def, st.filter);
  ImGui::SetNextItemWidth(120.0f);
  if (ImGui::BeginCombo("##filter", current.c_str())) {
    if (ImGui::Selectable("All", st.filter == kFilterAll))
      st.filter = kFilterAll;
    for (const auto& g : st.def.groups)
      if (ImGui::Selectable(g.name.c_str(), st.filter == g.id))
        st.filter = g.id;
    if (ImGui::Selectable("Transitions", st.filter == kFilterTransitions))
      st.filter = kFilterTransitions;
    if (ImGui::Selectable("Loose tiles", st.filter == kFilterLoose))
      st.filter = kFilterLoose;
    ImGui::EndCombo();
  }
  ImGui::SetNextItemWidth(-1.0f);
  ImGui::SliderInt("##cell", &st.cell, 24, 128, "Tile size %d");
  ImGui::TextDisabled("Click or drag to paint, right click to clear. A white dot marks a value the tile sets itself.");
  if (gs.editor_manager && gs.editor_manager->unbaked_assets().contains(path))
    ImGui::TextColored({1.0f, 0.8f, 0.3f, 1.0f}, "Edits wait for a rebuild (Assets panel) to reach the game.");

  // ── Tiles ───────────────────────────────────────────────────────────────
  hit under_pointer;
  std::vector<const tile_def*> transitions, loose;
  for (const auto& t : st.def.tiles)
    if (!t.group)
      (t.corners.empty() ? loose : transitions).push_back(&t);

  const tile_group* painted_header = nullptr;
  bool header_cleared = false;
  auto header = [&](const tile_group& g, size_t count) {
    ImGui::PushID(g.id);
    const std::string label = g.name + "  (" + std::to_string(count) + ")###group";
    const bool open = ImGui::TreeNodeEx(label.c_str(),
        ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth);
    if ((ImGui::IsItemClicked(ImGuiMouseButton_Left) || ImGui::IsItemClicked(ImGuiMouseButton_Right)) &&
        !ImGui::IsItemToggledOpen()) {
      painted_header = &g;
      header_cleared = ImGui::IsItemClicked(ImGuiMouseButton_Right);
    }
    if (ImGui::IsItemHovered() && st.group_mode)
      ImGui::SetTooltip("Click to paint the whole group");
    const std::string summary = group_summary(g);
    if (!summary.empty()) {
      ImGui::SameLine();
      ImGui::TextDisabled("%s", summary.c_str());
    }
    return open;
  };

  for (const auto& g : st.def.groups) {
    if (st.filter != kFilterAll && st.filter != g.id)
      continue;
    if (g.kind == tile_group_kind::Terrain) {
      std::vector<const tile_def*> tiles;
      for (const auto& t : st.def.tiles)
        if (t.group == g.id)
          tiles.push_back(&t);
      if (header(g, tiles.size())) {
        draw_tile_grid(r, s, st, atlas, tiles, under_pointer);
        ImGui::TreePop();
      }
      ImGui::PopID();
    } else {
      if (header(g, g.variants.size())) {
        for (size_t v = 0; v < g.variants.size(); ++v) {
          if (g.variants.size() > 1)
            ImGui::TextDisabled("Variant %d", static_cast<int>(v) + 1);
          ImGui::PushID(static_cast<int>(v));
          draw_stamp_layout(r, s, st, atlas, g, g.variants[v], under_pointer);
          ImGui::PopID();
        }
        ImGui::TreePop();
      }
      ImGui::PopID();
    }
  }
  if ((st.filter == kFilterAll || st.filter == kFilterTransitions) && !transitions.empty()) {
    if (ImGui::TreeNodeEx("Transitions", ImGuiTreeNodeFlags_DefaultOpen)) {
      draw_tile_grid(r, s, st, atlas, transitions, under_pointer);
      ImGui::TreePop();
    }
  }
  if ((st.filter == kFilterAll || st.filter == kFilterLoose) && !loose.empty()) {
    if (ImGui::TreeNodeEx("Loose tiles", ImGuiTreeNodeFlags_DefaultOpen)) {
      draw_tile_grid(r, s, st, atlas, loose, under_pointer);
      ImGui::TreePop();
    }
  }

  // ── Input: a stroke is a press and the drag that follows ───────────────
  const bool left_down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
  const bool right_down = ImGui::IsMouseDown(ImGuiMouseButton_Right);
  if (painted_header) {
    st.stroke = next_stroke_id();
    paint(gs, st, nullptr, painted_header, st.property, st.eraser || header_cleared);
  }
  if (under_pointer.tile) {
    tooltip_for(st, *under_pointer.tile);
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
      st.stroking = true;
      st.last_painted = 0;
      st.stroke = next_stroke_id();
      st.selected = under_pointer.tile->id;
    }
  }
  if (st.stroking && (left_down || right_down)) {
    if (under_pointer.tile && under_pointer.tile->id != st.last_painted) {
      st.last_painted = under_pointer.tile->id;
      const tile_def& t = *under_pointer.tile;
      const bool clear = st.eraser || (right_down && !left_down);
      if (st.group_mode) {
        if (const tile_group* g = owner_group(st.def, t))
          paint(gs, st, nullptr, g, st.property, clear);
      } else
        paint(gs, st, &t, nullptr, st.property, clear);
    }
  } else {
    st.stroking = false;
  }

  // ── The selected tile ───────────────────────────────────────────────────
  const tile_def* chosen = nullptr;
  for (const auto& t : st.def.tiles)
    if (t.id == st.selected)
      chosen = &t;
  if (!chosen)
    return;
  ImGui::Separator();
  ImGui::Text("%s  (#%d)", chosen->image.c_str(), chosen->id);
  const std::string owner = group_name(st.def, chosen->group);
  if (!owner.empty())
    ImGui::TextDisabled("group: %s", owner.c_str());
  if (!chosen->corners.empty()) {
    std::string corners;
    for (int32_t c : chosen->corners) {
      const std::string n = group_name(st.def, c);
      corners += (corners.empty() ? "" : ", ") + (n.empty() ? std::to_string(c) : n);
    }
    ImGui::TextDisabled("corners: %s", corners.c_str());
  }
  if (ImGui::BeginTable("##selected", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
    ImGui::TableSetupColumn("property", ImGuiTableColumnFlags_WidthStretch, 0.4f);
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.4f);
    ImGui::TableSetupColumn("from", ImGuiTableColumnFlags_WidthStretch, 0.2f);
    const tile_def tile = *chosen; // a command's rebuild may move the definition
    for (const auto& pd : st.def.schema) {
      const auto p = tileset_meta::resolve_property(st.def, tile, pd.name);
      if (!p)
        continue;
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(pd.name.c_str());
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(value_text(p->value).c_str());
      ImGui::TableNextColumn();
      if (p->source == tileset_meta::property_source::Tile && st.editable) {
        ImGui::PushID(pd.name.c_str());
        if (ImGui::SmallButton("clear")) {
          st.stroke = next_stroke_id();
          paint(gs, st, &tile, nullptr, pd.name, true);
        }
        ImGui::PopID();
      } else {
        ImGui::TextDisabled("%s", source_name(p->source));
      }
    }
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(kWeight);
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(number_text(tile.weight).c_str());
    ImGui::EndTable();
  }
}

} // namespace bdg::genie
