// MIT License © 2026 Binary Dice Games
/// @file sprite_pivot_editor.cpp
#include "src/imgui/sprite_pivot_editor.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/bison/bison_object.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/sprite_meta.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/server/genie_context.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <sstream>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr float kHandleRadius = 5.0f;
constexpr float kHitRadius = 8.0f;
/// Frames a committed drag keeps showing its value while the atlas rebakes.
constexpr int kPendingFrames = 120;

constexpr ImU32 kChecker0 = IM_COL32(58, 62, 72, 255);
constexpr ImU32 kChecker1 = IM_COL32(70, 75, 86, 255);
constexpr ImU32 kBounds = IM_COL32(200, 205, 215, 160);
constexpr ImU32 kGround = IM_COL32(240, 150, 60, 255);
constexpr ImU32 kPoint = IM_COL32(80, 210, 240, 255);
constexpr ImU32 kCollider = IM_COL32(90, 220, 110, 255);
constexpr ImU32 kText = IM_COL32(220, 224, 232, 255);

/// @brief Per-node drag state (never serialized).
class pivot_editor_state : public bison::userdata {
 public:
  std::optional<sprite_handle> drag;   ///< The handle being dragged.
  vec2 value{0, 0};                    ///< Its current position.
  std::optional<sprite_handle> pending; ///< Committed, awaiting the rebake.
  vec2 pending_value{0, 0};
  int pending_frames = 0;
  float scale = 1.0f;  ///< Framing, frozen while dragging so the handle
  vec2 offset{0, 0};   ///< does not run away from the mouse.
};

pivot_editor_state& state_of(const wish::ui_element& node) {
  auto state = std::dynamic_pointer_cast<pivot_editor_state>(node.getUserdata());
  if (!state) {
    state = std::make_shared<pivot_editor_state>();
    const_cast<wish::ui_element&>(node).setUserdata(state);
  }
  return *state;
}

bool same_handle(const sprite_handle& a, const sprite_handle& b) {
  return a.what == b.what && a.name == b.name;
}

/// @brief Every handle of @p entry, in image pixels.
std::vector<sprite_handle> handles_of(const atlas_image_entry& entry) {
  const vec2 size = entry.pixel_size;
  std::vector<sprite_handle> out;
  if (entry.collider) {
    const atlas_collider& c = *entry.collider;
    if (c.shape == atlas_collider::kind::Box) {
      out.push_back({sprite_handle::kind::box_min, {}, c.box.min});
      out.push_back({sprite_handle::kind::box_max, {}, c.box.max});
    } else {
      out.push_back({sprite_handle::kind::circle_centre, {}, c.centre});
      out.push_back({sprite_handle::kind::circle_radius, {}, {c.centre.x + c.radius, c.centre.y}});
    }
  }
  out.push_back({sprite_handle::kind::ground, {}, {entry.pivot.x * size.x, entry.pivot.y * size.y}});
  for (const atlas_point& p : entry.points)
    out.push_back({sprite_handle::kind::point, p.name, {p.pos.x * size.x, p.pos.y * size.y}});
  return out;
}

std::set<std::string> split_lines(const std::string& text) {
  std::set<std::string> out;
  std::istringstream in(text);
  for (std::string line; std::getline(in, line);)
    if (!line.empty())
      out.insert(line);
  return out;
}

std::string handle_label(const sprite_handle& h) {
  switch (h.what) {
  case sprite_handle::kind::ground:
    return "ground";
  case sprite_handle::kind::point:
    return h.name;
  case sprite_handle::kind::box_min:
  case sprite_handle::kind::box_max:
    return "collider corner";
  case sprite_handle::kind::circle_centre:
    return "collider centre";
  case sprite_handle::kind::circle_radius:
    return "collider radius";
  }
  return {};
}

} // namespace

