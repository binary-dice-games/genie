// MIT License © 2026 Binary Dice Games
/// @file hierarchy_window.cpp
/// @brief Implementation of the HierarchyWindow form.
#include "src/imgui/ui_scale.hpp"
#include "src/editor/hierarchy_window.hpp"
#include "src/editor/editor_ui_util.hpp"
#include "src/editor/scene_edits.hpp"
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
#include <string>
#include <unordered_set>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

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
        "tree": { "type": "VerticalLayout", "scroll": true, "height": -1, "order": 1, "drop_type": "GenieAsset" }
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
  tree.with("vbox.tree", [&](const auto& e) { 
    tree_ptr_ = e;
    tree_id_ = element_id(e);
  });

  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  auto& gs = static_cast<context&>(sess());
  auto* scene_f = findField<std::string>("scene"_key);
  scene_name_ = scene_f ? key_t{*scene_f} : key_t{};

  // The class registry never changes after register_engine_classes(), so
  // the + menu is built once (after the merge above: it grows elements
  // under btn_create's path).
  populate_create_choices(gs);

  if (gs.event_manager) {
    auto on_change = [this](context& gs, const event&) { refresh_from_scene(gs); };
    scene_changed_sub_ = subscribe_locked(gs, sync_ctx_, "on_editor_scene_changed"_key, on_change);
    select_sub_ = subscribe_locked(gs, sync_ctx_, "on_editor_select_object"_key,
                                   [this](context& gs, const event&) { refresh_selection(gs); });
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

void hierarchy_window::collect_rows(std::vector<hierarchy_row>& rows, object& obj, key_t own_key, key_t layer_key,
                                    std::optional<object_ref> parent_object, int depth) {
  auto id = obj.id();
  const auto children = ordered_objects(obj.findField<dynamic_ptr>("children"_key));

  hierarchy_row row;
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
  root.heading = true;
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
    for (auto& [k, obj] : ordered_objects(lyr.findField<dynamic_ptr>("objects"_key)))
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
  // Only the active layer: the Layers panel picks it, and so does selecting an
  // object (editor_manager::active_layer()).
  const auto active = gs.editor_manager ? gs.editor_manager->active_layer(gs, scene_name_) : std::nullopt;
  const layer* lyr = active ? resolve_layer(gs, scene_name_, *active) : nullptr;
  if (lyr) {
    for (auto& [k, obj] : ordered_objects(lyr->findField<dynamic_ptr>("objects"_key)))
      collect_rows(rows, *obj, k, *active, std::nullopt, 0);
    for (auto& row : rows)
      row.layer_locked = lyr->locked();
  }
  if (const key_t shown = lyr ? *active : key_t{0U}; shown.id != shown_layer_.id) {
    shown_layer_ = shown;
    last_selected_row_ = -1; // a row of the previous layer
  }
  std::string layer_name;
  if (lyr)
    layer_name = lyr->get_as<std::string>("name"_key, std::string{});
  if (lyr && layer_name.empty())
    layer_name = lookup_registered_key_name(active->id).value_or(std::string{});
  if (search_ptr_)
    search_ptr_["hint"_key] = layer_name.empty() ? std::string{"Search"} : "Search " + layer_name;
  if (gs.editor_manager && gs.editor_manager->ui_attached() &&
      gs.editor_manager->current_play_state(gs) !=
          editor_manager::play_state::editing)
    collect_global_rows(gs, rows);
  const std::vector<hierarchy_row> previous = std::move(rows_);
  rows_ = std::move(rows);

  std::vector<bool> selected;
  reveal_selection(gs, selected);

  // Rebuilding costs a tree of widgets, far too much for every scene edit
  // (each keystroke in a text field is one): only when what the tree shows
  // changed. A rename or another selection just updates its rows.
  std::string signature = tree_signature();
  if (signature == built_signature_ && previous.size() == rows_.size()) {
    bool renamed_under_filter = false;
    for (size_t i = 0; i < rows_.size(); ++i) {
      rows_[i].node = previous[i].node;
      rows_[i].menu = previous[i].menu;
      if (rows_[i].name == previous[i].name)
        continue;
      renamed_under_filter = renamed_under_filter || !filter_.empty();
      if (rows_[i].node)
        (*rows_[i].node)["label"_key] = row_label(rows_[i]);
    }
    if (!renamed_under_filter) {
      mark_selected(selected);
      return;
    }
  }
  built_signature_ = std::move(signature);
  rebuild_tree(gs, selected);
}

bool hierarchy_window::reveal_selection(const context& gs, std::vector<bool>& selected) {
  std::unordered_set<uint64_t> refs;
  auto ref_key = [](const object_ref& ref) { return uint64_t{ref.scene_name.id} << 32 | ref.object_id.id; };
  if (gs.editor_manager)
    for (const auto& ref : gs.editor_manager->selected_objects())
      refs.insert(ref_key(ref));
  selected.assign(rows_.size(), false);
  // rows_ is DFS pre-order, so a row's ancestors are the nearest preceding
  // rows of each smaller depth.
  bool stale = false;
  size_t found = 0;
  for (size_t i = 0; i < rows_.size() && found < refs.size(); ++i) {
    if (!rows_[i].target || !refs.count(ref_key(*rows_[i].target)))
      continue;
    selected[i] = true;
    ++found;
    int depth = rows_[i].depth;
    for (size_t j = i; j-- > 0 && depth > 0;) {
      if (rows_[j].depth < depth) {
        stale = collapsed_.erase(rows_[j].key()) > 0 || stale;
        depth = rows_[j].depth;
      }
    }
  }
  return stale || found < refs.size();
}

void hierarchy_window::mark_selected(const std::vector<bool>& selected) {
  for (size_t i = 0; i < rows_.size(); ++i)
    if (rows_[i].node && rows_[i].node->get_as<bool>("selected"_key, false) != selected[i])
      (*rows_[i].node)["selected"_key] = static_cast<bool>(selected[i]);
}

void hierarchy_window::refresh_selection(context& gs) {
  // While playing, scripts change the scene without an event: read it again.
  // Selecting an object of another layer shows that layer.
  const auto& em = gs.editor_manager;
  const auto active = em ? em->active_layer(gs, scene_name_) : std::nullopt;
  std::vector<bool> selected;
  if (!tree_ptr_ || !active || active->id != shown_layer_.id ||
      em->current_play_state(gs) != editor_manager::play_state::editing || reveal_selection(gs, selected))
    refresh_from_scene(gs);
  else
    mark_selected(selected);
}

std::string hierarchy_window::row_label(const hierarchy_row& row) {
  std::string label = row.name.empty() ? std::string{"(unnamed)"} : row.name;
  if (row.agent_read_only)
    label += "  [AI: read-only]";
  return label;
}

std::string hierarchy_window::tree_signature() const {
  std::string out;
  auto add = [&](const auto&... values) { ((out += std::to_string(values) + ","), ...); };
  auto text = [&](const std::string& value) { out += std::to_string(value.size()) + ":" + value; };
  add(scene_name_.id, create_choices_.size());
  text(filter_);
  add(shown_layer_.id);
  for (const auto& row : rows_) {
    add(row.heading, row.layer_key.id, row.own_key.id, row.depth, row.has_children,
        row.prefab_locked, row.agent_read_only, row.layer_locked, row.object_visible, row.global,
        row.target ? row.target->object_id.id : 0U, row.parent_object ? row.parent_object->object_id.id : 0U,
        collapsed_.count(row.key()));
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
    if (rows_[i].heading || lowercase(rows_[i].name).find(needle) == std::string::npos)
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
      if (collapsed_.count(rows_[j].key()))
        return true;
      depth = rows_[j].depth;
    }
  }
  return false;
}

