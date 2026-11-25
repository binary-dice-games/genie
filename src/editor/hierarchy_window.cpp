// MIT License © 2026 Binary Dice Games
/// @file hierarchy_window.cpp
/// @brief Implementation of the HierarchyWindow form.
#include "src/editor/hierarchy_window.hpp"

#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"

#include "src/bison/bison_common.hpp"
#include "src/rmi/shared/ids.hpp"

#include <ui/ui_importer.hpp>

#include <algorithm>
#include <charconv>
#include <tuple>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

template <typename Element>
key_t wish_id_of(const Element& element) {
  return element->template as<key_t>("__wish_id"_key);
}

bool same_object(const std::optional<object_ref>& a, const std::optional<object_ref>& b) {
  if (!a || !b)
    return false;
  return *a == *b;
}

// Walks a registered "genie"-namespace class's PARENT chain, transitively,
// to determine whether @p klass *is* "Object"_key or descends from it
// (directly or indirectly) -- unlike inspector_window.cpp's single-level
// PARENT check for direct Component subclasses, an Object descendant may
// itself be subclassed further (see object.hpp's "Subclassing for
// scripting/extension" doc comment), so a one-level check isn't enough to
// find every entry the Hierarchy window's "Create" picker should offer.
bool class_inherits_from_object(const auto& genie_classes, key_t klass) {
  static const key_t kObjectClass{"Object"};
  key_t cur = klass;
  while (cur.id != 0U) {
    if (cur.id == kObjectClass.id)
      return true;
    auto it = genie_classes.find(cur);
    if (it == genie_classes.end() || !it->second)
      return false;
    cur = it->second->template as<key_t>(dynamic::PARENT);
  }
  return false;
}

// wish drag_type/drop_type tag for reparenting via the Hierarchy window's own
// rows (see hierarchy_window.hpp's "Reparenting via drag-and-drop" section).
// Never leaves this file -- purely an internal convention between this
// window's own drag sources and drop targets.
constexpr const char* kRowDragType = "HierarchyObject";

// Decodes a row's own drag_payload (an object's stable id, encoded as a
// decimal string by rebuild_table_rows()) back into a key_t. Returns
// nullopt for anything that isn't a clean, fully-consumed unsigned integer.
std::optional<key_t> decode_dragged_object_id(const std::string& payload) {
  uint32_t id = 0;
  auto [ptr, ec] = std::from_chars(payload.data(), payload.data() + payload.size(), id);
  if (ec != std::errc{} || ptr != payload.data() + payload.size())
    return std::nullopt;
  return key_t{id};
}