void register_sprite_pivot_editor_element() {
  auto proto = dynamic_ptr{"SpritePivotEditor"_rkey, {}};
  proto->addField("image"_rkey,
      field{std::string{}, attr<DisplayName>("Image"),
          attr<Description>("The edited atlas image, \"<atlas path>#<image name>\"."), attr<Category>("Data")});
  proto->addField("inherited"_rkey,
      field{std::string{}, attr<DisplayName>("Inherited Points"),
          attr<Description>("Names of points inherited from a broader .meta entry, one per line."),
          attr<Category>("Data")});
  proto->addField("height"_rkey,
      field{240.0f, attr<DisplayName>("Height"), attr<Description>("Preview height in pixels."),
          attr<Category>("Layout")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Sprite Pivot Editor"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Preview of an atlas image with its pivots and collider as draggable handles (Inspector)."));
  dynamic::addClass("wish"_key, std::move(proto), "Element"_key,
      dynamic::make_factory<wish::ui_element>("wish"_key, "SpritePivotEditor"_key));
}

bool commit_sprite_handle(context& ctx, const std::string& path, const sprite_handle& handle, vec2 px,
    const std::optional<atlas_collider>& collider) {
  if (!ctx.editor_manager)
    return false;
  std::string setting;
  std::function<bool(nlohmann::ordered_json&, const std::string&)> mutate;
  switch (handle.what) {
  case sprite_handle::kind::ground:
  case sprite_handle::kind::point:
    setting = handle.what == sprite_handle::kind::ground ? "pivot" : "pivot \"" + handle.name + "\"";
    mutate = [&](nlohmann::ordered_json& meta, const std::string& image) {
      sprite_meta::set_pivot(meta, image, handle.what == sprite_handle::kind::ground ? std::string{} : handle.name, px);
      return true;
    };
    break;
  default: {
    if (!collider)
      return false;
    atlas_collider c = *collider;
    if (handle.what == sprite_handle::kind::box_min || handle.what == sprite_handle::kind::box_max) {
      const vec2 other = handle.what == sprite_handle::kind::box_min ? c.box.max : c.box.min;
      c.box = rect{{std::min(px.x, other.x), std::min(px.y, other.y)}, {std::max(px.x, other.x), std::max(px.y, other.y)}};
      if (c.box.max.x - c.box.min.x <= 0.0f || c.box.max.y - c.box.min.y <= 0.0f)
        return false;
    } else if (handle.what == sprite_handle::kind::circle_centre) {
      c.centre = px;
    } else {
      c.radius = std::hypot(px.x - c.centre.x, px.y - c.centre.y);
      if (c.radius <= 0.0f)
        return false;
    }
    setting = "collider";
    mutate = [c](nlohmann::ordered_json& meta, const std::string& image) {
      sprite_meta::set_collider(meta, image, c);
      return true;
    };
  }
  }
  auto cmd = make_sprite_meta_command(ctx, path, setting, mutate);
  return cmd && ctx.editor_manager->execute(ctx, std::move(cmd));
}

