// MIT License © 2026 Binary Dice Games
/// @file hierarchy_window.cpp
/// @brief Implementation of the HierarchyWindow form.
#include "src/imgui/ui_scale.hpp"
#include "src/editor/hierarchy_window.hpp"
#include "src/editor/package_commands.hpp"
#include "src/events/event_manager.hpp"

#include "src/editor/editor_command.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/object_templates.hpp"
#include "src/editor/prefab_commands.hpp"
#include "src/editor/prefab_mode.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/prefab_links.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/agent_info_component.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/editor/layer_commands.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"

#include "src/bison/bison_common.hpp"
#include "src/rmi/shared/ids.hpp"

#include <ui/ui_importer.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <string>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

/// @brief Short parallax summary for a layer row: `"x0.5"` for a layer at
///        distance 2, `"screen"` for a screen-space layer, empty at distance 1.
std::string parallax_label(const layer& lyr) {
  if (lyr.screen_space())
    return "screen";
  const float d = lyr.camera_distance();
  if (d == 1.0f)
    return {};
  char buf[32];
  std::snprintf(buf, sizeof(buf), "x%g", static_cast<double>(1.0f / d));
  return buf;
}

// wish drag_type/drop_type tag for reparenting by dragging tree nodes.
constexpr const char* kRowDragType = "HierarchyObject";

// Decodes a node's drag_payload (an object's stable id as a decimal string)
// back into a key_t; nullopt for anything that isn't a clean unsigned int.
std::optional<key_t> decode_dragged_object_id(const std::string& payload) {
  hash_t id = 0;
  auto [ptr, ec] = std::from_chars(payload.data(), payload.data() + payload.size(), id);
  if (ec != std::errc{} || ptr != payload.data() + payload.size())
    return std::nullopt;
  return key_t{id};
}

std::string lowercase(std::string s) {
  for (auto& c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// Unpositioned, so it docks: EditorShell's DockLayout places it
// (spec/21_editor_ux/DESIGN.md section 3); standalone it floats where ImGui
// puts it. The tree's VerticalLayout scrolls on its own so the toolbar
// stays pinned.
constexpr const char* kHierarchyLayout = R"({
  "type": "Window",
  "title": "Hierarchy",
  "width": 320, "height": 480,
  "children": {
    "vbox": {
      "type": "VerticalLayout",
      "children": {
        "toolbar": {
          "type": "HorizontalLayout",
          "spacing": 4.0,
          "order": 0,
          "children": {
            "btn_create": { "type": "MenuButton", "label": "", "tooltip": "Create", "order": 0 },
            "search": { "type": "InputText", "label": "##search", "hint": "Search", "width": -1, "order": 1 }
          }
        },
        "tree": { "type": "VerticalLayout", "scroll": true, "height": -1, "order": 1 }
      }
    }
  }
})";

} // namespace

// ── hierarchy_window ─────────────────────────────────────────────────────────

hierarchy_window::hierarchy_window(dynamic&& base) : form(std::move(base)) {}

hierarchy_window::~hierarchy_window() {
  if (!sync_ctx_)
    return;
  auto do_unsubscribe = [&](const context& gs) {
    if (gs.event_manager) {
      gs.event_manager->unsubscribe(scene_changed_sub_);
      gs.event_manager->unsubscribe(select_sub_);
    }
  };
  // A destructor is not always "outside dispatch": bison::rmi::server's
  // disconnect cleanup destroys session objects while the session's wlock
  // is held and detail::current_context is set, so taking a new lock here
  // unconditionally would self-deadlock (spec/09_editor/DESIGN.md
  // section 3, "Destructor").
  if (wish::detail::current_context) {
    do_unsubscribe(static_cast<const context&>(*wish::detail::current_context));
  } else {
    auto sess = wish::context_rlock{*sync_ctx_};
    do_unsubscribe(static_cast<const context&>(*sess));
  }
}

// ── on_init / on_set ─────────────────────────────────────────────────────────

void hierarchy_window::on_init() {
  internal_root_key_ = next_available_key("__form_hierarchy_window_");
  auto tree = wish::import_json(kHierarchyLayout);

  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    scale_ui_sizes(*elem);
  }

  window_id_ = (*tree[""])["__wish_id"_key].as<key_t>();
  tree.with("vbox.toolbar.btn_create", [&](const auto& e) {
    btn_create_ptr_ = e;
    (*e)["icon"_key] = wish_icon("add");
  });
  tree.with("vbox.toolbar.search", [&](const auto& e) {
    search_ptr_ = e;
    search_id_ = element_id(e);
  });
  tree.with("vbox.tree", [&](const auto& e) { tree_ptr_ = e; });

  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  auto& gs = static_cast<context&>(sess());
  auto* scene_f = findField<std::string>("scene"_key);
  scene_name_ = scene_f ? key_t{*scene_f} : key_t{};

  // The class registry never changes after register_engine_classes(), so
  // the + menu is built once (after the merge above: it grows elements
  // under btn_create's path).
  populate_create_choices(gs);

  if (gs.event_manager) {
    auto on_change = [this](const event&) {
      auto sess_lock = wish::context_wlock{*sync_ctx_};
      dispatch_scope scope{*sess_lock};
      refresh_from_scene(static_cast<context&>(*sess_lock));
    };
    scene_changed_sub_ = gs.event_manager->subscribe("on_editor_scene_changed"_key, on_change);
    select_sub_ = gs.event_manager->subscribe("on_editor_select_object"_key, on_change);
  }

  refresh_from_scene(gs);
}

dynamic hierarchy_window::on_set(const dynamic& patch) {
  if (auto* v = patch.findField<std::string>("scene"_key); v) {
    scene_name_ = key_t{*v};
    refresh_from_scene(static_cast<context&>(sess()));
  }
  return patch;
}

// ── Scene -> rows ────────────────────────────────────────────────────────────

namespace {

/// Sibling display order: ascending "sibling_order", ties by collection key.
void sort_siblings(std::vector<std::pair<key_t, object*>>& v) {
  std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) {
    const int32_t oa = a.second->template get_as<int32_t>("sibling_order"_key, 0);
    const int32_t ob = b.second->template get_as<int32_t>("sibling_order"_key, 0);
    return oa != ob ? oa < ob : a.first.id < b.first.id;
  });
}

} // namespace