// TableColumns are stored as NAMED children so dynamic::clear() on the
// children dynamic (rebuild_table_rows()) removes only the indexed row
// entries -- mirrors FileDialog's kDialogLayout comment. ImGuiTableFlags:
// ScrollY(1<<25=33554432). The fill-height table ("outer_height": -1) also
// needs a matching "height": -1 hint, so its enclosing VerticalLayout gives it
// the remaining space; without it wish measures the table as 0 tall and it
// never shows (see measure_table() in extern/wish/src/imgui/imgui_layout.cpp).
// pos_x/pos_y placed to the right of app/demo_client.cpp's demo window (840
// wide, no explicit position of its own) so the two don't default to
// overlapping each other's screen position (ImGuiCond_FirstUseEver -- see
// render_window()'s own comment -- so a user who later drags this window
// keeps that position across a restart).
constexpr const char* kHierarchyLayout = R"({
  "type": "Window",
  "title": "Hierarchy",
  "width": 320, "height": 480,
  "pos_x": 900, "pos_y": 40,
  "children": {
    "vbox": {
      "type": "VerticalLayout",
      "children": {
        "toolbar": {
          "type": "HorizontalLayout",
          "spacing": 8.0,
          "children": {
            "btn_create": { "type": "MenuButton", "label": "Create" },
            "btn_remove": { "type": "Button", "label": "Remove", "width": 90 }
          }
        },
        "tree_table": {
          "type": "Table",
          "columns": 1,
          "flags": 33554432,
          "outer_height": -1.0,
          "height": -1.0,
          "headers": false
        }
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
  // Mirrors wish::form::remove_objects_at()/emit()'s own dispatch/
  // non-dispatch branching: a destructor is not always "outside dispatch"
  // -- e.g. bison::rmi::server's disconnect-cleanup path destroys session
  // objects (including this one) while detail::current_context is already
  // set and the session's wlock is already held, so acquiring a *new*
  // context_rlock unconditionally here would self-deadlock (the same
  // thread trying to lock a non-recursive shared_mutex it already holds).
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
  }

  window_id_ = (*tree[""])["__wish_id"_key].as<key_t>();
  tree.with("vbox.toolbar.btn_create", [&](const auto& e) { btn_create_ptr_ = e; });
  tree.with("vbox.toolbar.btn_remove", [&](const auto& e) { btn_remove_id_ = wish_id_of(e); });
  tree.with("vbox.tree_table", [&](const auto& e) {
    table_ptr_ = e;
    table_id_ = wish_id_of(e);
  });

  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  auto& gs = static_cast<context&>(sess());
  auto* scene_f = findField<std::string>("scene"_key);
  scene_name_ = scene_f ? key_t{*scene_f} : key_t{};

  // The class registry is fully populated by register_engine_classes()
  // before any window is instantiated and never changes afterward, so a
  // one-time build here (unlike the Inspector's per-refresh "Add
  // Component" combo, which also depends on which classes are already
  // attached to the current selection) is sufficient. Must run after the
  // merge above: it appends MenuButton/MenuItem children directly into
  // gs.ui_objects under paths nested below btn_create's own path, the same
  // "merge the static template first, then grow more structure into
  // gs.ui_objects on top of it" order rebuild_table_rows() uses for
  // dynamically-created rows.
  populate_create_choices(gs);

  if (gs.event_manager) {
    scene_changed_sub_ = gs.event_manager->subscribe("on_editor_scene_changed"_key, [this](const event&) {
      auto sess_lock = wish::context_wlock{*sync_ctx_};
      refresh_from_scene(static_cast<context&>(*sess_lock));
    });
    select_sub_ = gs.event_manager->subscribe("on_editor_select_object"_key, [this](const event&) {
      auto sess_lock = wish::context_wlock{*sync_ctx_};
      refresh_from_scene(static_cast<context&>(*sess_lock));
    });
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

// ── Scene -> row tree ────────────────────────────────────────────────────────

void hierarchy_window::append_object_rows(std::vector<hierarchy_row>& rows, object& obj, key_t own_key,
                                           key_t layer_key, std::optional<object_ref> parent_object, int depth) {
  auto id = obj.id();
  auto name = obj.get_as<std::string>("name"_key, std::string{});

  std::vector<std::pair<key_t, object*>> children;
  if (auto* cf = obj.findField<dynamic_ptr>("children"_key); cf && *cf)
    (*cf)->forEachChild<object>([&](key_t k, object& child) { children.emplace_back(k, &child); });

  bool collapsed = collapsed_.count(id) != 0;

  hierarchy_row row;
  row.is_layer = false;
  row.layer_key = layer_key;
  row.own_key = own_key;
  row.target = object_ref{scene_name_, id};
  row.parent_object = parent_object;
  row.depth = depth;
  row.has_children = !children.empty();
  row.collapsed = collapsed;
  row.label = std::string(static_cast<size_t>(depth) * 2, ' ') +
      (row.has_children ? (collapsed ? "> " : "v ") : "  ") + name;
  rows.push_back(row);

  if (collapsed)
    return;
  for (auto& [k, child] : children)
    append_object_rows(rows, *child, k, layer_key, object_ref{scene_name_, id}, depth + 1);
}

void hierarchy_window::refresh_from_scene(context& gs) {
  if (!table_ptr_)
    return;

  std::vector<hierarchy_row> rows;
  scene_ptr sc = gs.scene_manager ? gs.scene_manager->find(scene_name_) : nullptr;
  if (sc) {
    sc->for_each_layer_ordered([&](key_t layer_key, layer& lyr) {
      bool collapsed = collapsed_.count(layer_key) != 0;
      std::vector<std::pair<key_t, object*>> top_objects;
      if (auto* of = lyr.findField<dynamic_ptr>("objects"_key); of && *of)
        (*of)->forEachChild<object>([&](key_t k, object& o) { top_objects.emplace_back(k, &o); });

      hierarchy_row layer_row;
      layer_row.is_layer = true;
      layer_row.layer_key = layer_key;
      layer_row.own_key = layer_key;
      layer_row.depth = 0;
      layer_row.has_children = !top_objects.empty();
      layer_row.collapsed = collapsed;
      auto layer_name_opt = lookup_registered_key_name(layer_key.id);
      std::string layer_name = layer_name_opt ? *layer_name_opt : ("Layer #" + std::to_string(layer_key.id));
      layer_row.label = (layer_row.has_children ? (collapsed ? "> " : "v ") : "  ") + layer_name;
      rows.push_back(layer_row);

      if (collapsed)
        return;
      for (auto& [k, obj] : top_objects)
        append_object_rows(rows, *obj, k, layer_key, std::nullopt, 1);
    });
  }
  rows_ = std::move(rows);

  std::vector<object_ref> selected;
  if (gs.editor_manager)
    selected = gs.editor_manager->selected_objects();
  rebuild_table_rows(gs, selected);
}

void hierarchy_window::rebuild_table_rows(context& gs, const std::vector<object_ref>& selected) {
  auto* children_p = table_ptr_->findField<dynamic_ptr>("children"_key);
  if (!children_p)
    return;
  auto& children = *children_p;
  children->clear();

  auto is_selected = [&](const std::optional<object_ref>& target) {
    if (!target)
      return false;
    return std::find(selected.begin(), selected.end(), *target) != selected.end();
  };

  // Erase the previous rebuild's row/label ids and ui_objects paths before
  // handing out fresh ones -- see row_wish_ids_/row_ui_paths_'s doc
  // comments. Both registrations are needed: __wish_id (in ctx().objects)
  // for RMI/hit-test id resolution, ui_objects path for automation's
  // build_tree_snapshot() (which walks ui_objects by path, not by id).
  auto& c = ctx();
  for (bison::key_t old_id : row_wish_ids_)
    c.objects.erase(old_id.id);
  row_wish_ids_.clear();
  for (const auto& old_path : row_ui_paths_)
    gs.ui_objects.erase(old_path);
  row_ui_paths_.clear();
  row_id_to_index_.clear();

  auto stamp_id = [&](wish::ui_element_ptr& elem, const std::string& path) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    row_wish_ids_.push_back(id);
    gs.ui_objects[path] = elem;
    row_ui_paths_.push_back(path);
    return id;
  };

  int32_t row_idx = 0;
  for (auto& row : rows_) {
    std::string row_path = internal_root_key_ + ".vbox.tree_table.rows." + std::to_string(row_idx);

    // ui_element_ptr::create() (not the `dynamic&&` ctor) so the node is the
    // actual registered type (ui_table_row) -- render_table static_casts each
    // row to ui_table_row and reads typed members off it, out-of-bounds on a
    // type-sliced plain ui_element.
    wish::ui_element_ptr table_row = wish::ui_element_ptr::create("wish"_key, "TableRow"_key);
    table_row["order"_key] = row_idx;
    table_row["selected"_key] = is_selected(row.target);
    // Every row is a drop target -- an object row nests the dragged object
    // under it, a layer row makes it a top-level object of that layer (see
    // on_row_dropped()). Only object rows are drag sources: layers aren't
    // reparentable. See hierarchy_window.hpp's "Reparenting via
    // drag-and-drop" section for the wish drag_type/drop_type contract.
    table_row["drop_type"_key] = std::string{kRowDragType};
    if (!row.is_layer && row.target) {
      table_row["drag_type"_key] = std::string{kRowDragType};
      table_row["drag_payload"_key] = std::to_string(row.target->object_id.id);
    }
    key_t row_wish_id = stamp_id(table_row, row_path);
    row_id_to_index_[row_wish_id] = row_idx;

    wish::ui_element_ptr label = wish::ui_element_ptr::create("wish"_key, "Label"_key);
    label["text"_key] = row.label;
    stamp_id(label, row_path + ".label");

    auto row_children = dynamic_ptr{key_t{0U}, {}};
    (*row_children)[size_t{0}] = dynamic_ptr{label};
    table_row["children"_key] = row_children;

    (*children)[static_cast<size_t>(row_idx)] = dynamic_ptr{table_row};
    ++row_idx;
  }
  table_ptr_->refresh_children_order();
}

// ── Event routing ─────────────────────────────────────────────────────────────

void hierarchy_window::on_event(key_t widget_id, key_t event_name, const dynamic& payload) {
  event_manager_ptr em;
  {
    auto sess = wish::context_wlock{*sync_ctx_};
    auto& gs = static_cast<context&>(*sess);
    em = gs.event_manager;

    if (widget_id == window_id_ && event_name == "closed"_key) {
      remove_internal_objects();
      return;
    }
    if (widget_id == table_id_) {
      if (event_name == "row_selected"_key)
        on_row_selected(gs, payload);
      else if (event_name == "row_activated"_key)
        on_row_activated(gs, payload);
    } else if (widget_id == btn_remove_id_ && event_name == "clicked"_key) {
      on_btn_remove_clicked(gs);
    } else if (event_name == "dropped"_key && row_id_to_index_.count(widget_id)) {
      // The only widget-id-driven event routed to a *dynamic* set of ids
      // (every row, not a fixed member) -- see hierarchy_window.hpp's
      // "Reparenting via drag-and-drop" section.
      on_row_dropped(gs, widget_id, payload);
    } else if (event_name == "clicked"_key && create_menu_items_.count(widget_id)) {
      // Every registered Object-descendant class gets its own MenuItem
      // widget (see populate_create_choices()) -- routed by that specific
      // item's own id, the same "dynamic set of ids" shape row_dropped
      // uses above, rather than a single fixed button id.
      on_create_menu_item_clicked(gs, widget_id);
    }
  }
  // Lock released above -- safe to dispatch now (mirrors FileDialog's own
  // handlers, which likewise mutate session state only after releasing a
  // scoped lock). Dispatching from inside a *render* function instead (e.g.
  // render_viewport()) would self-deadlock: the render loop holds this same
  // session's wlock for the whole render pass, and the subscribed handler
  // needs to re-acquire it to rebuild ui_objects -- see
  // spec/09_editor/DESIGN.md's "Event delivery is enqueue-only" section.
  if (em)
    em->dispatch({"on_editor_scene_changed"_key, "on_editor_select_object"_key});
}

void hierarchy_window::on_row_selected(context& gs, const dynamic& payload) {
  int32_t idx = payload.as<int32_t>("index"_key);
  if (idx < 0 || static_cast<size_t>(idx) >= rows_.size() || !gs.editor_manager)
    return;
  const auto& row = rows_[static_cast<size_t>(idx)];
  if (!row.target)
    return; // layer rows aren't selectable objects

  bool ctrl = payload.get_as<bool>("ctrl"_key, false);
  bool shift = payload.get_as<bool>("shift"_key, false);

  if (shift && last_selected_row_ >= 0 && static_cast<size_t>(last_selected_row_) < rows_.size()) {
    int32_t lo = std::min(last_selected_row_, idx);
    int32_t hi = std::max(last_selected_row_, idx);
    std::vector<object_ref> range;
    for (int32_t i = lo; i <= hi; ++i)
      if (rows_[static_cast<size_t>(i)].target)
        range.push_back(*rows_[static_cast<size_t>(i)].target);
    gs.editor_manager->set_selection(std::move(range));
    // Deliberately does not move last_selected_row_ -- the anchor stays put
    // across a run of shift-clicks, matching Explorer/Finder's convention.
  } else if (ctrl) {
    gs.editor_manager->toggle_selection(*row.target);
    last_selected_row_ = idx;
  } else {
    gs.editor_manager->select(*row.target);
    last_selected_row_ = idx;
  }
}

void hierarchy_window::on_row_activated(context& gs, const dynamic& payload) {
  int32_t idx = payload.as<int32_t>("index"_key);
  if (idx < 0 || static_cast<size_t>(idx) >= rows_.size())
    return;
  const auto& row = rows_[static_cast<size_t>(idx)];
  if (!row.has_children)
    return;
  key_t toggle_key = row.is_layer ? row.layer_key : row.target->object_id;
  if (!collapsed_.insert(toggle_key).second)
    collapsed_.erase(toggle_key);
  refresh_from_scene(gs);
}

void hierarchy_window::on_row_dropped(context& gs, key_t target_widget_id, const dynamic& payload) {
  if (!gs.editor_manager)
    return;
  auto idx_it = row_id_to_index_.find(target_widget_id);
  if (idx_it == row_id_to_index_.end())
    return;
  auto target_idx = static_cast<size_t>(idx_it->second);
  if (target_idx >= rows_.size())
    return;
  const hierarchy_row& target_row = rows_[target_idx];

  auto* type_f = payload.findField<std::string>("type"_key);
  auto* payload_f = payload.findField<std::string>("payload"_key);
  if (!type_f || *type_f != kRowDragType || !payload_f)
    return;
  auto dragged_id = decode_dragged_object_id(*payload_f);
  if (!dragged_id)
    return;

  auto src_it = std::find_if(rows_.begin(), rows_.end(), [&](const hierarchy_row& r) {
    return !r.is_layer && r.target && r.target->object_id.id == dragged_id->id;
  });
  if (src_it == rows_.end())
    return;
  auto src_idx = static_cast<size_t>(src_it - rows_.begin());

  if (target_idx == src_idx)
    return; // dropped onto itself

  // Cannot reparent an object under its own descendant: rows_ is a DFS
  // pre-order walk, so src's subtree is exactly the contiguous run of rows
  // after it whose depth is greater than its own.
  size_t subtree_end = src_idx + 1;
  while (subtree_end < rows_.size() && rows_[subtree_end].depth > src_it->depth)
    ++subtree_end;
  if (target_idx > src_idx && target_idx < subtree_end)
    return;

  object_ref dragged_ref = *src_it->target;
  key_t new_parent_layer = target_row.layer_key;
  std::optional<object_ref> new_parent_object = target_row.is_layer ? std::nullopt : target_row.target;

  // No-op if this wouldn't actually change the object's parent.
  bool same_parent = src_it->parent_object.has_value() == new_parent_object.has_value() &&
      (src_it->parent_object ? *src_it->parent_object == *new_parent_object
                              : src_it->layer_key.id == new_parent_layer.id);
  if (same_parent)
    return;

  key_t new_key = rmi::shared::generate_id();
  auto cmd = std::make_unique<reparent_object_command>(
      dragged_ref, src_it->layer_key, src_it->parent_object, src_it->own_key, new_parent_layer, new_parent_object,
      new_key);
  gs.editor_manager->execute(gs, std::move(cmd));
}

void hierarchy_window::on_create_menu_item_clicked(context& gs, key_t widget_id) {
  auto it = create_menu_items_.find(widget_id);
  if (it == create_menu_items_.end() || !gs.editor_manager)
    return;
  key_t object_class = it->second.first;
  const std::string& display_name = it->second.second;

  auto selection = gs.editor_manager->current_selection();

  key_t parent_layer{0U};
  std::optional<object_ref> parent_object;

  if (selection) {
    auto row_it = std::find_if(
        rows_.begin(), rows_.end(), [&](const hierarchy_row& r) { return same_object(r.target, selection); });
    if (row_it != rows_.end()) {
      parent_layer = row_it->layer_key;
      parent_object = row_it->target; // new object becomes a child of the selected object
    }
  }

  if (parent_layer.id == 0U) {
    // Nothing selected (or the selection no longer resolves to a visible
    // row) -- default to the scene's first layer.
    if (!gs.scene_manager)
      return;
    auto sc = gs.scene_manager->find(scene_name_);
    if (!sc)
      return;
    bool found = false;
    sc->for_each_layer_ordered([&](key_t k, layer&) {
      if (!found) {
        parent_layer = k;
        found = true;
      }
    });
    if (!found)
      return; // no layer to create into
  }

  key_t new_key = rmi::shared::generate_id();
  auto cmd = std::make_unique<create_object_command>(
      scene_name_, parent_layer, parent_object, new_key, "New " + display_name, object_class);
  auto* raw = cmd.get();
  gs.editor_manager->execute(gs, std::move(cmd));
  gs.editor_manager->select(object_ref{scene_name_, raw->created_id()});
}

void hierarchy_window::populate_create_choices(context& gs) {
  create_menu_items_.clear();
  if (!btn_create_ptr_)
    return;

  // (category, display name, class key) for every registered "genie" class
  // that is "Object"_key or descends from it (class_inherits_from_object()).
  std::vector<std::tuple<std::string, std::string, key_t>> choices;
  {
    auto lp = dynamic::getRegistry().rlock();
    auto ns_it = lp->find("genie"_key);
    if (ns_it != lp->end()) {
      for (auto& [klass_key, proto] : ns_it->second) {
        if (!proto || !class_inherits_from_object(ns_it->second, klass_key))
          continue;

        std::string display;
        if (const auto* dn = (*proto)[dynamic::CLASS].findAttribute<DisplayName>())
          display = dn->name();
        if (display.empty()) {
          auto name = lookup_registered_key_name(klass_key.id);
          display = name ? *name : ("#" + std::to_string(klass_key.id));
        }

        std::string category = "General";
        if (const auto* cat = (*proto)[dynamic::CLASS].findAttribute<Category>())
          category = cat->name();

        choices.emplace_back(category, display, klass_key);
      }
    }
  }
  std::sort(choices.begin(), choices.end(), [](const auto& a, const auto& b) {
    if (std::get<0>(a) != std::get<0>(b))
      return std::get<0>(a) < std::get<0>(b);
    return std::get<1>(a) < std::get<1>(b);
  });

  // One Menu child per distinct category (sorted order), each containing
  // one MenuItem per class in that category -- built directly into
  // btn_create_ptr_'s "children" field the same way rebuild_table_rows()
  // dynamically builds table_ptr_'s rows: instantiate via the "wish"
  // registry, stamp a fresh __wish_id (ctx().objects, for event routing)
  // and a synthetic context::ui_objects path (automation visibility), then
  // assign a wholly new dynamic_ptr into the parent's "children" field
  // (never mutate a freshly-instantiated element's own default collection
  // in place -- see object.hpp's set_collection_entry() doc comment on why).
  auto& c = ctx();
  std::string base_path = internal_root_key_ + ".vbox.toolbar.btn_create";
  auto stamp = [&](key_t klass, const std::string& path) {
    // ui_element_ptr::create() (not the `dynamic&&` ctor): see rebuild_table_rows()'s
    // TableRow comment -- wish render_* code static_casts nodes to their
    // registered subclass, which a type-sliced plain ui_element isn't.
    wish::ui_element_ptr elem = wish::ui_element_ptr::create("wish"_key, klass);
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    gs.ui_objects[path] = elem;
    return elem;
  };

  auto menu_children = dynamic_ptr{key_t{0U}, {}};
  int32_t menu_idx = 0;
  int32_t category_idx = 0;
  std::string current_category;
  wish::ui_element_ptr current_menu;
  dynamic_ptr current_menu_children;
  int32_t item_idx = 0;

  for (auto& [category, display, klass_key] : choices) {
    if (!current_menu || category != current_category) {
      current_category = category;
      current_menu = stamp("Menu"_key, base_path + ".cat" + std::to_string(category_idx));
      (*current_menu)["label"_key] = category;
      current_menu_children = dynamic_ptr{key_t{0U}, {}};
      (*current_menu)["children"_key] = current_menu_children;
      item_idx = 0;
      (*menu_children)[static_cast<size_t>(menu_idx++)] = dynamic_ptr{current_menu};
      ++category_idx;
    }

    std::string item_path =
        base_path + ".cat" + std::to_string(category_idx - 1) + ".item" + std::to_string(item_idx);
    auto item = stamp("MenuItem"_key, item_path);
    (*item)["label"_key] = display;
    create_menu_items_[wish_id_of(item)] = std::make_pair(klass_key, display);
    (*current_menu_children)[static_cast<size_t>(item_idx++)] = dynamic_ptr{item};
    current_menu->refresh_children_order();
  }

  (*btn_create_ptr_)["children"_key] = menu_children;
  btn_create_ptr_->refresh_children_order();
}

void hierarchy_window::on_btn_remove_clicked(context& gs) {
  if (!gs.editor_manager)
    return;
  auto selected = gs.editor_manager->selected_objects();
  if (selected.empty())
    return;

  std::vector<size_t> selected_indices;
  for (const auto& ref : selected) {
    auto it = std::find_if(
        rows_.begin(), rows_.end(), [&](const hierarchy_row& r) { return same_object(r.target, ref); });
    if (it != rows_.end())
      selected_indices.push_back(static_cast<size_t>(it - rows_.begin()));
  }

  gs.editor_manager->clear_selection();

  // Skip a selected row that's a descendant of another *selected* row: its
  // ancestor's own remove_object_command already deletes the whole subtree
  // (spec/09_editor/DESIGN.md's "Reparenting via drag-and-drop" section), so
  // removing it again separately would try to resolve an object that's
  // already gone. rows_ is a DFS pre-order walk, so a row's subtree is
  // exactly the contiguous run after it with greater depth -- same property
  // on_row_dropped() uses for its own descendant guard.
  for (size_t idx : selected_indices) {
    bool covered_by_another_selected_ancestor = false;
    for (size_t other : selected_indices) {
      if (other == idx)
        continue;
      size_t subtree_end = other + 1;
      while (subtree_end < rows_.size() && rows_[subtree_end].depth > rows_[other].depth)
        ++subtree_end;
      if (idx > other && idx < subtree_end) {
        covered_by_another_selected_ancestor = true;
        break;
      }
    }
    if (covered_by_another_selected_ancestor)
      continue;
    const auto& row = rows_[idx];
    gs.editor_manager->execute(
        gs, std::make_unique<remove_object_command>(*row.target, row.layer_key, row.parent_object, row.own_key));
  }
}

// ── registration ──────────────────────────────────────────────────────────────

void register_hierarchy_window() {
  auto proto = dynamic_ptr{"HierarchyWindow"_key, {}};
  proto->addField(
      "scene"_key,
      field{
          std::string{},
          attr<DisplayName>("Scene"),
          attr<Description>("Name of the loaded scene to visualize."),
          attr<Category>("Content")});
  proto->addMethod(
      "__setter"_key,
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