void hierarchy_window::fill_context_menu(context& gs, int32_t row) {
  auto& c = ctx();
  const auto& menu_row = rows_[static_cast<size_t>(row)];
  wish::ui_element_ptr menu = menu_row.menu;
  if (!menu)
    return;
  if (filled_menu_ && filled_menu_ != menu) {
    (*filled_menu_)["children"_key] = dynamic_ptr{key_t{0U}, {}};
    filled_menu_->refresh_children_order();
  }
  menu_elements_.clear(c, gs);
  menu_items_.clear();
  filled_menu_ = menu;
  filled_menu_row_ = menu_row.key();

  const std::string path = menu->as<std::string>("__path__"_key);
  auto items = dynamic_ptr{key_t{0U}, {}};
  int32_t order = 0;
  auto add = [&](wish::ui_element_ptr e) {
    e["order"_key] = order;
    (*items)[static_cast<size_t>(order++)] = dynamic_ptr{e};
  };

  // A locked layer's rows only offer Frame Selected (nothing that edits).
  if (menu_row.layer_locked) {
    if (menu_row.target) {
      auto e = menu_elements_.stamp(c, gs, "MenuItem"_key, path + ".frame");
      e["label"_key] = std::string{"Frame Selected"};
      e["icon"_key] = genie_icon("frame");
      e["shortcut"_key] = std::string{"F"};
      menu_items_[element_id(e)] = menu_binding{row_action::frame, row, 0};
      add(e);
    }
    menu["children"_key] = items;
    menu->refresh_children_order();
    return;
  }

  // Create Child > <category> > <class>
  auto create = menu_elements_.stamp(c, gs, "Menu"_key, path + ".create");
  create["label"_key] = std::string{"Create Child"};
  auto cats = dynamic_ptr{key_t{0U}, {}};
  int32_t ci = 0;
  for (auto& [category, indices] : create_groups_) {
    auto cat = menu_elements_.stamp(c, gs, "Menu"_key, path + ".create.c" + std::to_string(ci));
    cat["label"_key] = category;
    cat["order"_key] = ci;
    auto cat_items = dynamic_ptr{key_t{0U}, {}};
    int32_t ii = 0;
    for (size_t idx : indices) {
      const auto& choice = create_choices_[idx];
      auto item = menu_elements_.stamp(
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
    auto e = menu_elements_.stamp(c, gs, "MenuItem"_key, path + "." + key);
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
      auto prefab = menu_elements_.stamp(c, gs, "Menu"_key, path + ".prefab");
      prefab["label"_key] = std::string{"Prefab"};
      prefab["icon"_key] = genie_icon("prefab");
      auto prefab_items = dynamic_ptr{key_t{0U}, {}};
      int32_t pi = 0;
      auto sub = [&](const char* key, const char* label, row_action a) {
        auto e = menu_elements_.stamp(c, gs, "MenuItem"_key, path + ".prefab." + key);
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
}

void hierarchy_window::rebuild_tree(context& gs, const std::vector<bool>& selected) {
  auto& c = ctx();
  tree_elements_.clear(c, gs);
  menu_elements_.clear(c, gs);
  filled_menu_ = wish::ui_element_ptr{};
  row_id_to_index_.clear();
  menu_id_to_row_.clear();
  menu_items_.clear();
  visibility_buttons_.clear();

  const std::string base = internal_root_key_ + ".vbox.tree";
  const auto show = filter_mask();
  const bool filtering = !filter_.empty();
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
  bool any_object = false;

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
    if (!row.agent_description.empty() || row.agent_read_only) {
      std::string tip = row.agent_description;
      if (row.agent_read_only)
        tip += std::string{tip.empty() ? "" : "\n\n"} + "Agent Access: ReadOnly - AI agents cannot change this object or anything under it.";
      node["tooltip"_key] = tip;
    }
    node["open_on_arrow"_key] = true;
    node["double_click_toggles"_key] = false;
    node["leaf"_key] = !row.has_children;
    node["open"_key] = filtering || !collapsed_.count(row.key());
    node["selected"_key] = static_cast<bool>(selected[i]);
    any_object = any_object || !row.global;
    // Every row is a drag source and a drop target (beside or under it), but
    // not in a locked layer.
    if (!row.layer_locked) {
      // Object rows move; Assets-panel tiles create (asset_drop.hpp).
      node["drop_type"_key] = std::string{kSceneRowDragType} + ",GenieAsset";
      node["drop_zones"_key] = true; // insertion line vs box feedback
    }
    if (row.target) {
      // A prefab's own node cannot be moved (spec/24_prefabs D5): no drag.
      if (!row.prefab_locked && !row.layer_locked) {
        node["drag_type"_key] = std::string{kSceneRowDragType};
        node["drag_payload"_key] = std::to_string(row.target->object_id.id);
      }
      if (!row.prefab_path.empty())
        node["tooltip"_key] = "Prefab instance: " + row.prefab_path;
      else if (row.prefab_locked)
        node["tooltip"_key] = std::string{"Part of a prefab instance"};
    }
    row_id_to_index_[element_id(node)] = static_cast<int32_t>(i);

    auto node_children = dynamic_ptr{key_t{0U}, {}};
    if (!row.global && row.target) { // the play-mode Globals are not structurally editable
      auto menu = tree_elements_.stamp(c, gs, "ContextMenu"_key, path + ".menu");
      menu["lazy"_key] = true;
      menu["order"_key] = -1;
      menu_id_to_row_[element_id(menu)] = static_cast<int32_t>(i);
      row.menu = menu;
      (*node_children)[size_t{0}] = dynamic_ptr{menu};
    }
    const int32_t first_child_order = row.global ? 1 : 2; // after the eye
    if (!row.global)
      add_object_buttons(gs, path, row, node_children);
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
  if (!any_object) {
    // Say why the panel is empty.
    auto hint = tree_elements_.stamp(c, gs, "Label"_key, base + ".hint");
    hint["text"_key] = std::string{shown_layer_.id == 0U                              ? "No layer"
                                   : is_sketch_layer(gs, scene_name_, shown_layer_) ? "Sketch layer: no objects"
                                   : filtering                                       ? "No match in this layer"
                                                                                     : "No objects in this layer"};
    hint["order"_key] = -1;
    (*root_children)[static_cast<size_t>(stack.front().next_order)] = dynamic_ptr{hint};
  }
  tree_ptr_["children"_key] = root_children;
  tree_ptr_->refresh_children_order();

  // A menu that is open stays open.
  for (size_t i = 0; filled_menu_row_.id != 0U && i < rows_.size(); ++i) {
    if (rows_[i].menu && rows_[i].key().id == filled_menu_row_.id) {
      fill_context_menu(gs, static_cast<int32_t>(i));
      break;
    }
  }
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
  visibility_buttons_[element_id(b)] = *row.target;
  (*children)[size_t{1}] = dynamic_ptr{b};
}

void hierarchy_window::toggle_visible(context& gs, const object_ref& target) {
  object* obj = resolve_object(gs, target);
  if (!obj || !gs.editor_manager)
    return;
  dynamic value;
  value["visible"_key] = !obj->visible();
  gs.editor_manager->execute(
      gs, std::make_unique<set_field_command>(target, "visible"_key, std::move(value), std::nullopt));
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
    if (widget_id == search_id_ && event_name == "changed"_key) {
      filter_ = payload.get_as<std::string>("value"_key, std::string{});
      refresh_from_scene(gs);
      return;
    }
    if (widget_id == tree_id_ && event_name == "dropped"_key) {
      // Below the rows: a new top-level object of the shown layer.
      if (payload.get_as<std::string>("type"_key, std::string{}) == "GenieAsset")
        create_from_dropped_asset(gs, {shown_layer_, std::nullopt, std::nullopt}, payload);
    } else if (auto it = row_id_to_index_.find(widget_id); it != row_id_to_index_.end()) {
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
        if (payload.get_as<bool>("open"_key, true))
          collapsed_.erase(row.key());
        else
          collapsed_.insert(row.key());
        return;
      } else if (event_name == "dropped"_key) {
        on_row_dropped(gs, idx, payload);
      } else {
        return;
      }
    } else if (auto menu = menu_id_to_row_.find(widget_id); menu != menu_id_to_row_.end()) {
      if (event_name == "opening"_key) {
        fill_context_menu(gs, menu->second);
        gs.dirty.store(wish::kDirtySettleFrames, std::memory_order_release);
      }
      return;
    } else if (auto mi = menu_items_.find(widget_id); mi != menu_items_.end() && event_name == "clicked"_key) {
      run_row_action(gs, menu_binding{mi->second});
    } else if (auto eye = visibility_buttons_.find(widget_id);
               eye != visibility_buttons_.end() && event_name == "clicked"_key) {
      toggle_visible(gs, object_ref{eye->second});
    } else if (auto ci = create_menu_items_.find(widget_id); ci != create_menu_items_.end() &&
                                                              event_name == "clicked"_key) {
      create_under_selection(gs, scene_name_, create_choices_[ci->second].tmpl);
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
  if (!row.target)
    return; // the Globals heading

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

void hierarchy_window::on_row_dropped(context& gs, int32_t target_idx, const dynamic& payload) {
  const hierarchy_row& target = rows_[static_cast<size_t>(target_idx)];
  const std::string type = payload.get_as<std::string>("type"_key, std::string{});
  if (target.global || !target.target || (type != kSceneRowDragType && type != "GenieAsset"))
    return;
  // The top/bottom quarter of the row places beside it, the middle nests.
  const float rel_y = payload.get_as<float>("rel_y"_key, 0.5f);
  const auto where = rel_y < 0.25f  ? object_drop::place::before
                     : rel_y > 0.75f ? object_drop::place::after
                                     : object_drop::place::inside;
  if (type == "GenieAsset") {
    const object_drop drop{target.layer_key, target.target, where};
    const key_t key = target.key(); // the rows are rebuilt below
    const bool inside = where == object_drop::place::inside;
    asset_drop_target at{drop.layer_key, inside ? drop.object : std::nullopt, std::nullopt};
    // One undo step: created, then moved beside the row.
    const bool own_group = gs.editor_manager->begin_group("Add Asset");
    if (create_from_dropped_asset(gs, at, payload, inside ? std::nullopt : std::optional{drop}) && inside)
      collapsed_.erase(key);
    if (own_group)
      gs.editor_manager->end_group();
    return;
  }
  const auto dragged = decode_dragged_object_id(payload.get_as<std::string>("payload"_key, std::string{}));
  if (!dragged)
    return; // e.g. a layer
  // Keep the moved objects visible under their new parent.
  if (move_dragged_objects(gs, scene_name_, *dragged, {target.layer_key, target.target, where}) &&
      where == object_drop::place::inside)
    collapsed_.erase(target.key());
}

bool hierarchy_window::create_from_dropped_asset(context& gs, const asset_drop_target& at, const dynamic& payload,
    const std::optional<object_drop>& beside) {
  const auto asset = parse_asset_payload(payload.get_as<std::string>("payload"_key, std::string{}));
  if (!asset || !gs.editor_manager || at.layer_key.id == 0U)
    return false;
  const auto created = create_from_asset(gs, scene_name_, *asset, at);
  if (!created)
    return false;
  if (beside)
    move_dragged_objects(gs, scene_name_, created->object_id, *beside);
  gs.editor_manager->select(*created);
  return true;
}

void hierarchy_window::create_child(context& gs, size_t choice, const hierarchy_row& parent) {
  if (!gs.editor_manager || choice >= create_choices_.size() || !parent.target)
    return;
  if (auto created = instantiate_object_template(
          gs, create_choices_[choice].tmpl, scene_name_, parent.layer_key, parent.target))
    gs.editor_manager->select(*created);
}

void hierarchy_window::run_row_action(context& gs, const menu_binding& binding) {
  if (!gs.editor_manager || binding.row < 0 || static_cast<size_t>(binding.row) >= rows_.size())
    return;
  const auto& row = rows_[static_cast<size_t>(binding.row)];
  // Acting on a row that isn't part of the selection selects it first
  // (Explorer/Unity right-click semantics).
  if (row.target && !gs.editor_manager->is_selected(*row.target) && binding.action != row_action::create_child)
    gs.editor_manager->select(*row.target);
  switch (binding.action) {
  case row_action::create_child:
    create_child(gs, binding.choice, row);
    break;
  case row_action::rename:
    gs.editor_manager->request_rename();
    break;
  case row_action::duplicate:
    duplicate_selection(gs);
    break;
  case row_action::remove:
    delete_selection(gs);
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
      "Unity/Godot-style scene hierarchy window: shows the active layer's objects, "
      "selects objects, and creates/removes objects. See spec/09_editor/DESIGN.md."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      key_t{0U},
      dynamic::make_factory<hierarchy_window>("genie"_key, "HierarchyWindow"_key));
}

} // namespace bdg::genie