void hierarchy_window::collect_rows(std::vector<hierarchy_row>& rows, object& obj, key_t own_key, key_t layer_key,
                                    std::optional<object_ref> parent_object, int depth) {
  auto id = obj.id();
  std::vector<std::pair<key_t, object*>> children;
  if (auto* cf = obj.findField<dynamic_ptr>("children"_key); cf && *cf)
    (*cf)->forEachChild<object>([&](key_t k, object& child) { children.emplace_back(k, &child); });
  sort_siblings(children);

  hierarchy_row row;
  row.is_layer = false;
  row.layer_key = layer_key;
  row.own_key = own_key;
  row.target = object_ref{rows_scene_, id};
  row.parent_object = parent_object;
  row.depth = depth;
  row.has_children = !children.empty();
  row.name = obj.get_as<std::string>("name"_key, std::string{});
  row.icon = object_icon(obj);
  if (auto* pic = find_prefab_instance(obj)) {
    row.prefab_path = pic->prefab_path();
    row.icon = genie_icon("prefab");
  }
  row.prefab_locked = is_locked_prefab_node(obj);
  row.object_visible = obj.visible();
  if (auto* info = dynamic_cast<agent_info_component*>(obj.find_component("AgentInfoComponent"_key))) {
    row.agent_description = info->get_as<std::string>("description"_key, std::string{});
    row.agent_read_only = info->read_only();
  }
  rows.push_back(std::move(row));

  for (auto& [k, child] : children)
    collect_rows(rows, *child, k, layer_key, object_ref{rows_scene_, id}, depth + 1);
}

void hierarchy_window::collect_global_rows(
    context& gs,
    std::vector<hierarchy_row>& rows) {
  scene_ptr global =
      gs.scene_manager ? gs.scene_manager->global_scene() : nullptr;
  if (!global)
    return;
  hierarchy_row root;
  root.is_layer = true;
  root.global = true;
  root.layer_key = key_t{"__globals_root"};
  root.own_key = root.layer_key;
  root.name = "Globals";
  root.icon = genie_icon("layers");
  root.layer_locked = true;
  const size_t root_index = rows.size();
  rows.push_back(std::move(root));
  rows_scene_ = scene_manager::global_key();
  global->for_each_layer_ordered([&](key_t layer_key, layer& lyr) {
    if (layer_key == key_t{"__stash"})
      return; // inert copies (spec/43_persistence section 7)
    std::vector<std::pair<key_t, object*>> top_objects;
    if (auto* of = lyr.findField<dynamic_ptr>("objects"_key); of && *of)
      (*of)->forEachChild<object>(
          [&](key_t k, object& o) { top_objects.emplace_back(k, &o); });
    sort_siblings(top_objects);
    for (auto& [k, obj] : top_objects)
      collect_rows(rows, *obj, k, layer_key, std::nullopt, 1);
  });
  rows_scene_ = scene_name_;
  rows[root_index].has_children = rows.size() > root_index + 1;
  for (size_t r = root_index + 1; r < rows.size(); ++r) {
    rows[r].global = true;
    rows[r].layer_locked = true;
  }
}

void hierarchy_window::refresh_from_scene(context& gs) {
  if (!tree_ptr_)
    return;

  std::vector<hierarchy_row> rows;
  rows_scene_ = scene_name_;
  scene_ptr sc = gs.scene_manager ? gs.scene_manager->find(scene_name_) : nullptr;
  if (sc) {
    sc->for_each_layer_ordered([&](key_t layer_key, layer& lyr) {
      std::vector<std::pair<key_t, object*>> top_objects;
      if (auto* of = lyr.findField<dynamic_ptr>("objects"_key); of && *of)
        (*of)->forEachChild<object>([&](key_t k, object& o) { top_objects.emplace_back(k, &o); });
      sort_siblings(top_objects);

      hierarchy_row layer_row;
      layer_row.is_layer = true;
      layer_row.layer_key = layer_key;
      layer_row.own_key = layer_key;
      layer_row.depth = 0;
      layer_row.has_children = !top_objects.empty();
      auto layer_name = lookup_registered_key_name(layer_key.id);
      const bool is_sketch = dynamic_cast<sketch_layer*>(&lyr) != nullptr;
      layer_row.name = lyr.get_as<std::string>("name"_key, std::string{});
      if (layer_row.name.empty())
        layer_row.name = layer_name ? *layer_name : ("Layer #" + std::to_string(layer_key.id));
      if (is_sketch)
        layer_row.name += "  (" + std::to_string(static_cast<sketch_layer&>(lyr).element_count()) + ")";
      layer_row.parallax = parallax_label(lyr);
      layer_row.is_sketch = is_sketch;
      layer_row.icon = is_sketch ? wish_icon("edit") : genie_icon("layers");
      layer_row.layer_visible = lyr.visible();
      layer_row.layer_locked = lyr.locked();
      rows.push_back(std::move(layer_row));

      const size_t first_object_row = rows.size();
      for (auto& [k, obj] : top_objects)
        collect_rows(rows, *obj, k, layer_key, std::nullopt, 1);
      for (size_t r = first_object_row; r < rows.size(); ++r) {
        rows[r].layer_visible = lyr.visible();
        rows[r].layer_locked = lyr.locked();
      }
    });
  }
  if (gs.editor_manager && gs.editor_manager->ui_attached() &&
      gs.editor_manager->current_play_state(gs) !=
          editor_manager::play_state::editing)
    collect_global_rows(gs, rows);
  const std::vector<hierarchy_row> previous = std::move(rows_);
  rows_ = std::move(rows);

  std::vector<object_ref> selected;
  if (gs.editor_manager)
    selected = gs.editor_manager->selected_objects();

  // Reveal the selection: expand every ancestor of a selected row (rows_ is
  // DFS pre-order, so a row's ancestors are the nearest preceding rows of
  // each smaller depth).
  for (size_t i = 0; i < rows_.size(); ++i) {
    if (!rows_[i].target || std::find(selected.begin(), selected.end(), *rows_[i].target) == selected.end())
      continue;
    int depth = rows_[i].depth;
    for (size_t j = i; j-- > 0 && depth > 0;) {
      if (rows_[j].depth < depth) {
        collapsed_.erase(rows_[j].is_layer ? rows_[j].layer_key : rows_[j].target->object_id);
        depth = rows_[j].depth;
      }
    }
  }

  // Rebuilding costs a tree of widgets and a menu per row, far too much for
  // every scene edit (each keystroke in a text field is one): only when what
  // the tree shows changed. A rename alone just relabels its row.
  std::string signature = tree_signature(gs, selected);
  if (signature == built_signature_ && previous.size() == rows_.size()) {
    bool renamed_under_filter = false;
    for (size_t i = 0; i < rows_.size(); ++i) {
      rows_[i].node = previous[i].node;
      if (rows_[i].name == previous[i].name)
        continue;
      renamed_under_filter = renamed_under_filter || !filter_.empty();
      if (rows_[i].node)
        (*rows_[i].node)["label"_key] = row_label(rows_[i]);
    }
    if (!renamed_under_filter)
      return;
  }
  built_signature_ = std::move(signature);
  rebuild_tree(gs, selected);
}

std::string hierarchy_window::row_label(const hierarchy_row& row) {
  std::string label = row.name.empty() ? std::string{"(unnamed)"} : row.name;
  // "Far  [x0.5]": parallax info.
  if (row.is_layer && !row.parallax.empty())
    label += "  [" + row.parallax + "]";
  if (row.agent_read_only)
    label += "  [AI: read-only]";
  return label;
}

