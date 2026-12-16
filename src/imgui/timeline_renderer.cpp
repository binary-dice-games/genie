// MIT License © 2026 Binary Dice Games
/// @file timeline_renderer.cpp
#include "src/imgui/timeline_renderer.hpp"
#include "src/imgui/ui_scale.hpp"

#include "src/animation/animation_binding.hpp"
#include "src/bison/bison_object.hpp"
#include "src/editor/animation_session.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/object.hpp"
#include "src/server/genie_context.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;
using namespace timeline_metrics;

namespace {

constexpr float kKeyRadius = 5.0f;
constexpr float kMinHeight = 160.0f; // However small the panel is.
constexpr const char* kInterpNames[] = {"Step", "Linear", "Ease In", "Ease Out", "Ease In-Out", "Bezier"};

constexpr ImU32 kBackground = IM_COL32(38, 43, 56, 255);
constexpr ImU32 kHeader = IM_COL32(32, 36, 47, 255);
constexpr ImU32 kDuration = IM_COL32(72, 77, 90, 255);
constexpr ImU32 kGroupRow = IM_COL32(48, 55, 72, 255);
constexpr ImU32 kGridLine = IM_COL32(62, 68, 84, 255);
constexpr ImU32 kText = IM_COL32(214, 218, 226, 255);
constexpr ImU32 kDimText = IM_COL32(150, 156, 170, 255);
constexpr ImU32 kWarning = IM_COL32(235, 170, 80, 255);
constexpr ImU32 kKey = IM_COL32(232, 160, 120, 255);
constexpr ImU32 kSummaryKey = IM_COL32(230, 232, 238, 255);
constexpr ImU32 kSelected = IM_COL32(255, 214, 70, 255);
constexpr ImU32 kPlayhead = IM_COL32(100, 160, 240, 255);
constexpr ImU32 kRecordHead = IM_COL32(235, 80, 80, 255);

class timeline_state : public bison::userdata {
 public:
  enum class drag_t { none, scrub, keys, box };
  drag_t drag = drag_t::none;
  float frame_width = kDefaultFrameWidth;
  float scroll = 0.0f;   ///< Frames hidden on the left.
  float scroll_y = 0.0f; ///< Pixels of rows hidden at the top.
  ImVec2 start{};
  int32_t delta = 0; ///< Frames the dragged keys are shown shifted by.
  std::set<std::string> collapsed;
  /// What the open track popup applies to.
  std::set<key_ref> track_keys;
};

timeline_state& state_of(const wish::ui_element& node) {
  auto state = std::dynamic_pointer_cast<timeline_state>(node.getUserdata());
  if (!state) {
    state = std::make_shared<timeline_state>();
    const_cast<wish::ui_element&>(node).setUserdata(state);
  }
  return *state;
}

/// A diamond on screen and the keys it stands for.
struct drawn_key {
  std::vector<key_ref> refs;
  float x = 0.0f;
  float y = 0.0f;
  ImU32 color = kKey;
};

struct row {
  enum class kind { summary, group, track } what = kind::summary;
  const anim_group* group = nullptr;
  const anim_track* track = nullptr;
  std::string label;
  bool missing = false;
  bool open = true;
};

std::string group_label(const anim_group& group, const std::string& root_name) {
  std::string path;
  for (const std::string& name : group.target)
    path += (path.empty() ? "" : "/") + name;
  if (path.empty())
    path = root_name;
  return path + " : " + (group.component.empty() ? std::string{"Object"} : group.component);
}

void draw_diamond(ImDrawList* dl, float x, float y, ImU32 color) {
  const float r = kKeyRadius * ui_scale();
  dl->AddQuadFilled({x, y - r}, {x + r, y}, {x, y + r}, {x - r, y}, color);
}

void draw_trash(ImDrawList* dl, ImVec2 c, ImU32 color) {
  const float u = ui_scale();
  dl->AddLine({c.x - 5 * u, c.y - 4 * u}, {c.x + 5 * u, c.y - 4 * u}, color, 1.5f * u);
  dl->AddLine({c.x - 2 * u, c.y - 6 * u}, {c.x + 2 * u, c.y - 6 * u}, color, 1.5f * u);
  dl->AddRect({c.x - 4 * u, c.y - 3 * u}, {c.x + 4 * u, c.y + 6 * u}, color, 1.0f, 0, 1.5f * u);
}

void draw_curve_glyph(ImDrawList* dl, ImVec2 c, anim_interp interp, ImU32 color) {
  const float u = ui_scale();
  const ImVec2 a{c.x - 6 * u, c.y + 4 * u}, b{c.x + 6 * u, c.y - 4 * u};
  if (interp == anim_interp::Step) {
    dl->AddLine(a, {b.x, a.y}, color, 1.5f * u);
    dl->AddLine({b.x, a.y}, b, color, 1.5f * u);
  } else if (interp == anim_interp::Linear) {
    dl->AddLine(a, b, color, 1.5f * u);
  } else {
    const float in = interp == anim_interp::EaseOut ? 0.0f : 7.0f * u;
    const float out = interp == anim_interp::EaseIn ? 0.0f : 7.0f * u;
    dl->AddBezierCubic(a, {a.x + in, a.y}, {b.x - out, b.y}, b, color, 1.5f * u);
  }
}

/// @brief Collect @p track's keys by frame.
void collect_keys(const anim_group& group, const anim_track& track, std::map<int32_t, std::vector<key_ref>>& out) {
  for (const anim_key& key : track.keys)
    out[key.frame].push_back({group.target, group.component, track.field, key.frame});
}

} // namespace

