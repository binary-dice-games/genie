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
constexpr ImU32 kChecker0 = IM_COL32(58, 62, 72, 255);
constexpr ImU32 kChecker1 = IM_COL32(70, 75, 86, 255);
constexpr ImU32 kBounds = IM_COL32(200, 205, 215, 160);
constexpr ImU32 kGround = IM_COL32(240, 150, 60, 255);
constexpr ImU32 kPoint = IM_COL32(80, 210, 240, 255);
constexpr ImU32 kCollider = IM_COL32(90, 220, 110, 255);
constexpr ImU32 kOccluder = IM_COL32(245, 205, 70, 255);
constexpr ImU32 kText = IM_COL32(220, 224, 232, 255);

/// @brief Per-node drag state (never serialized).
class pivot_editor_state : public bison::userdata {
 public:
  std::optional<sprite_handle> drag;   ///< The handle being dragged.
  vec2 value{0, 0};                    ///< Its current position.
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
  if (entry.occluder) {
    const atlas_collider& c = *entry.occluder;
    if (c.shape == atlas_collider::kind::Box) {
      out.push_back({sprite_handle::kind::occluder_min, {}, c.box.min});
      out.push_back({sprite_handle::kind::occluder_max, {}, c.box.max});
    } else {
      out.push_back({sprite_handle::kind::occluder_centre, {}, c.centre});
      out.push_back({sprite_handle::kind::occluder_radius, {}, {c.centre.x + c.radius, c.centre.y}});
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
  case sprite_handle::kind::occluder_min:
  case sprite_handle::kind::occluder_max:
    return "occluder corner";
  case sprite_handle::kind::occluder_centre:
    return "occluder centre";
  case sprite_handle::kind::occluder_radius:
    return "occluder radius";
  }
  return {};
}


/// @brief The handle kinds of one editable shape (collider or occluder).
struct shape_kinds {
  sprite_handle::kind min, max, centre, radius;
};
constexpr shape_kinds kColliderKinds{sprite_handle::kind::box_min, sprite_handle::kind::box_max,
    sprite_handle::kind::circle_centre, sprite_handle::kind::circle_radius};
constexpr shape_kinds kOccluderKinds{sprite_handle::kind::occluder_min, sprite_handle::kind::occluder_max,
    sprite_handle::kind::occluder_centre, sprite_handle::kind::occluder_radius};

bool is_kind_of(const shape_kinds& k, sprite_handle::kind what) {
  return what == k.min || what == k.max || what == k.centre || what == k.radius;
}

/// @brief @p shape as shown while one of its handles is dragged: the handles
///        in @p handles carry the live positions.
std::optional<atlas_collider> shown_shape(std::optional<atlas_collider> shape, std::vector<sprite_handle>& handles,
    const shape_kinds& k, const std::optional<sprite_handle>& drag) {
  if (!shape)
    return shape;
  for (const auto& h : handles) {
    if (h.what == k.min || h.what == k.max) {
      const vec2 a = h.what == k.min ? h.px : shape->box.min;
      const vec2 b = h.what == k.max ? h.px : shape->box.max;
      shape->box = rect{a, b};
    } else if (h.what == k.centre) {
      shape->centre = h.px;
    }
  }
  for (const auto& h : handles)
    if (h.what == k.radius && drag && same_handle(h, *drag))
      shape->radius = std::hypot(h.px.x - shape->centre.x, h.px.y - shape->centre.y);
  if (shape->shape == atlas_collider::kind::Circle)
    for (auto& h : handles)
      if (h.what == k.radius && !(drag && same_handle(h, *drag)))
        h.px = {shape->centre.x + shape->radius, shape->centre.y};
  return shape;
}

/// @brief Draws @p shape (a translucent fill and an outline) in @p colour.
template <typename ToScreen>
void draw_shape(ImDrawList* dl, const atlas_collider& shape, ImU32 colour, float scale, const ToScreen& to_screen) {
  const ImU32 fill = (colour & 0x00FFFFFFu) | (40u << 24);
  if (shape.shape == atlas_collider::kind::Box) {
    const vec2 mn{std::min(shape.box.min.x, shape.box.max.x), std::min(shape.box.min.y, shape.box.max.y)};
    const vec2 mx{std::max(shape.box.min.x, shape.box.max.x), std::max(shape.box.min.y, shape.box.max.y)};
    dl->AddRectFilled(to_screen(mn), to_screen(mx), fill);
    dl->AddRect(to_screen(mn), to_screen(mx), colour, 0.0f, 0, 1.5f);
  } else {
    dl->AddCircleFilled(to_screen(shape.centre), shape.radius * scale, fill, 32);
    dl->AddCircle(to_screen(shape.centre), shape.radius * scale, colour, 32, 1.5f);
  }
}

/// @brief @p shape after dragging handle @p what to @p px; nullopt when that
///        would leave it empty.
std::optional<atlas_collider> dragged_shape(
    atlas_collider c, const shape_kinds& k, sprite_handle::kind what, vec2 px) {
  if (what == k.min || what == k.max) {
    const vec2 other = what == k.min ? c.box.max : c.box.min;
    c.box = rect{{std::min(px.x, other.x), std::min(px.y, other.y)}, {std::max(px.x, other.x), std::max(px.y, other.y)}};
    if (c.box.max.x - c.box.min.x <= 0.0f || c.box.max.y - c.box.min.y <= 0.0f)
      return std::nullopt;
  } else if (what == k.centre) {
    c.centre = px;
  } else {
    c.radius = std::hypot(px.x - c.centre.x, px.y - c.centre.y);
    if (c.radius <= 0.0f)
      return std::nullopt;
  }
  return c;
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

std::optional<atlas_collider> dragged_sprite_shape(const atlas_collider& shape, sprite_handle::kind what, vec2 px) {
  return dragged_shape(shape, is_kind_of(kOccluderKinds, what) ? kOccluderKinds : kColliderKinds, what, px);
}

bool commit_sprite_handle(context& ctx, const std::string& path, const sprite_handle& handle, vec2 px,
    const std::optional<atlas_collider>& collider, const std::optional<atlas_collider>& occluder) {
  if (!ctx.editor_manager)
    return false;
  std::string setting;
  std::function<bool(nlohmann::ordered_json&, const std::string&)> mutate;
  if (handle.what == sprite_handle::kind::ground || handle.what == sprite_handle::kind::point) {
    setting = handle.what == sprite_handle::kind::ground ? "pivot" : "pivot \"" + handle.name + "\"";
    mutate = [&](nlohmann::ordered_json& meta, const std::string& image) {
      sprite_meta::set_pivot(meta, image, handle.what == sprite_handle::kind::ground ? std::string{} : handle.name, px);
      return true;
    };
  } else {
    const bool for_occluder = is_kind_of(kOccluderKinds, handle.what);
    const auto& current = for_occluder ? occluder : collider;
    if (!current)
      return false;
    const auto moved = dragged_shape(*current, for_occluder ? kOccluderKinds : kColliderKinds, handle.what, px);
    if (!moved)
      return false;
    setting = for_occluder ? "occluder" : "collider";
    mutate = [moved, for_occluder](nlohmann::ordered_json& meta, const std::string& image) {
      if (for_occluder)
        sprite_meta::set_occluder(meta, image, moved);
      else
        sprite_meta::set_collider(meta, image, moved);
      return true;
    };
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

  // Edits not rebaked yet show from the .meta.
  entry = current_sprite_entry(gs, path, *entry);

  pivot_editor_state& state = state_of(node);
  std::vector<sprite_handle> handles = handles_of(*entry);
  for (auto& h : handles)
    if (state.drag && same_handle(h, *state.drag))
      h.px = state.value;
  // The collider and occluder as currently shown (moved by a drag of one of their handles).
  const std::optional<atlas_collider> collider = shown_shape(entry->collider, handles, kColliderKinds, state.drag);
  const std::optional<atlas_collider> occluder = shown_shape(entry->occluder, handles, kOccluderKinds, state.drag);

  // Fit the image and every handle, with a margin.
  const vec2 img = entry->pixel_size;
  vec2 lo{0, 0}, hi = img;
  for (const auto& h : handles) {
    lo = {std::min(lo.x, h.px.x), std::min(lo.y, h.px.y)};
    hi = {std::max(hi.x, h.px.x), std::max(hi.y, h.px.y)};
  }
  for (const auto* shape : {&collider, &occluder})
    if (*shape && (*shape)->shape == atlas_collider::kind::Circle) {
      lo = {std::min(lo.x, (*shape)->centre.x - (*shape)->radius), std::min(lo.y, (*shape)->centre.y - (*shape)->radius)};
      hi = {std::max(hi.x, (*shape)->centre.x + (*shape)->radius), std::max(hi.y, (*shape)->centre.y + (*shape)->radius)};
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

  if (collider)
    draw_shape(dl, *collider, kCollider, scale, to_screen);
  if (occluder)
    draw_shape(dl, *occluder, kOccluder, scale, to_screen);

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
      dl->AddRectFilled({p.x - 4, p.y - 4}, {p.x + 4, p.y + 4},
          lit ? IM_COL32(255, 255, 255, 255) : is_kind_of(kOccluderKinds, h.what) ? kOccluder : kCollider);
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
      if (state.value.x != start.x || state.value.y != start.y)
        commit_sprite_handle(gs, path, handle, state.value, entry->collider, entry->occluder);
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