std::string hierarchy_window::tree_signature(context& gs, const std::vector<object_ref>& selected) const {
  std::string out;
  auto add = [&](const auto&... values) { ((out += std::to_string(values) + ","), ...); };
  auto text = [&](const std::string& value) { out += std::to_string(value.size()) + ":" + value; };
  add(scene_name_.id, create_choices_.size());
  text(filter_);
  if (gs.editor_manager) {
    if (const auto active = gs.editor_manager->active_layer(gs, scene_name_))
      add(active->id);
    if (const auto layer = gs.editor_manager->selected_layer())
      add(layer->first.id, layer->second.id);
    add(gs.editor_manager->selected_scene().has_value());
  }
  for (const auto& ref : selected)
    add(ref.scene_name.id, ref.object_id.id);
  for (const auto& row : rows_) {
    add(row.is_layer, row.is_sketch, row.layer_key.id, row.own_key.id, row.depth, row.has_children,
        row.prefab_locked, row.agent_read_only, row.layer_visible, row.layer_locked, row.object_visible, row.global,
        row.target ? row.target->object_id.id : 0U, row.parent_object ? row.parent_object->object_id.id : 0U,
        collapsed_.count(row.is_layer || !row.target ? row.layer_key : row.target->object_id));
    text(row.parallax);
    text(row.icon);
    text(row.prefab_path);
    text(row.agent_description);
  }
  return out;
}

std::vector<bool> hierarchy_window::filter_mask() const {
  std::vector<bool> show(rows_.size(), filter_.empty());
  if (filter_.empty())
    return show;
  const std::string needle = lowercase(filter_);
  for (size_t i = 0; i < rows_.size(); ++i) {
    if (rows_[i].is_layer || lowercase(rows_[i].name).find(needle) == std::string::npos)
      continue;
    show[i] = true;
    int depth = rows_[i].depth;
    for (size_t j = i; j-- > 0 && depth > 0;) {
      if (rows_[j].depth < depth) {
        show[j] = true;
        depth = rows_[j].depth;
      }
    }
  }
  return show;
}

bool hierarchy_window::hidden_by_collapse(size_t row) const {
  int depth = rows_[row].depth;
  for (size_t j = row; j-- > 0 && depth > 0;) {
    if (rows_[j].depth < depth) {
      key_t k = rows_[j].is_layer ? rows_[j].layer_key : rows_[j].target->object_id;
      if (collapsed_.count(k))
        return true;
      depth = rows_[j].depth;
    }
  }
  return false;
}

wish::ui_element_ptr hierarchy_window::build_context_menu(context& gs, const std::string& path, int32_t row) {
  auto& c = ctx();
  auto menu = tree_elements_.stamp(c, gs, "ContextMenu"_key, path);
  auto items = dynamic_ptr{key_t{0U}, {}};
  int32_t order = 0;
  auto add = [&](wish::ui_element_ptr e) {
    e["order"_key] = order;
    (*items)[static_cast<size_t>(order++)] = dynamic_ptr{e};
  };

  const auto& menu_row = rows_[static_cast<size_t>(row)];
  if (menu_row.global) { // not drawn, not structurally editable
    menu["children"_key] = items;
    menu->refresh_children_order();
    return menu;
  }
  // A locked layer's rows only offer Frame Selected (nothing that edits).
  if (menu_row.layer_locked) {
    if (menu_row.target) {
      auto e = tree_elements_.stamp(c, gs, "MenuItem"_key, path + ".frame");
      e["label"_key] = std::string{"Frame Selected"};
      e["icon"_key] = genie_icon("frame");
      e["shortcut"_key] = std::string{"F"};
      menu_items_[element_id(e)] = menu_binding{row_action::frame, row, 0};
      add(e);
    }
    menu["children"_key] = items;
    menu->refresh_children_order();
    return menu;
  }

  if (menu_row.is_layer) {
    // A layer row: Rename (edit the name in the Inspector), Delete Layer, and
    // Create Child only on game layers (a sketch holds sketch elements).
    auto layer_item = [&](const char* key, const char* label, const std::string& icon, row_action a) {
      auto e = tree_elements_.stamp(c, gs, "MenuItem"_key, path + "." + key);
      e["label"_key] = std::string{label};
      e["icon"_key] = icon;
      menu_items_[element_id(e)] = menu_binding{a, row, 0};
      add(e);
    };
    layer_item("rename_layer", "Rename (in Inspector)", wish_icon("edit"), row_action::rename);
    layer_item("delete_layer", "Delete Layer", wish_icon("delete"), row_action::remove);
    layer_item("frame_layer", "Frame Layer", genie_icon("frame"), row_action::frame);
    if (menu_row.is_sketch) {
      menu["children"_key] = items;
      menu->refresh_children_order();
      return menu;
    }
  }
  // Create Child > <category> > <class>
  auto create = tree_elements_.stamp(c, gs, "Menu"_key, path + ".create");
  create["label"_key] = std::string{"Create Child"};
  auto cats = dynamic_ptr{key_t{0U}, {}};
  int32_t ci = 0;
  for (auto& [category, indices] : create_groups_) {
    auto cat = tree_elements_.stamp(c, gs, "Menu"_key, path + ".create.c" + std::to_string(ci));
    cat["label"_key] = category;
    cat["order"_key] = ci;
    auto cat_items = dynamic_ptr{key_t{0U}, {}};
    int32_t ii = 0;
    for (size_t idx : indices) {
      const auto& choice = create_choices_[idx];
      auto item = tree_elements_.stamp(
          c, gs, "MenuItem"_key, path + ".create.c" + std::to_string(ci) + ".i" + std::to_string(ii));
      item["label"_key] = choice.label;
      item["icon"_key] = choice.icon;
      item["order"_key] = ii;
      menu_items_[element_id(item)] = menu_binding{row_action::create_child, row, idx};
      (*cat_items)[static_cast<size_t>(ii++)] = dynamic_ptr{item};
    }
    cat["children"_key] = cat_items;
    cat->refresh_children_order();
    (*cats)[static_cast<size_t>(ci++)] = dynamic_ptr{cat};
  }
  create["children"_key] = cats;
  create->refresh_children_order();
  add(create);

  auto item = [&](const char* key, const char* label, const char* shortcut, const std::string& icon, row_action a) {
    auto e = tree_elements_.stamp(c, gs, "MenuItem"_key, path + "." + key);
    e["label"_key] = std::string{label};
    e["icon"_key] = icon;
    // Display only: a ContextMenu binds no shortcuts (only MenuBar and
    // MenuButton do); the keys themselves are bound app-wide by the
    // EditorShell's Edit menu.
    e["shortcut"_key] = std::string{shortcut};
    menu_items_[element_id(e)] = menu_binding{a, row, 0};
    add(e);
  };
  if (rows_[static_cast<size_t>(row)].target) {
    // Prefab actions (spec/24_prefabs/DESIGN.md section 7.3).
    const auto& r = rows_[static_cast<size_t>(row)];
    if (!r.prefab_path.empty() || r.prefab_locked) {
      auto prefab = tree_elements_.stamp(c, gs, "Menu"_key, path + ".prefab");
      prefab["label"_key] = std::string{"Prefab"};
      prefab["icon"_key] = genie_icon("prefab");
      auto prefab_items = dynamic_ptr{key_t{0U}, {}};
      int32_t pi = 0;
      auto sub = [&](const char* key, const char* label, row_action a) {
        auto e = tree_elements_.stamp(c, gs, "MenuItem"_key, path + ".prefab." + key);
        e["label"_key] = std::string{label};
        e["order"_key] = pi;
        menu_items_[element_id(e)] = menu_binding{a, row, 0};
        (*prefab_items)[static_cast<size_t>(pi++)] = dynamic_ptr{e};
      };
      sub("open", "Open Prefab", row_action::open_prefab);
      sub("apply", "Apply All Overrides", row_action::apply_prefab);
      sub("revert", "Revert All Overrides", row_action::revert_prefab);
      if (!r.prefab_locked) {
        sub("unpack", "Unpack", row_action::unpack_prefab);
        sub("unpack_all", "Unpack Completely", row_action::unpack_prefab_completely);
      }
      prefab["children"_key] = prefab_items;
      prefab->refresh_children_order();
      add(prefab);
    } else {
      item("create_prefab", "Create Prefab", "", genie_icon("prefab"), row_action::create_prefab);
    }
    // A sprite can block light: one click adds the component, whose Auto source
    // follows the sprite's image occluder or its footprint.
    if (const object* obj = resolve_object(gs, *r.target);
        obj && obj->find_component("SpriteComponent"_key) && !obj->find_component("OccluderComponent"_key) && !r.prefab_locked)
      item("add_occluder", "Add Occluder", "", genie_icon("block"), row_action::add_occluder);
    item("rename", "Rename", "F2", wish_icon("edit"), row_action::rename);
    item("duplicate", "Duplicate", "Ctrl+D", wish_icon("copy"), row_action::duplicate);
    if (!r.prefab_locked) // a prefab's own node cannot be deleted (D5)
      item("delete", "Delete", "Del", wish_icon("delete"), row_action::remove);
    item("frame", "Frame Selected", "F", genie_icon("frame"), row_action::frame);
  }
  menu["children"_key] = items;
  menu->refresh_children_order();
  return menu;
}

