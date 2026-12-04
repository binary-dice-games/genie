// MIT License © 2026 Binary Dice Games
/// @file nav_mesh_editor_window.cpp
/// @brief Implementation of the NavMeshEditorWindow form.
#include "src/editor/nav_mesh_editor_window.hpp"

#include "src/editor/editor_icons.hpp"

#include "src/editor/editor_manager.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"

#include "src/rmi/shared/ids.hpp"

#include <ui/ui_importer.hpp>

#include <cstdint>
#include <string>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

template <typename Element>
key_t wish_id_of(const Element& element) {
  return element->template as<key_t>("__wish_id"_key);
}

// Unpositioned, so it docks: EditorShell's DockLayout places it
// (spec/21_editor_ux/DESIGN.md section 3); standalone it floats where ImGui
// puts it.
// Named raw-string delimiter (not the bare R"(...)"): several labels below
// contain a parenthesized word immediately followed by a quote (e.g.
// "(Sideview)"), which would otherwise collide with the bare form's own
// ")" terminator sequence and truncate the literal early.
constexpr const char* kNavMeshEditorLayout = R"NAVMESH({
  "type": "Window",
  "title": "Navigation",
  "width": 320, "height": 620,
  "children": {
    "vbox": {
      "type": "VerticalLayout",
      "children": {
        "bake": {
          "type": "CollapsingHeader", "label": "Bake", "open": true, "order": 0,
          "children": {
            "hint": { "type": "Label", "wrap": true, "order": 0,
                      "text": "Bake settings belong to the scene: select it in the Hierarchy to edit them." },
            "btn_bake": { "type": "Button", "label": "Bake", "width": -1, "order": 1 }
          }
        },
        "test": {
          "type": "CollapsingHeader", "label": "Test Path", "open": true, "order": 1,
          "children": {
            "grid": {
              "type": "Table", "columns": 2, "flags": 24641, "order": 0,
              "children": {
            "c0": { "type": "TableColumn", "flags": 8, "init_width": 0.45 },
            "c1": { "type": "TableColumn", "flags": 8, "init_width": 0.55 },
            "start_row": { "type": "TableRow", "order": 0, "children": {
              "label": { "type": "Label", "text": "Start", "tooltip": "The path starts at this object's pivot.", "order": 0 },
              "start": { "type": "Selectable", "label": "", "order": 1 } } },
            "end_row": { "type": "TableRow", "order": 1, "children": {
              "label": { "type": "Label", "text": "End", "tooltip": "The path ends at this object's pivot.", "order": 0 },
              "end": { "type": "Selectable", "label": "", "order": 1 } } },
            "allow_flight_row": { "type": "TableRow", "order": 2, "children": {
              "label": { "type": "Label", "text": "Allow Flight", "tooltip": "Ignore gravity for the test query (Sideview).", "order": 0 },
              "allow_flight": { "type": "Checkbox", "label": "##flight", "value": false, "order": 1 } } },
            "show_overlay_row": { "type": "TableRow", "order": 3, "children": {
              "label": { "type": "Label", "text": "Show Overlay", "tooltip": "Draw the baked grid and the test path in the Scene view.", "order": 0 },
              "show_overlay": { "type": "Checkbox", "label": "##overlay", "value": false, "order": 1 } } }
              }
            },
            "btn_find_path": { "type": "Button", "label": "Find Path", "width": -1, "order": 1 }
          }
        },
        "status": { "type": "Label", "text": "", "wrap": true, "order": 2 }
      }
    }
  }
})NAVMESH";

} // namespace

// ── nav_mesh_editor_window ───────────────────────────────────────────────

nav_mesh_editor_window::nav_mesh_editor_window(dynamic&& base) : form(std::move(base)) {}

// No event subscriptions to tear down (see the class doc comment).
nav_mesh_editor_window::~nav_mesh_editor_window() = default;

void nav_mesh_editor_window::on_init() {
  internal_root_key_ = next_available_key("__form_nav_mesh_editor_window_");
  auto tree = wish::import_json(kNavMeshEditorLayout);

  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
  }

  window_id_ = (*tree[""])["__wish_id"_key].as<key_t>();
  tree.with("vbox.bake.btn_bake", [&](const auto& e) {
    btn_bake_id_ = wish_id_of(e);
    (*e)["icon"_key] = genie_icon("navigation");
  });
  tree.with("vbox.test.grid.show_overlay_row.show_overlay", [&](const auto& e) { show_overlay_id_ = wish_id_of(e); });
  tree.with("vbox.test.grid.start_row.start", [&](const auto& e) { start_.bind(e); });
  tree.with("vbox.test.grid.end_row.end", [&](const auto& e) { end_.bind(e); });
  tree.with("vbox.test.grid.allow_flight_row.allow_flight", [&](const auto& e) { allow_flight_ptr_ = e; });
  tree.with("vbox.test.btn_find_path", [&](const auto& e) {
    btn_find_path_id_ = wish_id_of(e);
    (*e)["icon"_key] = wish_icon("search");
  });
  tree.with("vbox.status", [&](const auto& e) { status_ptr_ = e; });

  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  auto* scene_f = findField<std::string>("scene"_key);
  scene_name_ = scene_f ? key_t{*scene_f} : key_t{};
}

