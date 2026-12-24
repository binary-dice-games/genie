// MIT License © 2026 Binary Dice Games
/// @file layers_window.cpp
/// @brief Implementation of the LayersWindow form.
#include "src/editor/layers_window.hpp"
#include "src/imgui/ui_scale.hpp"

#include "src/editor/editor_command.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/layer_commands.hpp"
#include "src/editor/package_commands.hpp"
#include "src/editor/prefab_commands.hpp"
#include "src/editor/scene_edits.hpp"
#include "src/events/event_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"

#include "src/bison/bison_common.hpp"
#include "src/rmi/shared/ids.hpp"

#include <ui/ui_importer.hpp>

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <memory>
#include <optional>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

/// Marks a dragged layer's `drag_payload`, followed by its key id; an
/// object's is its bare id.
constexpr std::string_view kLayerPayload = "layer:";

/// Unpositioned, so it docks (spec/21_editor_ux/DESIGN.md section 3).
constexpr const char* kLayersLayout = R"({
  "type": "Window",
  "title": "Layers",
  "width": 320, "height": 240,
  "children": {
    "vbox": {
      "type": "VerticalLayout",
      "children": {
        "scene": {
          "type": "TreeNode", "leaf": true, "open_on_arrow": true, "row_buttons": true, "order": 0,
          "drop_type": "GenieAsset",
          "tooltip": "The scene: click to edit its settings, drop a prefab to add it to the active layer",
          "children": {
            "add_layer": { "type": "Button", "label": "", "tooltip": "Add layer", "order": 0 },
            "add_sketch": { "type": "Button", "label": "", "tooltip": "Add sketch layer", "order": 1 }
          }
        },
        "list": { "type": "VerticalLayout", "scroll": true, "height": -1, "order": 1 }
      }
    }
  }
})";

/// @brief A layer's row text, e.g. "Far  [x0.5]" at camera distance 2.
std::string layer_label(key_t key, const layer& lyr) {
  std::string label = lyr.get_as<std::string>("name"_key, std::string{});
  if (label.empty())
    label = lookup_registered_key_name(key.id).value_or("Layer #" + std::to_string(key.id));
  if (const auto* sketch = dynamic_cast<const sketch_layer*>(&lyr))
    label += "  (" + std::to_string(sketch->element_count()) + ")";
  if (lyr.screen_space()) {
    label += "  [screen]";
  } else if (const float d = lyr.camera_distance(); d != 1.0f) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "  [x%g]", static_cast<double>(1.0f / d));
    label += buf;
  }
  return label;
}

/// @brief Parses a dragged id; nullopt unless @p text is a clean number.
std::optional<key_t> parse_id(std::string_view text) {
  hash_t id = 0;
  const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), id);
  if (ec != std::errc{} || ptr != text.data() + text.size())
    return std::nullopt;
  return key_t{id};
}

} // namespace

// ── layers_window ────────────────────────────────────────────────────────────

layers_window::layers_window(dynamic&& base) : form(std::move(base)) {}

layers_window::~layers_window() {
  if (!sync_ctx_)
    return;
  auto do_unsubscribe = [&](const context& gs) {
    if (gs.event_manager) {
      gs.event_manager->unsubscribe(scene_changed_sub_);
      gs.event_manager->unsubscribe(select_sub_);
    }
  };
  // Not always "outside dispatch": see hierarchy_window::~hierarchy_window().
  if (wish::detail::current_context) {
    do_unsubscribe(static_cast<const context&>(*wish::detail::current_context));
  } else {
    auto sess = wish::context_rlock{*sync_ctx_};
    do_unsubscribe(static_cast<const context&>(*sess));
  }
}