void hierarchy_window::rebuild_tree(context& gs, const std::vector<object_ref>& selected) {
  auto& c = ctx();
  tree_elements_.clear(c, gs);
  row_id_to_index_.clear();
  menu_items_.clear();
  layer_toggles_.clear();

  const std::string base = internal_root_key_ + ".vbox.tree";
  const auto show = filter_mask();
  const bool filtering = !filter_.empty();
  // Active and selected layer (spec/25_camera_parallax/DESIGN.md 3.3).
  std::optional<key_t> active_layer;
  std::optional<std::pair<key_t, key_t>> selected_layer;
  if (gs.editor_manager) {
    active_layer = gs.editor_manager->active_layer(gs, scene_name_);
    selected_layer = gs.editor_manager->selected_layer();
  }

  // Scene root node: a non-addressable header holding the layers.
  auto root = tree_elements_.stamp(c, gs, "TreeNode"_key, base + ".scene");
  std::string scene_label = lookup_registered_key_name(scene_name_.id).value_or(std::string{"(no scene)"});
  root["label"_key] = scene_label;
  root["icon"_key] = genie_icon("scene");
  root["open"_key] = true;
  root["selected"_key] = gs.editor_manager && gs.editor_manager->selected_scene().has_value();
  root["open_on_arrow"_key] = true;
  root["double_click_toggles"_key] = false;
  root["leaf"_key] = rows_.empty();
  // A .prefab dragged from the Assets panel onto the scene root becomes an
  // instance (spec/24_prefabs/DESIGN.md section 7.3).
  root["drop_type"_key] = std::string{"GenieAsset"};
  scene_root_id_ = element_id(root);

  // Nested children: a stack of (depth, children collection) builds the
  // nesting from the DFS row order.
  struct frame {
    int depth;
    dynamic_ptr children;
    int32_t next_order;
  };
  std::vector<frame> stack;
  auto root_children = dynamic_ptr{key_t{0U}, {}};
  stack.push_back(frame{-1, root_children, 0});

  for (size_t i = 0; i < rows_.size(); ++i) {
    auto& row = rows_[i];
    while (stack.size() > 1 && stack.back().depth >= row.depth)
      stack.pop_back();
    if (!show[i])
      continue;
    std::string path = base + ".rows." + std::to_string(i);
    auto node = tree_elements_.stamp(c, gs, "TreeNode"_key, path);
    // ImGui identifies a widget by its "__path__" (else the fresh per-rebuild
    // "__wish_id"). Selecting a row rebuilds the tree on the very press that
    // starts a drag; a stable id keeps the pressed row the same widget, so the
    // drag survives the rebuild.
    node["__path__"_key] = path;
    row.node = node;
    node["label"_key] = row_label(row);
    node["icon"_key] = row.icon;
    // The active layer and everything in it.
    if (active_layer && active_layer->id == row.layer_key.id)
      node["text_color"_key] = std::string{"#50D2F0"};
    if (!row.agent_description.empty() || row.agent_read_only) {
      std::string tip = row.agent_description;
      if (row.agent_read_only)
        tip += std::string{tip.empty() ? "" : "\n\n"} + "Agent Access: ReadOnly - AI agents cannot change this object or anything under it.";
      node["tooltip"_key] = tip;
    }
    node["open_on_arrow"_key] = true;
    node["double_click_toggles"_key] = false;
    node["leaf"_key] = !row.has_children;
    key_t own = row.is_layer ? row.layer_key : row.target->object_id;
    node["open"_key] = filtering || !collapsed_.count(own);
    node["selected"_key] = row.is_layer
        ? (!row.global && selected_layer &&
           selected_layer->first.id == scene_name_.id &&
           selected_layer->second.id == row.layer_key.id)
        : (row.target &&
           std::find(selected.begin(), selected.end(), *row.target) !=
               selected.end());
    // Every node is a drop target (onto an object: nest under it; onto a
    // layer: make top-level); only objects are drag sources. A locked
    // layer's rows are neither.
    if (!row.layer_locked) {
      node["drop_type"_key] = std::string{kRowDragType};
      node["drop_zones"_key] = true; // insertion line vs box feedback
    }
    if (row.is_layer && !row.layer_locked) {
      // Layers reorder by drag and drop onto another layer row.
      node["drag_type"_key] = std::string{kRowDragType};
      node["drag_payload"_key] = "layer:" + std::to_string(row.layer_key.id);
    }
    if (row.target) {
      // A prefab's own node cannot be moved (spec/24_prefabs D5): no drag.
      if (!row.prefab_locked && !row.layer_locked) {
        node["drag_type"_key] = std::string{kRowDragType};
        node["drag_payload"_key] = std::to_string(row.target->object_id.id);
      }
      if (!row.prefab_path.empty())
        node["tooltip"_key] = "Prefab instance: " + row.prefab_path;
      else if (row.prefab_locked)
        node["tooltip"_key] = std::string{"Part of a prefab instance"};
    }
    row_id_to_index_[element_id(node)] = static_cast<int32_t>(i);

    auto node_children = dynamic_ptr{key_t{0U}, {}};
    auto menu = build_context_menu(gs, path + ".menu", static_cast<int32_t>(i));
    menu["order"_key] = -1;
    (*node_children)[size_t{0}] = dynamic_ptr{menu};
    int32_t first_child_order = 1;
    if (row.global) {
      first_child_order = 1;
    } else if (row.is_layer) {
      add_layer_buttons(gs, path, row, node_children);
      first_child_order = 3;
    } else {
      add_object_buttons(gs, path, row, node_children);
      first_child_order = 2;
    }
    node["children"_key] = node_children;

    auto& parent = stack.back();
    node["order"_key] = parent.next_order;
    (*parent.children)[static_cast<size_t>(parent.next_order++)] = dynamic_ptr{node};
    stack.push_back(frame{row.depth, node_children, first_child_order});
  }

  // Children collections were filled after assignment: refresh every
  // node's cached order now (deepest first is not required).
  for (auto& row : rows_)
    if (row.node)
      row.node->refresh_children_order();
  root["children"_key] = root_children;
  root->refresh_children_order();

  auto tree_children = dynamic_ptr{key_t{0U}, {}};
  (*tree_children)[size_t{0}] = dynamic_ptr{root};
  tree_ptr_["children"_key] = tree_children;
  tree_ptr_->refresh_children_order();
}

