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

#include "src/bison/bison_print.hpp"
#include "src/rmi/shared/ids.hpp"

#include <ui/ui_importer.hpp>

#include <algorithm>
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
  return a->scene_name.id == b->scene_name.id && a->object_id.id == b->object_id.id;
}

// TableColumns are stored as NAMED children so dynamic::clear() on the
// children dynamic (rebuild_table_rows()) removes only the indexed row
// entries -- mirrors FileDialog's kDialogLayout comment. ImGuiTableFlags:
// ScrollY(1<<25=33554432).
// pos_x/pos_y placed to the right of app/main.cpp's demo window (840 wide,
// no explicit position of its own) so the two don't default to overlapping
// each other's screen position (ImGuiCond_FirstUseEver -- see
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
            "btn_create": { "type": "Button", "label": "Create", "width": 90 },
            "btn_remove": { "type": "Button", "label": "Remove", "width": 90 }
          }
        },
        "tree_table": {
          "type": "Table",
          "columns": 1,
          "flags": 33554432,
          "outer_height": -1.0,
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
  tree.with("vbox.toolbar.btn_create", [&](const auto& e) { btn_create_id_ = wish_id_of(e); });
  tree.with("vbox.toolbar.btn_remove", [&](const auto& e) { btn_remove_id_ = wish_id_of(e); });
  tree.with("vbox.tree_table", [&](const auto& e) {
    table_ptr_ = e;
    table_id_ = wish_id_of(e);
  });

  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  auto& gs = static_cast<context&>(sess());
  auto* scene_f = findField<std::string>("scene"_key);
  scene_name_ = scene_f ? key_t{*scene_f} : key_t{};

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
  auto id = obj.get_as<key_t>("id"_key, key_t{0U});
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
    auto names = build_display_dict();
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
      auto name_it = names.find(layer_key.id);
      std::string layer_name = name_it != names.end() ? name_it->second : ("Layer #" + std::to_string(layer_key.id));
      layer_row.label = (layer_row.has_children ? (collapsed ? "> " : "v ") : "  ") + layer_name;
      rows.push_back(layer_row);

      if (collapsed)
        return;
      for (auto& [k, obj] : top_objects)
        append_object_rows(rows, *obj, k, layer_key, std::nullopt, 1);
    });
  }
  rows_ = std::move(rows);

  std::optional<object_ref> selection;
  if (gs.editor_manager)
    selection = gs.editor_manager->current_selection();
  rebuild_table_rows(gs, selection);
}

void hierarchy_window::rebuild_table_rows(context& gs, const std::optional<object_ref>& selection) {
  auto* children_p = table_ptr_->findField<dynamic_ptr>("children"_key);
  if (!children_p)
    return;
  auto& children = *children_p;
  children->clear();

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

  auto stamp_id = [&](wish::ui_element_ptr& elem, const std::string& path) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    row_wish_ids_.push_back(id);
    gs.ui_objects[path] = elem;
    row_ui_paths_.push_back(path);
  };

  int32_t row_idx = 0;
  for (auto& row : rows_) {
    std::string row_path = internal_root_key_ + ".vbox.tree_table.rows." + std::to_string(row_idx);

    wish::ui_element_ptr table_row{dynamic::instantiate("wish"_key, "TableRow"_key)};
    table_row["order"_key] = row_idx;
    table_row["selected"_key] = same_object(row.target, selection);
    stamp_id(table_row, row_path);

    wish::ui_element_ptr label{dynamic::instantiate("wish"_key, "Label"_key)};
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
    } else if (widget_id == btn_create_id_ && event_name == "clicked"_key) {
      on_btn_create_clicked(gs);
    } else if (widget_id == btn_remove_id_ && event_name == "clicked"_key) {
      on_btn_remove_clicked(gs);
    }
  }
  // Lock released above -- safe to dispatch now (mirrors FileDialog's own
  // handlers, which likewise mutate session state only after releasing a
  // scoped lock). Dispatching from inside a *render* function instead (e.g.
  // render_viewport()) would self-deadlock: the render loop holds this same
  // session's wlock for the whole render pass, and the subscribed handler
  // needs to re-acquire it to rebuild ui_objects -- see DESIGN.md.
  if (em)
    em->dispatch({"on_editor_scene_changed"_key, "on_editor_select_object"_key});
}

void hierarchy_window::on_row_selected(context& gs, const dynamic& payload) {
  int32_t idx = payload.as<int32_t>("index"_key);
  if (idx < 0 || static_cast<size_t>(idx) >= rows_.size() || !gs.editor_manager)
    return;
  const auto& row = rows_[static_cast<size_t>(idx)];
  if (row.target)
    gs.editor_manager->select(*row.target);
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

void hierarchy_window::on_btn_create_clicked(context& gs) {
  if (!gs.editor_manager)
    return;
  auto selection = gs.editor_manager->current_selection();

  key_t parent_layer{0U};
  std::optional<object_ref> parent_object;

  if (selection) {
    auto it = std::find_if(
        rows_.begin(), rows_.end(), [&](const hierarchy_row& r) { return same_object(r.target, selection); });
    if (it != rows_.end()) {
      parent_layer = it->layer_key;
      parent_object = it->target; // new object becomes a child of the selected object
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
  auto cmd = std::make_unique<create_object_command>(scene_name_, parent_layer, parent_object, new_key, "New Object");
  auto* raw = cmd.get();
  gs.editor_manager->execute(gs, std::move(cmd));
  gs.editor_manager->select(object_ref{scene_name_, raw->created_id()});
}

void hierarchy_window::on_btn_remove_clicked(context& gs) {
  if (!gs.editor_manager)
    return;
  auto selection = gs.editor_manager->current_selection();
  if (!selection)
    return;

  auto it = std::find_if(
      rows_.begin(), rows_.end(), [&](const hierarchy_row& r) { return same_object(r.target, selection); });
  if (it == rows_.end())
    return;

  auto cmd = std::make_unique<remove_object_command>(*selection, it->layer_key, it->parent_object, it->own_key);
  gs.editor_manager->clear_selection();
  gs.editor_manager->execute(gs, std::move(cmd));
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
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Unity/Godot-style scene hierarchy window: visualizes the scene tree, "
                        "selects objects, and creates/removes objects. See src/editor/DESIGN.md."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      key_t{0U},
      dynamic::make_factory<hierarchy_window>("genie"_key, "HierarchyWindow"_key));
}

} // namespace bdg::genie