void layers_window::on_init() {
  internal_root_key_ = next_available_key("__form_layers_window_");
  auto tree = wish::import_json(kLayersLayout);
  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    scale_ui_sizes(*elem);
  }
  window_id_ = (*tree[""])["__wish_id"_key].as<key_t>();
  tree.with("vbox.scene.add_layer", [&](const auto& e) {
    (*e)["icon"_key] = wish_icon("add");
    add_layer_id_ = element_id(e);
  });
  tree.with("vbox.scene.add_sketch", [&](const auto& e) {
    (*e)["icon"_key] = genie_icon("sketch");
    add_sketch_id_ = element_id(e);
  });
  tree.with("vbox.scene", [&](const auto& e) {
    (*e)["icon"_key] = genie_icon("scene");
    scene_ptr_ = e;
    scene_id_ = element_id(e);
  });
  tree.with("vbox.list", [&](const auto& e) { list_ptr_ = e; });
  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  auto& gs = static_cast<context&>(sess());
  if (auto* scene = findField<std::string>("scene"_key))
    scene_name_ = key_t{*scene};
  if (gs.event_manager) {
    auto on_change = [this](context& gs, const event&) { refresh_from_scene(gs); };
    scene_changed_sub_ = subscribe_locked(gs, sync_ctx_, "on_editor_scene_changed"_key, on_change);
    select_sub_ = subscribe_locked(gs, sync_ctx_, "on_editor_select_object"_key, on_change);
  }
  refresh_from_scene(gs);
}

dynamic layers_window::on_set(const dynamic& patch) {
  if (auto* v = patch.findField<std::string>("scene"_key); v) {
    scene_name_ = key_t{*v};
    refresh_from_scene(static_cast<context&>(sess()));
  }
  return patch;
}

// ── Scene -> rows ────────────────────────────────────────────────────────────

void layers_window::refresh_from_scene(context& gs) {
  if (!list_ptr_)
    return;
  contents now;
  auto sc = gs.scene_manager ? gs.scene_manager->find(scene_name_) : nullptr;
  now.scene_label = sc ? lookup_registered_key_name(scene_name_.id).value_or("Scene") : "(no scene)";
  if (auto* em = gs.editor_manager.get()) {
    now.scene_selected = em->selected_scene().has_value();
    now.active = em->active_layer(gs, scene_name_).value_or(key_t{0U});
    if (const auto selected = em->selected_layer(); selected && selected->first.id == scene_name_.id)
      now.selected = selected->second;
  }
  if (sc)
    sc->for_each_layer_ordered([&](key_t key, layer& lyr) {
      now.rows.push_back({key, layer_label(key, lyr), dynamic_cast<sketch_layer*>(&lyr) != nullptr, lyr.visible(),
          lyr.locked()});
    });
  if (now == shown_)
    return;
  shown_ = std::move(now);
  rebuild(gs);
}

void layers_window::rebuild(context& gs) {
  auto& c = ctx();
  elements_.clear(c, gs);
  row_ids_.clear();
  action_ids_.clear();
  scene_ptr_["label"_key] = shown_.scene_label;
  scene_ptr_["selected"_key] = shown_.scene_selected;

  auto list = dynamic_ptr{key_t{0U}, {}};
  for (size_t i = 0; i < shown_.rows.size(); ++i) {
    const layer_row& row = shown_.rows[i];
    const std::string path = internal_root_key_ + ".vbox.list.rows." + std::to_string(i);
    auto node = elements_.stamp(c, gs, "TreeNode"_key, path);
    node["order"_key] = static_cast<int32_t>(i);
    node["label"_key] = row.label;
    node["icon"_key] = row.sketch ? wish_icon("edit") : genie_icon("layers");
    node["leaf"_key] = true;
    node["open_on_arrow"_key] = true;
    node["selected"_key] = row.key.id == shown_.selected.id;
    if (row.key.id == shown_.active.id)
      node["text_color"_key] = std::string{"#50D2F0"};
    if (!row.locked) {
      node["drag_type"_key] = std::string{kSceneRowDragType};
      node["drag_payload"_key] = std::string{kLayerPayload} + std::to_string(row.key.id);
      node["drop_type"_key] = std::string{kSceneRowDragType};
      node["drop_zones"_key] = true; // insertion line vs box feedback
    }
    row_ids_[element_id(node)] = i;

    // The menu, then the visibility and lock buttons at the row's end.
    auto children = dynamic_ptr{key_t{0U}, {}};
    auto menu = elements_.stamp(c, gs, "ContextMenu"_key, path + ".menu");
    menu["order"_key] = 0;
    auto items = dynamic_ptr{key_t{0U}, {}};
    int32_t next = 0;
    const auto item = [&](const char* key, const char* label, const std::string& icon, row_action action) {
      auto e = elements_.stamp(c, gs, "MenuItem"_key, path + ".menu." + key);
      e["label"_key] = std::string{label};
      e["icon"_key] = icon;
      e["order"_key] = next;
      action_ids_[element_id(e)] = {action, i};
      (*items)[static_cast<size_t>(next++)] = dynamic_ptr{e};
    };
    if (!row.sketch)
      item("frame", "Frame Layer", genie_icon("frame"), row_action::frame);
    if (!row.locked) {
      item("rename", "Rename (in Inspector)", wish_icon("edit"), row_action::rename);
      item("delete", "Delete Layer", wish_icon("delete"), row_action::remove);
    }
    menu["children"_key] = items;
    menu->refresh_children_order();
    (*children)[size_t{0}] = dynamic_ptr{menu};

    node["row_buttons"_key] = true;
    const auto button = [&](const char* key, int32_t order, row_action action, bool pressed, const char* icon,
                            const char* tooltip) {
      auto b = elements_.stamp(c, gs, "Button"_key, path + "." + key);
      b["label"_key] = std::string{};
      b["icon"_key] = wish_icon(icon);
      b["tooltip"_key] = std::string{tooltip};
      b["order"_key] = order;
      b["checked"_key] = pressed;
      action_ids_[element_id(b)] = {action, i};
      (*children)[static_cast<size_t>(order)] = dynamic_ptr{b};
    };
    // Hidden/locked (the non-default states) draw pressed, so they stand out.
    button("visible", 1, row_action::toggle_visible, !row.visible, row.visible ? "visibility" : "visibility_off",
        row.visible ? "Hide layer" : "Show layer");
    button("lock", 2, row_action::toggle_lock, row.locked, row.locked ? "lock" : "lock_open",
        row.locked ? "Unlock layer" : "Lock layer");
    node["children"_key] = children;
    node->refresh_children_order();
    (*list)[i] = dynamic_ptr{node};
  }
  list_ptr_["children"_key] = list;
  list_ptr_->refresh_children_order();
}