void hierarchy_window::add_layer_buttons(context& gs, const std::string& path, const hierarchy_row& row,
                                         const dynamic_ptr& children) {
  auto& c = ctx();
  row.node["row_buttons"_key] = true;
  auto button = [&](const char* key, int32_t order, key_t field, bool on, const char* icon_on,
                    const char* icon_off, const char* tip_on, const char* tip_off) {
    auto b = tree_elements_.stamp(c, gs, "Button"_key, path + "." + key);
    b["label"_key] = std::string{};
    b["icon"_key] = wish_icon(on ? icon_on : icon_off);
    b["tooltip"_key] = std::string{on ? tip_on : tip_off};
    b["order"_key] = order;
    layer_toggles_[element_id(b)] = layer_toggle{row.layer_key, field, std::nullopt};
    (*children)[static_cast<size_t>(order)] = dynamic_ptr{b};
    return b;
  };
  // Hidden/locked (the non-default states) draw pressed, so they stand out.
  button("visible", 1, "visible"_key, row.layer_visible, "visibility", "visibility_off", "Hide layer", "Show layer")
      ["checked"_key] = !row.layer_visible;
  button("lock", 2, "locked"_key, row.layer_locked, "lock", "lock_open", "Unlock layer", "Lock layer")
      ["checked"_key] = row.layer_locked;
}

void hierarchy_window::add_object_buttons(context& gs, const std::string& path, const hierarchy_row& row,
                                          const dynamic_ptr& children) {
  auto& c = ctx();
  row.node["row_buttons"_key] = true;
  auto b = tree_elements_.stamp(c, gs, "Button"_key, path + ".visible");
  b["label"_key] = std::string{};
  b["icon"_key] = wish_icon(row.object_visible ? "visibility" : "visibility_off");
  b["tooltip"_key] = std::string{row.object_visible ? "Hide object" : "Show object"};
  b["order"_key] = 1;
  b["checked"_key] = !row.object_visible;
  layer_toggles_[element_id(b)] = layer_toggle{row.layer_key, "visible"_key, row.target};
  (*children)[size_t{1}] = dynamic_ptr{b};
}

void hierarchy_window::toggle_layer_field(context& gs, const layer_toggle& toggle) {
  if (toggle.object) {
    object* obj = resolve_object(gs, *toggle.object);
    if (!obj || !gs.editor_manager)
      return;
    dynamic value;
    value["visible"_key] = !obj->visible();
    gs.editor_manager->execute(
        gs, std::make_unique<set_field_command>(*toggle.object, "visible"_key, std::move(value), std::nullopt));
    return;
  }
  layer* lyr = resolve_layer(gs, scene_name_, toggle.layer_key);
  if (!lyr || !gs.editor_manager)
    return;
  const bool current = toggle.field.id == "locked"_key.id ? lyr->locked() : lyr->visible();
  dynamic value;
  value[toggle.field] = !current;
  gs.editor_manager->execute(
      gs, std::make_unique<set_layer_field_command>(scene_name_, toggle.layer_key, toggle.field, std::move(value)));
}

// ── Event routing ────────────────────────────────────────────────────────────

void hierarchy_window::on_event(key_t widget_id, key_t event_name, const dynamic& payload) {
  event_manager_ptr em;
  {
    auto sess = wish::context_wlock{*sync_ctx_};
    dispatch_scope scope{*sess};
    auto& gs = static_cast<context&>(*sess);
    em = gs.event_manager;

    if (widget_id == window_id_ && event_name == "closed"_key) {
      remove_internal_objects();
      return;
    }
    if (widget_id == scene_root_id_ && event_name == "clicked"_key) {
      // The scene root row selects the scene: the Inspector shows its fields.
      if (gs.editor_manager)
        gs.editor_manager->select_scene(scene_name_);
      last_selected_row_ = -1;
    } else if (widget_id == scene_root_id_ && event_name == "dropped"_key) {
      instantiate_dropped_prefab(gs, payload);
    } else if (widget_id == search_id_ && event_name == "changed"_key) {
      filter_ = payload.get_as<std::string>("value"_key, std::string{});
      refresh_from_scene(gs);
      return;
    }
    if (auto it = row_id_to_index_.find(widget_id); it != row_id_to_index_.end()) {
      const int32_t idx = it->second;
      if (event_name == "clicked"_key) {
        select_row(gs, idx, payload.get_as<bool>("ctrl"_key, false), payload.get_as<bool>("shift"_key, false));
      } else if (event_name == "activated"_key) {
        // Unity: double click frames the object in the Scene view.
        if (gs.editor_manager && rows_[static_cast<size_t>(idx)].target)
          gs.editor_manager->select(*rows_[static_cast<size_t>(idx)].target);
        else
          select_row(gs, idx, false, false);
        if (gs.editor_manager && rows_[static_cast<size_t>(idx)].target)
          gs.editor_manager->request_frame();
      } else if (event_name == "toggled"_key) {
        // Purely local UI state: no scene change, no rebuild needed (the
        // node already shows its new state).
        const auto& row = rows_[static_cast<size_t>(idx)];
        key_t own = row.is_layer ? row.layer_key : row.target->object_id;
        if (payload.get_as<bool>("open"_key, true))
          collapsed_.erase(own);
        else
          collapsed_.insert(own);
        return;
      } else if (event_name == "dropped"_key) {
        on_row_dropped(gs, idx, payload);
      } else {
        return;
      }
    } else if (auto mi = menu_items_.find(widget_id); mi != menu_items_.end() && event_name == "clicked"_key) {
      run_row_action(gs, mi->second);
    } else if (auto lt = layer_toggles_.find(widget_id); lt != layer_toggles_.end() && event_name == "clicked"_key) {
      toggle_layer_field(gs, lt->second);
    } else if (auto ci = create_menu_items_.find(widget_id); ci != create_menu_items_.end() &&
                                                              event_name == "clicked"_key) {
      create_object(gs, ci->second, std::nullopt);
    } else {
      return;
    }
  }
  // Lock released above -- safe to dispatch now: the subscribed handlers
  // re-acquire the session lock to rebuild (spec/09_editor/DESIGN.md
  // section 2, "Event delivery is enqueue-only").
  if (em)
    em->dispatch({"on_editor_scene_changed"_key, "on_editor_select_object"_key});
}