void register_timeline_element() {
  auto proto = dynamic_ptr{"Timeline"_rkey, {}};
  proto->addField("height"_rkey, field{-1.0f, attr<DisplayName>("Height"), attr<Category>("Layout")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Timeline"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("The Animation panel's keyframe timeline."));
  dynamic::addClass("wish"_key, std::move(proto), "Element"_key,
      dynamic::make_factory<wish::ui_element>("wish"_key, "Timeline"_key));
}

void render_timeline(wish::imgui_renderer&, const wish::ui_element& node, const wish::context& s) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  const ImVec2 avail = ImGui::GetContentRegionAvail();
  // The metrics follow the UI scale, and never clip the font.
  const float u = ui_scale();
  const float line = ImGui::GetTextLineHeight();
  const float kTreeWidth = timeline_metrics::kTreeWidth * u;
  const float kActionsWidth = timeline_metrics::kActionsWidth * u;
  const float kRulerHeight = std::max(timeline_metrics::kRulerHeight * u, line + 8.0f);
  const float kRowHeight = std::max(timeline_metrics::kRowHeight * u, line + 4.0f);
  const float kFooterHeight = std::max(timeline_metrics::kFooterHeight * u, line + 10.0f);
  const float kFrameZeroInset = timeline_metrics::kFrameZeroInset * u;
  const float kTextTop = (kRowHeight - line) * 0.5f;
  const float width = std::max(avail.x, kTreeWidth + kActionsWidth + 120.0f * u);
  const float height = std::max(avail.y, kMinHeight * u);
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const ImVec2 corner{origin.x + width, origin.y + height};
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(origin, {corner.x, corner.y - kFooterHeight}, kBackground);

  animation_session* session = gs.animation_session.get();
  const auto content = session ? session->data(gs) : nullptr;
  const anim_clip* clip = content ? content->find(session->clip()) : nullptr;
  if (!clip) {
    ImGui::Dummy(ImVec2(width, height));
    const char* hint = session && session->active() ? "This asset has no animation: add one with +."
                                                    : "Select an object with an Animation Component and an asset.";
    const ImVec2 size = ImGui::CalcTextSize(hint);
    dl->AddText({origin.x + (width - size.x) * 0.5f, origin.y + (height - size.y) * 0.5f}, kDimText, hint);
    return;
  }

  timeline_state& state = state_of(node);
  ImGuiIO& io = ImGui::GetIO();
  const float left = origin.x + kTreeWidth;
  const float right = corner.x - kActionsWidth;
  const float body_top = origin.y + kRulerHeight;
  const float body_bottom = corner.y - kFooterHeight;
  const ImVec2 mouse = io.MousePos;

  // The footer and "+ Add Track" are real widgets; the rest is one
  // hit-tested button that lets them take their own clicks.
  ImGui::SetNextItemAllowOverlap();
  ImGui::InvisibleButton("##timeline", ImVec2(width, height - kFooterHeight));
  const bool over_add = mouse.x < left && mouse.y < body_top;
  const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem |
                                            ImGuiHoveredFlags_AllowWhenOverlappedByItem) &&
                       !over_add;

  // ── Rows ──
  object* root = resolve_object(gs, session->root());
  const std::string root_name = root ? root->get_as<std::string>("name"_key, std::string{}) : std::string{};
  std::vector<row> rows{{row::kind::summary, nullptr, nullptr, "Summary"}};
  for (const anim_group& group : clip->groups) {
    const std::string label = group_label(group, root_name);
    const bool missing = root && !find_by_path(*root, group.target);
    const bool open = !state.collapsed.count(label);
    rows.push_back({row::kind::group, &group, nullptr, label, missing, open});
    if (open)
      for (const anim_track& track : group.tracks)
        rows.push_back({row::kind::track, &group, &track, track.field, missing});
  }
  const float rows_height = static_cast<float>(rows.size()) * kRowHeight;

  if (hovered && io.MouseWheel != 0.0f) {
    if (io.KeyCtrl)
      state.frame_width = std::clamp(state.frame_width * std::pow(1.15f, io.MouseWheel), 1.0f, 60.0f);
    else if (io.KeyShift)
      state.scroll = std::max(state.scroll - io.MouseWheel * 5.0f, 0.0f);
    else
      state.scroll_y -= io.MouseWheel * kRowHeight * 3.0f;
  }
  state.scroll_y = std::clamp(state.scroll_y, 0.0f, std::max(rows_height - (body_bottom - body_top), 0.0f));

  auto x_of = [&](int32_t frame) {
    return left + kFrameZeroInset + (static_cast<float>(frame) - state.scroll) * state.frame_width;
  };
  auto frame_at = [&](float x) {
    return static_cast<int32_t>(std::lround((x - left - kFrameZeroInset) / state.frame_width + state.scroll));
  };

  // ── Ruler ──
  dl->AddRectFilled(origin, {corner.x, body_top}, kHeader);
  dl->PushClipRect({left, origin.y}, {right, body_bottom}, true);
  dl->AddRectFilled({x_of(0), origin.y + 2.0f}, {x_of(clip->duration), body_top - 2.0f}, kDuration);
  int32_t step = 1;
  for (int32_t candidate : {1, 5, 10, 25, 50, 100, 500, 1000}) {
    step = candidate;
    if (static_cast<float>(candidate) * state.frame_width >= 40.0f * u)
      break;
  }
  const int32_t first = std::max(static_cast<int32_t>(state.scroll) / step * step, 0);
  for (int32_t f = first; x_of(f) < right; f += step) {
    dl->AddLine({x_of(f), origin.y + 4.0f}, {x_of(f), body_bottom}, kGridLine);
    dl->AddText({x_of(f) + 3.0f, origin.y + (kRulerHeight - line) * 0.5f}, f <= clip->duration ? kText : kDimText, std::to_string(f).c_str());
  }
  dl->PopClipRect();

  // ── Tree, lanes and keys ──
  std::vector<drawn_key> keys;
  bool consumed = false; // a tree or track button took this click
  const bool clicked = hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  dl->PushClipRect({origin.x, body_top}, {corner.x, body_bottom}, true);
  float y = body_top - state.scroll_y;
  for (size_t i = 0; i < rows.size(); ++i, y += kRowHeight) {
    const row& item = rows[i];
    const float mid = y + kRowHeight * 0.5f;
    const bool row_clicked =
        clicked && mouse.y >= std::max(y, body_top) && mouse.y < std::min(y + kRowHeight, body_bottom);
    if (item.what == row::kind::group)
      dl->AddRectFilled({origin.x, y}, {corner.x, y + kRowHeight}, kGroupRow);
    dl->AddLine({origin.x, y + kRowHeight}, {corner.x, y + kRowHeight}, kGridLine);

    std::map<int32_t, std::vector<key_ref>> frames;
    ImU32 color = kKey;
    float text_x = origin.x + 8.0f * u;
    if (item.what == row::kind::summary) {
      color = kSummaryKey;
      for (const anim_group& group : clip->groups)
        for (const anim_track& track : group.tracks)
          collect_keys(group, track, frames);
    } else if (item.what == row::kind::group) {
      for (const anim_track& track : item.group->tracks)
        collect_keys(*item.group, track, frames);
      // Disclosure triangle.
      const ImVec2 c{origin.x + 10.0f * u, mid};
      if (item.open)
        dl->AddTriangleFilled({c.x - 4 * u, c.y - 2 * u}, {c.x + 4 * u, c.y - 2 * u}, {c.x, c.y + 3 * u}, kText);
      else
        dl->AddTriangleFilled({c.x - 2 * u, c.y - 4 * u}, {c.x + 3 * u, c.y}, {c.x - 2 * u, c.y + 4 * u}, kText);
      if (row_clicked && mouse.x < left) {
        if (!state.collapsed.erase(item.label))
          state.collapsed.insert(item.label);
        consumed = true;
      }
      text_x = origin.x + 20.0f * u;
    } else {
      collect_keys(*item.group, *item.track, frames);
      text_x = origin.x + 34.0f * u;
      draw_diamond(dl, origin.x + 24.0f * u, mid, kKey);
    }
    dl->PushClipRect({origin.x, std::max(y, body_top)}, {left - 4.0f, std::min(y + kRowHeight, body_bottom)}, true);
    dl->AddText({text_x, y + kTextTop}, item.missing ? kWarning : kText, item.label.c_str());
    dl->PopClipRect();

    for (const auto& [frame, refs] : frames)
      keys.push_back({refs, x_of(frame), mid, color});

    // Right column: interpolation and delete, or relink for a lost group.
    if (item.what == row::kind::track) {
      const ImVec2 curve_at{right + 16.0f * u, mid};
      const ImVec2 trash_at{right + 40.0f * u, mid};
      const bool over_curve = std::abs(mouse.x - curve_at.x) <= 11.0f * u;
      const bool over_trash = std::abs(mouse.x - trash_at.x) <= 11.0f * u;
      const anim_interp interp = item.track->keys.empty() ? anim_interp::Linear : item.track->keys.front().interp;
      draw_curve_glyph(dl, curve_at, interp, over_curve ? kText : kDimText);
      draw_trash(dl, trash_at, kDimText);
      if (row_clicked && over_trash) {
        const anim_group group = *item.group;
        const std::string field_name = item.track->field;
        const std::string clip_name = clip->name;
        dl->PopClipRect();
        session->edit(gs, "Delete Track", [&](animation_data& data) {
          return data.remove_track(clip_name, group.target, group.component, field_name);
        });
        return; // the clip just changed under us
      }
      if (row_clicked && over_curve) {
        consumed = true;
        state.track_keys.clear();
        for (const anim_key& key : item.track->keys)
          state.track_keys.insert({item.group->target, item.group->component, item.track->field, key.frame});
        ImGui::OpenPopup("##track_interp");
      }
    } else if (item.what == row::kind::group && item.missing) {
      dl->AddText({right + 4.0f * u, y + kTextTop}, kWarning, "relink");
      if (row_clicked && mouse.x >= right) {
        consumed = true;
        const auto selection = gs.editor_manager ? gs.editor_manager->current_selection() : std::nullopt;
        const std::vector<std::string> target = item.group->target;
        const std::string component_name = item.group->component;
        dl->PopClipRect();
        if (selection)
          session->retarget(gs, target, component_name, selection->object_id);
        return;
      }
    }
  }
  dl->PopClipRect();

  // ── Interaction ──
  if (state.drag == timeline_state::drag_t::none && !consumed && hovered) {
    const drawn_key* hit = nullptr;
    for (const drawn_key& k : keys)
      if (std::abs(k.x - mouse.x) <= (kKeyRadius + 1.0f) * u && std::abs(k.y - mouse.y) < kRowHeight * 0.5f &&
          mouse.y >= body_top && mouse.x >= left && mouse.x < right)
        hit = &k;
    auto all_selected = [&](const drawn_key& k) {
      return std::all_of(k.refs.begin(), k.refs.end(),
          [&](const key_ref& ref) { return session->selected_keys().count(ref) != 0; });
    };
    if (clicked) {
      state.start = mouse;
      state.delta = 0;
      if (hit) {
        auto selected = session->selected_keys();
        const bool was = all_selected(*hit);
        if (io.KeyCtrl) {
          for (const key_ref& ref : hit->refs)
            if (was)
              selected.erase(ref);
            else
              selected.insert(ref);
        } else if (!was) {
          selected = {hit->refs.begin(), hit->refs.end()};
        }
        state.drag = io.KeyCtrl && was ? timeline_state::drag_t::none : timeline_state::drag_t::keys;
        session->select_keys(std::move(selected));
      } else if (io.KeyShift) {
        state.drag = timeline_state::drag_t::box;
      } else if (mouse.x >= left && mouse.x < right) {
        state.drag = timeline_state::drag_t::scrub;
      }
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && mouse.x >= left && mouse.x < right) {
      if (hit && !all_selected(*hit))
        session->select_keys({hit->refs.begin(), hit->refs.end()});
      ImGui::OpenPopup("##keys");
    }
  }

  const bool released = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
  if (state.drag == timeline_state::drag_t::scrub) {
    const int32_t frame = std::clamp(frame_at(mouse.x), 0, clip->duration);
    if (frame != session->frame() || ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      session->set_playing(gs, false);
      session->set_frame(gs, frame);
    }
  } else if (state.drag == timeline_state::drag_t::keys) {
    state.delta = static_cast<int32_t>(std::lround((mouse.x - state.start.x) / state.frame_width));
  }
  // Keep the panel's frame field in step with scrubbing and playback.
  if (const std::string path = node.get_as<std::string>("__path__"_key, std::string{}); !path.empty()) {
    auto it = gs.ui_objects.find(path.substr(0, path.rfind('.')) + ".toolbar.frame");
    if (it != gs.ui_objects.end() && it->second)
      (*it->second)["value"_key] = session->frame();
  }

  // ── Diamonds and playhead ──
  dl->PushClipRect({left, body_top}, {right, body_bottom}, true);
  for (const drawn_key& k : keys) {
    const bool selected = std::any_of(k.refs.begin(), k.refs.end(),
        [&](const key_ref& ref) { return session->selected_keys().count(ref) != 0; });
    const float shift = selected && state.drag == timeline_state::drag_t::keys
                            ? static_cast<float>(state.delta) * state.frame_width
                            : 0.0f;
    draw_diamond(dl, k.x + shift, k.y, selected ? kSelected : k.color);
  }
  const ImVec2 lo{std::min(state.start.x, mouse.x), std::min(state.start.y, mouse.y)};
  const ImVec2 hi{std::max(state.start.x, mouse.x), std::max(state.start.y, mouse.y)};
  if (state.drag == timeline_state::drag_t::box)
    dl->AddRect(lo, hi, kSelected);
  dl->PopClipRect();
  const float head = x_of(session->frame());
  if (head >= left && head < right) {
    const ImU32 color = session->recording() ? kRecordHead : kPlayhead;
    dl->AddLine({head, origin.y + 4.0f}, {head, body_bottom}, color, 2.0f);
    dl->AddTriangleFilled({head - 5 * u, origin.y + 2}, {head + 5 * u, origin.y + 2}, {head, origin.y + 9 * u}, color);
  }
  dl->AddLine({left, origin.y}, {left, body_bottom}, kGridLine);
  dl->AddLine({right, origin.y}, {right, body_bottom}, kGridLine);
  if (session->recording())
    dl->AddRect(origin, {corner.x, body_bottom}, kRecordHead);

  if (state.drag != timeline_state::drag_t::none && released) {
    const auto drag = state.drag;
    state.drag = timeline_state::drag_t::none;
    if (drag == timeline_state::drag_t::keys) {
      session->move_selected(gs, state.delta);
    } else if (drag == timeline_state::drag_t::box) {
      std::set<key_ref> selected;
      for (const drawn_key& k : keys)
        if (k.x >= lo.x && k.x <= hi.x && k.y >= lo.y && k.y <= hi.y)
          selected.insert(k.refs.begin(), k.refs.end());
      session->select_keys(std::move(selected));
    }
  }

  // ── Add Track (top left) ──
  ImGui::SetCursorScreenPos({origin.x + 4.0f, origin.y + 3.0f});
  if (ImGui::SmallButton("+ Add Track"))
    ImGui::OpenPopup("##add_track");

  // ── Footer: frame scroll and zoom ──
  // Thin sliders, clear of the frame above.
  ImGui::SetCursorScreenPos({left, body_bottom + (kFooterHeight - line) * 0.5f});
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, 0.0f));
  const float scroll_width = std::max(right - left - 180.0f * u, 60.0f);
  const float visible = (right - left) / state.frame_width;
  const float length = static_cast<float>(std::max(clip->duration, 1));
  // The grab covers the visible share, like a scrollbar's.
  ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, std::max(scroll_width * visible / (visible + length), 12.0f * u));
  ImGui::SetNextItemWidth(scroll_width);
  ImGui::SliderFloat("##scroll", &state.scroll, 0.0f, length, "");
  ImGui::PopStyleVar();
  ImGui::SameLine();
  ImGui::TextUnformatted("Zoom");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(120.0f * u);
  ImGui::SliderFloat("##zoom", &state.frame_width, 1.0f, 60.0f, "", ImGuiSliderFlags_Logarithmic);
  ImGui::PopStyleVar();

  // ── Popups ──
  if (ImGui::BeginPopup("##add_track")) {
    const auto candidates = session->track_candidates(gs);
    if (candidates.empty())
      ImGui::TextUnformatted("Select the animated object, or one below it.");
    for (const track_candidate& c : candidates)
      if (ImGui::MenuItem(c.label.c_str()))
        session->add_track(gs, c.object_id, c.component, c.field);
    ImGui::EndPopup();
  }
  if (ImGui::BeginPopup("##track_interp")) {
    for (int i = 0; i < 6; ++i)
      if (ImGui::MenuItem(kInterpNames[i])) {
        const auto before = session->selected_keys();
        session->select_keys(state.track_keys);
        session->set_selected_interp(gs, static_cast<anim_interp>(i));
        session->select_keys(before);
      }
    ImGui::EndPopup();
  }
  if (ImGui::BeginPopup("##keys")) {
    const bool any = !session->selected_keys().empty();
    if (ImGui::BeginMenu("Interpolation", any)) {
      for (int i = 0; i < 6; ++i)
        if (ImGui::MenuItem(kInterpNames[i]))
          session->set_selected_interp(gs, static_cast<anim_interp>(i));
      ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Copy", nullptr, false, any))
      session->copy_selected(gs);
    if (ImGui::MenuItem("Paste at current frame"))
      session->paste(gs);
    if (ImGui::MenuItem("Delete", nullptr, false, any))
      session->delete_selected(gs);
    ImGui::EndPopup();
  }
}

} // namespace bdg::genie