// ── Event routing ────────────────────────────────────────────────────────────

void layers_window::on_event(key_t widget_id, key_t event_name, const dynamic& payload) {
  event_manager_ptr events;
  {
    auto sess = wish::context_wlock{*sync_ctx_};
    dispatch_scope scope{*sess};
    auto& gs = static_cast<context&>(*sess);
    events = gs.event_manager;
    auto* em = gs.editor_manager.get();
    if (widget_id == window_id_ && event_name == "closed"_key) {
      remove_internal_objects();
      return;
    }
    if (!em)
      return;
    const bool clicked = event_name == "clicked"_key;
    if (widget_id == scene_id_ && (clicked || event_name == "activated"_key)) {
      em->select_scene(scene_name_);
    } else if (widget_id == scene_id_ && event_name == "dropped"_key) {
      instantiate_dropped_prefab(gs, payload);
    } else if (clicked && (widget_id == add_layer_id_ || widget_id == add_sketch_id_)) {
      add_layer(gs, scene_name_, widget_id == add_sketch_id_);
    } else if (auto row = row_ids_.find(widget_id); row != row_ids_.end()) {
      const layer_row target = shown_.rows[row->second];
      if (clicked || event_name == "activated"_key)
        em->run_on_click_release([em, scene = scene_name_, key = target.key] { em->select_layer(scene, key); });
      else if (event_name == "dropped"_key)
        on_row_dropped(gs, target, payload);
      else
        return;
    } else if (auto action = action_ids_.find(widget_id); action != action_ids_.end() && clicked) {
      const layer_row target = shown_.rows[action->second.second];
      run_row_action(gs, action->second.first, target);
    } else {
      return;
    }
  }
  // The lock is released: the subscribed handlers take it again to refresh
  // (spec/09_editor/DESIGN.md section 2, "Event delivery is enqueue-only").
  if (events)
    events->dispatch({"on_editor_scene_changed"_key, "on_editor_select_object"_key});
}