void hierarchy_window::select_row(context& gs, int32_t idx, bool ctrl, bool shift) {
  if (idx < 0 || static_cast<size_t>(idx) >= rows_.size() || !gs.editor_manager)
    return;
  const auto& row = rows_[static_cast<size_t>(idx)];
  if (row.is_layer && row.global)
    return; // the Globals root is a heading
  if (row.is_layer) {
    // A layer row selects the layer (Inspector) and makes it active
    // (spec/25_camera_parallax/DESIGN.md section 3.3).
    gs.editor_manager->run_on_click_release([em = gs.editor_manager.get(), scene = scene_name_,
                                                layer = row.layer_key] { em->select_layer(scene, layer); });
    last_selected_row_ = -1;
    return;
  }
  if (!row.target)
    return;

  if (shift && last_selected_row_ >= 0 && static_cast<size_t>(last_selected_row_) < rows_.size()) {
    int32_t lo = std::min(last_selected_row_, idx);
    int32_t hi = std::max(last_selected_row_, idx);
    const auto show = filter_mask();
    std::vector<object_ref> range;
    for (int32_t i = lo; i <= hi; ++i) {
      auto u = static_cast<size_t>(i);
      // Only rows the user can see: not filtered out, not inside a
      // collapsed subtree (Explorer/Finder semantics).
      if (rows_[u].target && show[u] && (!filter_.empty() || !hidden_by_collapse(u)))
        range.push_back(*rows_[u].target);
    }
    gs.editor_manager->run_on_click_release(
        [em = gs.editor_manager.get(), range = std::move(range)] { em->set_selection(range); });
    // The anchor stays put across a run of shift-clicks.
  } else if (ctrl) {
    gs.editor_manager->run_on_click_release(
        [em = gs.editor_manager.get(), target = *row.target] { em->toggle_selection(target); });
    last_selected_row_ = idx;
  } else {
    // A press on a row of a multi-selection keeps it, so it can be dragged as
    // a whole; double click (or a click elsewhere first) narrows it.
    if (!(gs.editor_manager->is_selected(*row.target) && gs.editor_manager->selected_objects().size() > 1))
      gs.editor_manager->run_on_click_release(
          [em = gs.editor_manager.get(), target = *row.target] { em->select(target); });
    last_selected_row_ = idx;
  }
}

void hierarchy_window::on_row_dropped(context& gs, int32_t target_idx_i, const dynamic& payload) {
  if (!gs.editor_manager || target_idx_i < 0 || static_cast<size_t>(target_idx_i) >= rows_.size())
    return;
  auto target_idx = static_cast<size_t>(target_idx_i);
  const hierarchy_row& target_row = rows_[target_idx];

  auto* type_f = payload.findField<std::string>("type"_key);
  auto* payload_f = payload.findField<std::string>("payload"_key);
  if (!type_f || *type_f != kRowDragType || !payload_f)
    return;
  if (payload_f->rfind("layer:", 0) == 0) {
    on_layer_dropped(gs, target_idx, payload_f->substr(6), payload.get_as<float>("rel_y"_key, 0.5f));
    return;
  }
  auto dragged_id = decode_dragged_object_id(*payload_f);
  if (!dragged_id)
    return;

  auto src_it = std::find_if(rows_.begin(), rows_.end(), [&](const hierarchy_row& r) {
    return !r.is_layer && r.target && r.target->object_id.id == dragged_id->id;
  });
  if (src_it == rows_.end())
    return;
  auto src_idx = static_cast<size_t>(src_it - rows_.begin());

  // A row's subtree is the contiguous run of rows after it with greater depth.
  auto subtree_end = [&](size_t i) {
    size_t end = i + 1;
    while (end < rows_.size() && rows_[end].depth > rows_[i].depth)
      ++end;
    return end;
  };
  if (target_idx == src_idx)
    return; // dropped onto itself

  // Dragging a selected row moves the whole selection, in the listed order.
  // A row inside another moved row's subtree travels with it.
  const bool drag_selection = gs.editor_manager->is_selected(*src_it->target);
  std::vector<size_t> moved;
  for (size_t i = 0; i < rows_.size(); ++i) {
    const hierarchy_row& r = rows_[i];
    const bool wanted = drag_selection ? r.target && gs.editor_manager->is_selected(*r.target) : i == src_idx;
    if (!wanted || !r.target || r.prefab_locked || r.layer_locked)
      continue;
    if (!moved.empty() && i < subtree_end(moved.back()))
      continue;
    moved.push_back(i);
  }
  // Never onto a moved row or under its own descendant.
  for (size_t i : moved)
    if (target_idx >= i && target_idx < subtree_end(i))
      return;
  if (moved.empty())
    return;

  // Where in the row the drop landed: the top/bottom quarter reorders as a
  // sibling before/after the row, the middle nests under it (layer rows
  // always take the objects as top-level children).
  const float rel_y = payload.get_as<float>("rel_y"_key, 0.5f);
  enum class place { before, after, child };
  place where = place::child;
  if (!target_row.is_layer)
    where = rel_y < 0.25f ? place::before : (rel_y > 0.75f ? place::after : place::child);

  key_t new_parent_layer = target_row.layer_key;
  std::optional<object_ref> new_parent_object;
  if (where == place::child)
    new_parent_object = target_row.is_layer ? std::nullopt : target_row.target;
  else
    new_parent_object = target_row.parent_object;

  // Final sibling order under the new parent (entry keys), with the moved
  // objects' fresh keys inserted at the drop position.
  std::vector<key_t> new_keys;
  for (size_t i = 0; i < moved.size(); ++i)
    new_keys.push_back(rmi::shared::generate_id());
  std::vector<key_t> order;
  bool inserted = false;
  auto insert_moved = [&] {
    order.insert(order.end(), new_keys.begin(), new_keys.end());
    inserted = true;
  };
  for (size_t i = 0; i < rows_.size(); ++i) {
    const hierarchy_row& r = rows_[i];
    if (r.is_layer || r.layer_key.id != new_parent_layer.id ||
        r.parent_object.has_value() != new_parent_object.has_value() ||
        (r.parent_object && !(*r.parent_object == *new_parent_object)))
      continue;
    if (where == place::before && i == target_idx)
      insert_moved();
    if (std::find(moved.begin(), moved.end(), i) == moved.end())
      order.push_back(r.own_key);
    if (where == place::after && i == target_idx)
      insert_moved();
  }
  if (!inserted)
    insert_moved();

  // Several objects move as one undo step; the order is set by the last one,
  // once every new key exists.
  const bool grouped =
      moved.size() > 1 && gs.editor_manager->begin_group("Move " + std::to_string(moved.size()) + " objects");
  for (size_t m = 0; m < moved.size(); ++m) {
    const hierarchy_row& r = rows_[moved[m]];
    auto cmd = std::make_unique<reparent_object_command>(
        *r.target, r.layer_key, r.parent_object, r.own_key, new_parent_layer, new_parent_object, new_keys[m]);
    if (m + 1 == moved.size())
      cmd->set_sibling_order(order);
    gs.editor_manager->execute(gs, std::move(cmd));
  }
  if (grouped)
    gs.editor_manager->end_group();
  // Keep the moved objects visible under their new parent.
  if (new_parent_object)
    collapsed_.erase(new_parent_object->object_id);
}

