// MIT License © 2026 Binary Dice Games
/**
 * @file ui_manager_detail.hpp
 * @brief Internal helpers and state shared by `ui_manager`'s translation
 *        units (ui_manager.cpp, ui_manager_widgets.cpp). Not a public API.
 */
#pragma once

#include "src/game_ui/ui_path.hpp"
#include "src/scene/scene.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/game_ui/ui_panel.hpp"
#include "src/game_ui/ui_widgets.hpp"
#include "src/scene/object.hpp"
#include "src/scene/text_component.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace bdg::genie {

namespace ui_detail {

using bdg::bison::dynamic;
using bdg::bison::dynamic_ptr;
using bdg::bison::key_t;
using bdg::bison::operator""_key;

/// The direct child objects of @p obj, in sibling order ("sibling_order",
/// ties by collection key -- the hierarchy window's order).
inline std::vector<object*> ordered_children(object& obj) {
  std::vector<std::pair<key_t, object*>> kids;
  if (auto* cf = obj.findField<dynamic_ptr>("children"_key); cf && *cf)
    (*cf)->forEachChild<object>([&](key_t k, object& child) { kids.emplace_back(k, &child); });
  std::stable_sort(kids.begin(), kids.end(), [](const auto& a, const auto& b) {
    const int32_t oa = a.second->template get_as<int32_t>("sibling_order"_key, 0);
    const int32_t ob = b.second->template get_as<int32_t>("sibling_order"_key, 0);
    return oa != ob ? oa < ob : a.first.id < b.first.id;
  });
  std::vector<object*> out;
  out.reserve(kids.size());
  for (auto& [k, o] : kids)
    out.push_back(o);
  return out;
}

inline object* parent_of(const object& obj) {
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  return ud ? ud->parent : nullptr;
}

/// The widget (an interactable component) of @p obj, if any.
inline ui_interactable* widget_of(object& obj) {
  auto* cf = obj.findField<dynamic_ptr>("components"_key);
  if (!cf || !*cf)
    return nullptr;
  ui_interactable* found = nullptr;
  (*cf)->forEachChild<dynamic>([&](key_t, dynamic& comp) {
    if (!found)
      found = dynamic_cast<ui_interactable*>(&comp);
  });
  return found;
}

/// An element of a canvas, in draw order.
struct ui_element_ref {
  object* obj = nullptr;
  ui_rect_component* rect = nullptr;
  ui_interactable* widget = nullptr;
  layer* lyr = nullptr;
};

/// The visible UI elements below @p obj, parents before children (draw
/// order on an `Index` layer).
inline void collect_elements(object& obj, layer& lyr, std::vector<ui_element_ref>& out) {
  for (object* child : ordered_children(obj)) {
    if (!child->visible())
      continue;
    auto* rc = dynamic_cast<ui_rect_component*>(child->find_component("UiRectComponent"_key));
    if (!rc)
      continue;
    out.push_back({child, rc, widget_of(*child), &lyr});
    collect_elements(*child, lyr, out);
  }
}

inline ui_panel_component* panel_of(object& obj) {
  return dynamic_cast<ui_panel_component*>(obj.find_component("UiPanelComponent"_key));
}

/// The root canvas object above (or at) @p obj, if any.
inline object* root_canvas_of(object& obj) {
  object* found = nullptr;
  for (object* o = &obj; o; o = parent_of(*o))
    if (o->find_component("UiCanvasComponent"_key))
      found = o;
  return found;
}

inline bool is_under(const object& obj, std::uint32_t ancestor_id) {
  for (const object* o = &obj; o; o = parent_of(*o))
    if (o->id().id == ancestor_id)
      return true;
  return false;
}

template <typename T>
inline T* comp_of(object& obj, key_t cls) {
  return dynamic_cast<T*>(obj.find_component(cls));
}

/// The object with stable id @p id, or null (0, or deleted).
inline object* ref(scene& sc, bison::key_t id) {
  return id.id == 0U ? nullptr : sc.find_object(id);
}

/// The object @p comp's reference field @p name names (null when unset or gone).
inline object* ref_field(scene& sc, const dynamic& comp, key_t name) {
  return ref(sc, comp.get_as<bison::key_t>(name, bison::key_t{0U}));
}

inline void set_visible(object& obj, bool visible) {
  if (obj.visible() != visible)
    obj["visible"_key] = visible;
}

/// Writes @p text to @p obj's TextComponent: a `$$KEY` format gets
/// @p value as its argument; otherwise the formatted string.
inline void set_label(object& obj, const std::string& format, const std::string& formatted, const std::string& value) {
  auto* text = comp_of<text_component>(obj, "TextComponent"_key);
  if (!text)
    return;
  const bool key = format.rfind("$$", 0) == 0;
  const std::string want = key ? format : formatted;
  if (text->get_as<std::string>("text"_key, std::string{}) != want)
    (*text)["text"_key] = want;
  if (key)
    text->set_runtime_args({value});
}

/// The first child with a TextComponent (the default label).
inline object* first_text_child(object& obj) {
  for (object* child : ordered_children(obj))
    if (child->find_component("TextComponent"_key))
      return child;
  return nullptr;
}

} // namespace ui_detail

using ui_detail::ui_element_ref;

struct ui_manager::panel_anim {
  ui_panel_transition kind = ui_panel_transition::none;
  bool opening = true;
  float t = 0.0f;        ///< Progress, 0..1.
  float duration = 0.0f; ///< Seconds (unscaled).
  std::vector<std::pair<bison::dynamic*, float>> base_alpha; ///< Fade: components and their own alpha.
  std::optional<vec2> base_scale;                     ///< Scale: the pose's own scale.
};

struct ui_manager::scene_panels {
  std::unordered_set<std::uint32_t> seen;                              ///< Initialised panels.
  std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> stacks; ///< Canvas -> open panels.
  std::unordered_map<std::uint32_t, std::uint32_t> last_focus;          ///< Panel -> widget.
  std::unordered_map<std::uint32_t, panel_anim> anims;                  ///< Running transitions.
  std::unordered_map<std::uint32_t, object*> objects; ///< By id, refreshed by sync_panels().
  std::unordered_map<std::uint32_t, object*> previous; ///< sync_panels()'s scratch.
  std::vector<object*> ordered;                        ///< The same, in tree order.

  object* find(std::uint32_t id) const {
    auto it = objects.find(id);
    return it == objects.end() ? nullptr : it->second;
  }
};

struct ui_manager::nav_scope {
  object* root = nullptr; ///< The top panel, else the canvas.
  struct candidate {
    object* obj;
    ui_interactable* widget;
    vec2 centre;
  };
  std::vector<candidate> candidates; ///< Tree order.

  int index_of(std::uint32_t id) const {
    for (size_t i = 0; i < candidates.size(); ++i)
      if (candidates[i].obj->id().id == id)
        return static_cast<int>(i);
    return -1;
  }
};

} // namespace bdg::genie