dynamic nav_mesh_editor_window::on_set(const dynamic& patch) {
  if (auto* v = patch.findField<std::string>("scene"_key); v && key_t{*v}.id != scene_name_.id) {
    scene_name_ = key_t{*v};
    // The references name objects of the previous scene.
    start_.clear();
    end_.clear();
  }
  return patch;
}

void nav_mesh_editor_window::set_status(const std::string& text) {
  if (status_ptr_)
    (*status_ptr_)["text"_key] = text;
}

// ── Bake ──────────────────────────────────────────────────────────────────

void nav_mesh_editor_window::on_bake_clicked(context& gs) {
  scene_ptr sc = gs.scene_manager ? gs.scene_manager->find(scene_name_) : nullptr;
  if (!sc || !gs.nav_manager) {
    set_status("No scene to bake.");
    return;
  }

  gs.nav_manager->bake(*sc, nav_bake_params_from_scene(*sc));
  if (gs.editor_manager)
    gs.editor_manager->set_nav_test_path({}); // stale relative to the fresh bake.

  if (gs.nav_manager->debug_is_baked(*sc))
    set_status("Baked " + std::to_string(gs.nav_manager->debug_cell_count(*sc)) + " cells.");
  else
    set_status("Nothing to bake -- no Static/NavTerrain geometry in scene.");
}

// ── Find Path ─────────────────────────────────────────────────────────────

void nav_mesh_editor_window::on_find_path_clicked(context& gs) {
  scene_ptr sc = gs.scene_manager ? gs.scene_manager->find(scene_name_) : nullptr;
  if (!sc || !gs.nav_manager || !gs.nav_manager->debug_is_baked(*sc)) {
    set_status("Bake the scene first.");
    return;
  }

  object* from = start_.resolve(gs);
  object* to = end_.resolve(gs);
  if (!from || !to) {
    if (gs.editor_manager)
      gs.editor_manager->set_nav_test_path({});
    set_status("Drop a start and an end object from the Hierarchy.");
    return;
  }
  // An object's origin is its pivot.
  const vec2 start = from->world_transform().apply({0.0f, 0.0f});
  const vec2 end = to->world_transform().apply({0.0f, 0.0f});
  bool allow_flight = (*allow_flight_ptr_)["value"_key].as<bool>();

  auto path = gs.nav_manager->find_path(*sc, start, end, allow_flight);
  if (path) {
    if (gs.editor_manager)
      gs.editor_manager->set_nav_test_path(*path);
    set_status("Path found: " + std::to_string(path->size()) + " waypoints.");
  } else {
    if (gs.editor_manager)
      gs.editor_manager->set_nav_test_path({});
    set_status("No path found.");
  }
}

// ── Event routing ─────────────────────────────────────────────────────────

void nav_mesh_editor_window::on_event(key_t widget_id, key_t event_name, const dynamic& payload) {
  // Own lock scope -- Bake/
  // Find Path both mutate scene/nav_manager/editor_manager state, none of
  // which publishes an event to drain, so no dispatch() call follows.
  auto sess = wish::context_wlock{*sync_ctx_};
  auto& gs = static_cast<context&>(*sess);

  if (widget_id == window_id_ && event_name == "closed"_key) {
    remove_internal_objects();
    return;
  }
  if (event_name == "dropped"_key) {
    for (object_ref_field* field : {&start_, &end_})
      if (widget_id == field->widget_id())
        field->drop(gs, scene_name_, payload);
    return;
  }
  if (event_name == "clicked"_key) {
    if (widget_id == btn_bake_id_)
      on_bake_clicked(gs);
    else if (widget_id == btn_find_path_id_)
      on_find_path_clicked(gs);
    return;
  }
  if (event_name == "changed"_key && widget_id == show_overlay_id_ && gs.editor_manager)
    gs.editor_manager->set_show_nav_overlay(payload.as<bool>("value"_key));
}

// ── registration ──────────────────────────────────────────────────────────

void register_nav_mesh_editor_window() {
  auto proto = dynamic_ptr{"NavMeshEditorWindow"_rkey, {}};
  proto->addField(
      "scene"_rkey,
      field{
          std::string{},
          attr<DisplayName>("Scene"),
          attr<Description>("Name of the loaded scene to bake/query."),
          attr<Category>("Content")});
  proto->addMethod(
      "__setter"_rkey,
      method{[](dynamic& s, const dynamic& p) -> dynamic {
        return static_cast<nav_mesh_editor_window&>(s).on_set(p);
      }});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("NavMeshEditorWindow"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Bakes a scene's navigation grid (nav_manager::bake()), and "
                        "queries a test path between two scene objects, drawn via "
                        "render_nav_overlay() when the Show Nav Overlay checkbox is on. See "
                        "spec/17_navigation/DESIGN.md."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      key_t{0U},
      dynamic::make_factory<nav_mesh_editor_window>("genie"_key, "NavMeshEditorWindow"_key));
}

} // namespace bdg::genie