void hierarchy_window::on_layer_dropped(context& gs, size_t target_idx, const std::string& dragged, float rel_y) {
  if (!gs.editor_manager)
    return;
  hash_t id = 0;
  auto [ptr, ec] = std::from_chars(dragged.data(), dragged.data() + dragged.size(), id);
  if (ec != std::errc{} || ptr != dragged.data() + dragged.size())
    return;
  // The layer the drop landed on (an object row stands for its layer).
  const key_t target_layer = rows_[target_idx].layer_key;
  if (target_layer.id == id)
    return;
  // Layer order as listed now, then the dragged one moved before/after the target.
  std::vector<key_t> order;
  for (const auto& r : rows_)
    if (r.is_layer)
      order.push_back(r.layer_key);
  auto from = std::find_if(order.begin(), order.end(), [&](key_t k) { return k.id == id; });
  if (from == order.end())
    return;
  const key_t moved = *from;
  order.erase(from);
  auto to = std::find_if(order.begin(), order.end(), [&](key_t k) { return k.id == target_layer.id; });
  if (to == order.end())
    return;
  const bool after = rows_[target_idx].is_layer ? rel_y > 0.5f : true;
  if (after)
    ++to;
  const size_t new_index = static_cast<size_t>(to - order.begin());
  gs.editor_manager->execute(gs, std::make_unique<reorder_layer_command>(scene_name_, moved, new_index));
}

void hierarchy_window::create_object(context& gs, size_t choice, std::optional<int32_t> parent_row) {
  if (!gs.editor_manager || choice >= create_choices_.size())
    return;
  key_t parent_layer{0U};
  std::optional<object_ref> parent_object;

  std::optional<object_ref> anchor;
  if (parent_row && *parent_row >= 0 && static_cast<size_t>(*parent_row) < rows_.size()) {
    const auto& row = rows_[static_cast<size_t>(*parent_row)];
    parent_layer = row.layer_key;
    parent_object = row.target; // unset for a layer: top level of that layer
  } else if ((anchor = gs.editor_manager->current_selection())) {
    // Unity: the + menu creates under the selected object.
    auto row_it = std::find_if(rows_.begin(), rows_.end(), [&](const hierarchy_row& r) {
      return r.target && *r.target == *anchor;
    });
    if (row_it != rows_.end()) {
      parent_layer = row_it->layer_key;
      parent_object = row_it->target;
    }
  }
  if (parent_layer.id != 0U && is_sketch_layer(gs, scene_name_, parent_layer)) {
    // A sketch layer holds sketch elements, never objects: use a game layer.
    parent_layer = key_t{0U};
    parent_object.reset();
  }
  if (parent_layer.id == 0U) {
    // Nothing selected: the active layer (spec/25_camera_parallax/DESIGN.md
    // section 3.3), which falls back to the scene's first layer.
    if (auto active = gs.editor_manager->active_layer(gs, scene_name_))
      if (!is_sketch_layer(gs, scene_name_, *active))
        parent_layer = *active;
    if (parent_layer.id == 0U)
      for (const auto& r : rows_)
        if (r.is_layer && !r.is_sketch) {
          parent_layer = r.layer_key;
          break;
        }
    if (parent_layer.id == 0U)
      return; // no game layer to create into
  }
  if (parent_object)
    collapsed_.erase(parent_object->object_id);

  if (auto created = instantiate_object_template(
          gs, create_choices_[choice].tmpl, scene_name_, parent_layer, parent_object))
    gs.editor_manager->select(*created);
}

void hierarchy_window::remove_selected(context& gs) {
  if (!gs.editor_manager)
    return;
  auto selected = gs.editor_manager->selected_objects();
  if (selected.empty()) {
    // A selected layer row: Delete removes the layer (undoable, with its content).
    if (auto layer_sel = gs.editor_manager->selected_layer()) {
      gs.editor_manager->execute(gs, std::make_unique<remove_layer_command>(layer_sel->first, layer_sel->second));
      gs.editor_manager->clear_selection();
    }
    return;
  }
  std::vector<size_t> selected_indices;
  for (const auto& ref : selected) {
    auto it = std::find_if(rows_.begin(), rows_.end(), [&](const hierarchy_row& r) {
      return r.target && *r.target == ref;
    });
    if (it != rows_.end())
      selected_indices.push_back(static_cast<size_t>(it - rows_.begin()));
  }
  gs.editor_manager->clear_selection();

  // Skip a row inside another selected row's subtree: the ancestor's
  // remove_object_command already deletes it.
  for (size_t idx : selected_indices) {
    bool covered = false;
    for (size_t other : selected_indices) {
      if (other == idx)
        continue;
      size_t subtree_end = other + 1;
      while (subtree_end < rows_.size() && rows_[subtree_end].depth > rows_[other].depth)
        ++subtree_end;
      if (idx > other && idx < subtree_end) {
        covered = true;
        break;
      }
    }
    if (covered)
      continue;
    const auto& row = rows_[idx];
    gs.editor_manager->execute(
        gs, std::make_unique<remove_object_command>(*row.target, row.layer_key, row.parent_object, row.own_key));
  }
}

void hierarchy_window::duplicate_selected(context& gs) {
  auto selected = gs.editor_manager->selected_objects();
  std::vector<object_ref> clones;
  for (const auto& ref : selected) {
    auto loc = locate_object(gs, ref);
    if (!loc)
      continue;
    auto cmd = std::make_unique<duplicate_object_command>(ref, *loc);
    auto* raw = cmd.get();
    if (gs.editor_manager->execute(gs, std::move(cmd)) && raw->created_id().id)
      clones.push_back(object_ref{ref.scene_name, raw->created_id()});
  }
  if (!clones.empty())
    gs.editor_manager->set_selection(std::move(clones));
}