void render_sprite_pivot_editor(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  const std::string path = node.get_as<std::string>("image"_key, std::string{});
  const float width = std::max(ImGui::GetContentRegionAvail().x, 64.0f);
  const float height = std::max(node.get_as<float>("height"_key, 240.0f), 64.0f);
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  ImGui::InvisibleButton("##sprite_pivots", ImVec2(width, height));
  const bool hovered = ImGui::IsItemHovered();
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(origin, {origin.x + width, origin.y + height}, IM_COL32(30, 33, 40, 255));

  auto ref = split_atlas_reference(path);
  atlas_asset* atlas = nullptr;
  asset_ptr held;
  if (ref && gs.asset_manager) {
    try {
      held = gs.asset_manager->load(ref->first, "AtlasAsset"_key);
      atlas = dynamic_cast<atlas_asset*>(held.get());
    } catch (const std::exception&) {
    }
  }
  std::optional<atlas_image_entry> entry;
  if (atlas && atlas->state() == "loaded"_key)
    entry = atlas->find_image(ref->second);
  if (!entry || entry->pixel_size.x <= 0 || entry->pixel_size.y <= 0) {
    const char* hint = "Loading the image...";
    const ImVec2 size = ImGui::CalcTextSize(hint);
    dl->AddText({origin.x + (width - size.x) * 0.5f, origin.y + (height - size.y) * 0.5f}, kText, hint);
    return;
  }

  pivot_editor_state& state = state_of(node);
  std::vector<sprite_handle> handles = handles_of(*entry);
  // A committed edit shows until the rebaked atlas has it (or times out).
  if (state.pending) {
    bool arrived = false;
    for (const auto& h : handles)
      if (same_handle(h, *state.pending))
        arrived = std::abs(h.px.x - state.pending_value.x) < 0.01f && std::abs(h.px.y - state.pending_value.y) < 0.01f;
    if (arrived || --state.pending_frames <= 0)
      state.pending.reset();
  }
  for (auto& h : handles) {
    if (state.drag && same_handle(h, *state.drag))
      h.px = state.value;
    else if (state.pending && same_handle(h, *state.pending))
      h.px = state.pending_value;
  }
  // The collider as currently shown (moved by a drag of one of its handles).
  std::optional<atlas_collider> collider = entry->collider;
  if (collider) {
    for (const auto& h : handles) {
      if (h.what == sprite_handle::kind::box_min || h.what == sprite_handle::kind::box_max) {
        const vec2 a = h.what == sprite_handle::kind::box_min ? h.px : collider->box.min;
        const vec2 b = h.what == sprite_handle::kind::box_max ? h.px : collider->box.max;
        collider->box = rect{a, b};
      } else if (h.what == sprite_handle::kind::circle_centre) {
        collider->centre = h.px;
      }
    }
    for (const auto& h : handles)
      if (h.what == sprite_handle::kind::circle_radius &&
          ((state.drag && same_handle(h, *state.drag)) || (state.pending && same_handle(h, *state.pending))))
        collider->radius = std::hypot(h.px.x - collider->centre.x, h.px.y - collider->centre.y);
    if (collider->shape == atlas_collider::kind::Circle)
      for (auto& h : handles)
        if (h.what == sprite_handle::kind::circle_radius && !(state.drag && same_handle(h, *state.drag)))
          h.px = {collider->centre.x + collider->radius, collider->centre.y};
  }

  // Fit the image and every handle, with a margin.
  const vec2 img = entry->pixel_size;
  vec2 lo{0, 0}, hi = img;
  for (const auto& h : handles) {
    lo = {std::min(lo.x, h.px.x), std::min(lo.y, h.px.y)};
    hi = {std::max(hi.x, h.px.x), std::max(hi.y, h.px.y)};
  }
  if (collider && collider->shape == atlas_collider::kind::Circle) {
    lo = {std::min(lo.x, collider->centre.x - collider->radius), std::min(lo.y, collider->centre.y - collider->radius)};
    hi = {std::max(hi.x, collider->centre.x + collider->radius), std::max(hi.y, collider->centre.y + collider->radius)};
  }
  const float margin = 16.0f;
  const float span_x = std::max(hi.x - lo.x, 1.0f), span_y = std::max(hi.y - lo.y, 1.0f);
  float scale = std::min((width - 2 * margin) / span_x, (height - 2 * margin) / span_y);
  scale = std::max(scale, 0.05f);
  vec2 offset{origin.x + (width - span_x * scale) * 0.5f - lo.x * scale,
      origin.y + (height - span_y * scale) * 0.5f - lo.y * scale};
  if (state.drag) {
    scale = state.scale;
    offset = state.offset;
  } else {
    state.scale = scale;
    state.offset = offset;
  }
  auto to_screen = [&](vec2 p) { return ImVec2{offset.x + p.x * scale, offset.y + p.y * scale}; };
  auto to_image = [&](ImVec2 p) { return vec2{(p.x - offset.x) / scale, (p.y - offset.y) / scale}; };

  dl->PushClipRect(origin, {origin.x + width, origin.y + height}, true);
  // Checkerboard under the image, then the image and its bounds.
  const ImVec2 a = to_screen({0, 0}), b = to_screen(img);
  const float cell = 8.0f;
  for (float y = a.y; y < b.y; y += cell)
    for (float x = a.x; x < b.x; x += cell) {
      const bool odd = (static_cast<int>((x - a.x) / cell) + static_cast<int>((y - a.y) / cell)) & 1;
      dl->AddRectFilled({x, y}, {std::min(x + cell, b.x), std::min(y + cell, b.y)}, odd ? kChecker1 : kChecker0);
    }
  if (ImTextureID tex = atlas_albedo_page_texture(r, *atlas, ref->first, entry->page, s))
    dl->AddImage(tex, a, b, {entry->uv.min.x, entry->uv.min.y}, {entry->uv.max.x, entry->uv.max.y});
  dl->AddRect(a, b, kBounds);

  if (collider) {
    if (collider->shape == atlas_collider::kind::Box) {
      const vec2 mn{std::min(collider->box.min.x, collider->box.max.x), std::min(collider->box.min.y, collider->box.max.y)};
      const vec2 mx{std::max(collider->box.min.x, collider->box.max.x), std::max(collider->box.min.y, collider->box.max.y)};
      dl->AddRectFilled(to_screen(mn), to_screen(mx), IM_COL32(90, 220, 110, 40));
      dl->AddRect(to_screen(mn), to_screen(mx), kCollider, 0.0f, 0, 1.5f);
    } else {
      dl->AddCircleFilled(to_screen(collider->centre), collider->radius * scale, IM_COL32(90, 220, 110, 40), 32);
      dl->AddCircle(to_screen(collider->centre), collider->radius * scale, kCollider, 32, 1.5f);
    }
  }

  const std::set<std::string> inherited = split_lines(node.get_as<std::string>("inherited"_key, std::string{}));
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  const sprite_handle* hot = nullptr;
  float hot_dist = kHitRadius * kHitRadius;
  for (const auto& h : handles) {
    const ImVec2 p = to_screen(h.px);
    const float d = (p.x - mouse.x) * (p.x - mouse.x) + (p.y - mouse.y) * (p.y - mouse.y);
    if (d <= hot_dist) {
      hot_dist = d;
      hot = &h;
    }
  }
  for (const auto& h : handles) {
    const ImVec2 p = to_screen(h.px);
    const bool lit = (hot == &h && hovered) || (state.drag && same_handle(h, *state.drag));
    switch (h.what) {
    case sprite_handle::kind::ground:
      dl->AddLine({p.x - 7, p.y}, {p.x + 7, p.y}, kGround, lit ? 3.0f : 2.0f);
      dl->AddLine({p.x, p.y - 7}, {p.x, p.y + 7}, kGround, lit ? 3.0f : 2.0f);
      break;
    case sprite_handle::kind::point: {
      const float radius = lit ? kHandleRadius + 2 : kHandleRadius;
      if (inherited.count(h.name))
        dl->AddCircle(p, radius, kPoint, 16, 2.0f);
      else
        dl->AddCircleFilled(p, radius, kPoint);
      dl->AddText({p.x + 8, p.y - 8}, kText, h.name.c_str());
      break;
    }
    default:
      dl->AddRectFilled({p.x - 4, p.y - 4}, {p.x + 4, p.y + 4}, lit ? IM_COL32(255, 255, 255, 255) : kCollider);
      break;
    }
  }
  dl->PopClipRect();

  // Drag: begin on a handle, follow the mouse, commit on release.
  const bool fine = ImGui::GetIO().KeyShift;
  auto snap = [&](vec2 p) {
    const float step = fine ? 4.0f : 1.0f;
    return vec2{std::round(p.x * step) / step, std::round(p.y * step) / step};
  };
  if (state.drag) {
    state.value = snap(to_image(mouse));
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      const sprite_handle handle = *state.drag;
      state.drag.reset();
      vec2 start{0, 0};
      for (const auto& h : handles_of(*entry))
        if (same_handle(h, handle))
          start = h.px;
      if ((state.value.x != start.x || state.value.y != start.y) &&
          commit_sprite_handle(gs, path, handle, state.value, entry->collider)) {
        state.pending = handle;
        state.pending_value = state.value;
        state.pending_frames = kPendingFrames;
      }
    }
  } else if (hovered && hot && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    state.drag = *hot;
    state.value = hot->px;
  }
  if (hovered && (hot || state.drag)) {
    const sprite_handle& shown = state.drag ? *state.drag : *hot;
    const vec2 at = state.drag ? state.value : hot->px;
    ImGui::SetTooltip("%s: %.2f, %.2f px", handle_label(shown).c_str(), at.x, at.y);
  }
}

} // namespace bdg::genie