void layers_window::run_row_action(context& gs, row_action action, const layer_row& row) {
  auto& em = *gs.editor_manager;
  const auto set_field = [&](key_t field, bool value) {
    dynamic wrapped;
    wrapped[field] = value;
    em.execute(gs, std::make_unique<set_layer_field_command>(scene_name_, row.key, field, std::move(wrapped)));
  };
  switch (action) {
  case row_action::rename: // the Name field is in the Inspector
    em.select_layer(scene_name_, row.key);
    break;
  case row_action::remove:
    em.select_layer(scene_name_, row.key);
    delete_selection(gs);
    break;
  case row_action::frame: {
    em.select_layer(scene_name_, row.key);
    view_request request;
    if (const layer* lyr = resolve_layer(gs, scene_name_, row.key))
      for (auto& [key, obj] : ordered_objects(lyr->findField<dynamic_ptr>("objects"_key)))
        request.frame.push_back(object_ref{scene_name_, obj->id()});
    if (!request.frame.empty())
      em.request_view(std::move(request));
    break;
  }
  case row_action::toggle_visible:
    set_field("visible"_key, !row.visible);
    break;
  case row_action::toggle_lock:
    set_field("locked"_key, !row.locked);
    break;
  }
}

void layers_window::on_row_dropped(context& gs, const layer_row& target, const dynamic& payload) {
  if (payload.get_as<std::string>("type"_key, std::string{}) != kSceneRowDragType)
    return;
  const std::string text = payload.get_as<std::string>("payload"_key, std::string{});
  if (text.starts_with(kLayerPayload)) {
    if (auto dragged = parse_id(std::string_view{text}.substr(kLayerPayload.size())))
      reorder(gs, *dragged, target.key, payload.get_as<float>("rel_y"_key, 0.5f) > 0.5f);
  } else if (auto dragged = parse_id(text)) {
    move_dragged_objects(gs, scene_name_, *dragged, {target.key, std::nullopt});
  }
}

void layers_window::reorder(context& gs, key_t dragged, key_t target, bool after) {
  if (dragged.id == target.id)
    return;
  std::vector<key_t> order;
  for (const auto& row : shown_.rows)
    order.push_back(row.key);
  const auto find = [&](key_t key) {
    return std::find_if(order.begin(), order.end(), [&](key_t k) { return k.id == key.id; });
  };
  const auto from = find(dragged);
  if (from == order.end())
    return;
  const key_t moved = *from;
  order.erase(from);
  const auto to = find(target);
  if (to == order.end())
    return;
  const auto index = static_cast<size_t>(to - order.begin()) + (after ? 1 : 0);
  gs.editor_manager->execute(gs, std::make_unique<reorder_layer_command>(scene_name_, moved, index));
}

void layers_window::instantiate_dropped_prefab(context& gs, const dynamic& payload) {
  if (payload.get_as<std::string>("type"_key, std::string{}) != "GenieAsset")
    return;
  const std::string text = payload.get_as<std::string>("payload"_key, std::string{});
  const auto bar = text.find('|');
  if (bar == std::string::npos || text.substr(0, bar) != "PrefabAsset")
    return;
  // The active layer, or the first one that can hold objects.
  key_t target = shown_.active;
  if (target.id == 0U || is_sketch_layer(gs, scene_name_, target)) {
    const auto row = std::find_if(shown_.rows.begin(), shown_.rows.end(), [](const layer_row& r) { return !r.sketch; });
    if (row == shown_.rows.end())
      return;
    target = row->key;
  }
  const std::string path = text.substr(bar + 1);
  drop_link_scope link_scope(gs, scene_name_, path); // spec/36 section 6.6
  auto cmd = std::make_unique<instantiate_prefab_command>(
      path, scene_name_, target, std::nullopt, std::string{}, std::nullopt);
  auto* raw = cmd.get();
  if (gs.editor_manager->execute(gs, std::move(cmd)) && raw->created_id().id != 0U)
    gs.editor_manager->select(object_ref{scene_name_, raw->created_id()});
}

// ── registration ─────────────────────────────────────────────────────────────

void register_layers_window() {
  auto proto = dynamic_ptr{"LayersWindow"_rkey, {}};
  proto->addField(
      "scene"_rkey,
      field{
          std::string{},
          attr<DisplayName>("Scene"),
          attr<Description>("Name of the loaded scene whose layers are listed."),
          attr<Category>("Content")});
  proto->addMethod(
      "__setter"_rkey,
      method{[](dynamic& s, const dynamic& p) -> dynamic { return static_cast<layers_window&>(s).on_set(p); }});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("LayersWindow"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "The scene and its layers: selects the scene or the active layer, and adds, removes, reorders, hides and "
      "locks layers. See spec/09_editor/DESIGN.md."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      key_t{0U},
      dynamic::make_factory<layers_window>("genie"_key, "LayersWindow"_key));
}

} // namespace bdg::genie