void hierarchy_window::run_row_action(context& gs, const menu_binding& binding) {
  if (!gs.editor_manager || binding.row < 0 || static_cast<size_t>(binding.row) >= rows_.size())
    return;
  const auto& row = rows_[static_cast<size_t>(binding.row)];
  if (row.is_layer && (binding.action == row_action::rename || binding.action == row_action::remove)) {
    gs.editor_manager->select_layer(scene_name_, row.layer_key);
    if (binding.action == row_action::remove)
      remove_selected(gs);
    return; // rename: the layer is selected, its Name field is in the Inspector
  }
  // Acting on a row that isn't part of the selection selects it first
  // (Explorer/Unity right-click semantics).
  if (row.target && !gs.editor_manager->is_selected(*row.target) && binding.action != row_action::create_child)
    gs.editor_manager->select(*row.target);
  switch (binding.action) {
  case row_action::create_child:
    create_object(gs, binding.choice, binding.row);
    break;
  case row_action::rename:
    gs.editor_manager->request_rename();
    break;
  case row_action::duplicate:
    duplicate_selected(gs);
    break;
  case row_action::remove:
    remove_selected(gs);
    break;
  case row_action::frame:
    gs.editor_manager->request_frame();
    break;
  case row_action::add_occluder:
    if (row.target)
      gs.editor_manager->execute(gs, std::make_unique<add_component_command>(*row.target, "OccluderComponent"_key));
    break;
  case row_action::create_prefab:
  case row_action::open_prefab:
  case row_action::apply_prefab:
  case row_action::revert_prefab:
  case row_action::unpack_prefab:
  case row_action::unpack_prefab_completely:
    if (row.target)
      run_prefab_action(gs, binding.action, *row.target);
    break;
  }
}

void hierarchy_window::run_prefab_action(context& gs, row_action action, const object_ref& target) {
  object* obj = resolve_object(gs, target);
  if (!obj)
    return;
  if (action == row_action::create_prefab) {
    const std::string path = unique_prefab_path(gs.resource_dir, "prefabs", obj->get_as<std::string>("name"_key));
    gs.editor_manager->execute(gs, std::make_unique<create_prefab_command>(target, path, false));
    return;
  }
  auto loc = locate_prefab_node(*obj);
  if (!loc)
    return;
  object& inst = *loc->outermost;
  const object_ref inst_ref{target.scene_name, inst.id()};
  const std::string prefab = find_prefab_instance(inst)->prefab_path();
  switch (action) {
  case row_action::open_prefab:
    try {
      // The prefab this row itself is an instance of, else the outermost's.
      auto* own = find_prefab_instance(*obj);
      open_prefab_scene(gs, own ? own->prefab_path() : prefab);
    } catch (const std::exception& e) {
      log_error(kLogEditor, std::string("cannot open prefab: ") + e.what());
    }
    break;
  case row_action::apply_prefab:
    gs.editor_manager->execute(gs, std::make_unique<apply_prefab_command>(inst_ref, prefab, inst_ref, override_filter{}));
    break;
  case row_action::revert_prefab:
    gs.editor_manager->execute(gs, std::make_unique<revert_prefab_command>(inst_ref, inst_ref, override_filter{}));
    break;
  case row_action::unpack_prefab:
  case row_action::unpack_prefab_completely:
    gs.editor_manager->execute(
        gs, std::make_unique<unpack_prefab_command>(inst_ref, action == row_action::unpack_prefab_completely));
    break;
  default:
    break;
  }
}

void hierarchy_window::instantiate_dropped_prefab(context& gs, const dynamic& payload) {
  if (!gs.editor_manager || payload.get_as<std::string>("type"_key, std::string{}) != "GenieAsset")
    return;
  const std::string text = payload.get_as<std::string>("payload"_key, std::string{});
  const auto bar = text.find('|');
  if (bar == std::string::npos || text.substr(0, bar) != "PrefabAsset")
    return;
  key_t layer_key{0U};
  for (const auto& r : rows_)
    if (r.is_layer && !r.is_sketch) {
      layer_key = r.layer_key;
      break;
    }
  if (layer_key.id == 0U)
    return;
  drop_link_scope link_scope(gs, scene_name_, text.substr(bar + 1)); // spec/36 section 6.6
  auto cmd = std::make_unique<instantiate_prefab_command>(
      text.substr(bar + 1), scene_name_, layer_key, std::nullopt, std::string{}, std::nullopt);
  auto* raw = cmd.get();
  if (gs.editor_manager->execute(gs, std::move(cmd)) && raw->created_id().id != 0U)
    gs.editor_manager->select(object_ref{scene_name_, raw->created_id()});
}

void hierarchy_window::populate_create_choices(context& gs) {
  create_menu_items_.clear();
  create_choices_.clear();
  create_groups_.clear();
  for (auto& [category, list] : object_create_choices(gs.project_dir, gs.resource_dir)) {
    std::vector<size_t> indices;
    for (auto& choice : list) {
      indices.push_back(create_choices_.size());
      create_choices_.push_back(std::move(choice));
    }
    create_groups_.emplace_back(category, std::move(indices));
  }
  if (!btn_create_ptr_)
    return;
  auto& c = ctx();
  create_menu_elements_.clear(c, gs);
  std::string base_path = internal_root_key_ + ".vbox.toolbar.btn_create";
  auto menus = dynamic_ptr{key_t{0U}, {}};
  int32_t ci = 0;
  for (auto& [category, indices] : create_groups_) {
    auto menu = create_menu_elements_.stamp(c, gs, "Menu"_key, base_path + ".cat" + std::to_string(ci));
    menu["label"_key] = category;
    menu["order"_key] = ci;
    auto items = dynamic_ptr{key_t{0U}, {}};
    int32_t ii = 0;
    for (size_t idx : indices) {
      const auto& choice = create_choices_[idx];
      auto item = create_menu_elements_.stamp(
          c, gs, "MenuItem"_key, base_path + ".cat" + std::to_string(ci) + ".item" + std::to_string(ii));
      item["label"_key] = choice.label;
      item["icon"_key] = choice.icon;
      item["order"_key] = ii;
      create_menu_items_[element_id(item)] = idx;
      (*items)[static_cast<size_t>(ii++)] = dynamic_ptr{item};
    }
    menu["children"_key] = items;
    menu->refresh_children_order();
    (*menus)[static_cast<size_t>(ci++)] = dynamic_ptr{menu};
  }
  (*btn_create_ptr_)["children"_key] = menus;
  btn_create_ptr_->refresh_children_order();
}

// ── registration ──────────────────────────────────────────────────────────────

void register_hierarchy_window() {
  auto proto = dynamic_ptr{"HierarchyWindow"_rkey, {}};
  proto->addField(
      "scene"_rkey,
      field{
          std::string{},
          attr<DisplayName>("Scene"),
          attr<Description>("Name of the loaded scene to visualize."),
          attr<Category>("Content")});
  proto->addMethod(
      "__setter"_rkey,
      method{[](dynamic& s, const dynamic& p) -> dynamic { return static_cast<hierarchy_window&>(s).on_set(p); }});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("HierarchyWindow"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Unity/Godot-style scene hierarchy window: visualizes the scene tree, "
      "selects objects, and creates/removes objects. See spec/09_editor/DESIGN.md."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      key_t{0U},
      dynamic::make_factory<hierarchy_window>("genie"_key, "HierarchyWindow"_key));
}

} // namespace bdg::genie
