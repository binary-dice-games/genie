// MIT License © 2026 Binary Dice Games
/// @file nav_mesh_editor_window.cpp
/// @brief Implementation of the NavMeshEditorWindow form.
#include "src/editor/nav_mesh_editor_window.hpp"

#include "src/editor/editor_manager.hpp"
#include "src/navigation/nav_manager.hpp"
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

// Positioned to the right of the Hierarchy/Inspector column (pos_x=900,
// src/editor/hierarchy_window.cpp/inspector_window.cpp) so it doesn't
// default to overlapping either.
// Named raw-string delimiter (not the bare R"(...)"): several labels below
// contain a parenthesized word immediately followed by a quote (e.g.
// "(Sideview)"), which would otherwise collide with the bare form's own
// ")" terminator sequence and truncate the literal early.
constexpr const char* kNavMeshEditorLayout = R"NAVMESH({
  "type": "Window",
  "title": "Nav Mesh",
  "width": 320, "height": 620,
  "pos_x": 1240, "pos_y": 40,
  "closable": true,
  "children": {
    "vbox": {
      "type": "VerticalLayout",
      "children": {
        "cell_size": { "type": "InputFloat", "label": "Cell Size", "value": 32.0 },
        "mode": { "type": "Combo", "label": "Mode", "items": "Topdown\nSideview\n", "value": 0 },
        "jump_height": { "type": "InputFloat", "label": "Jump Height (Sideview)", "value": 0.0 },
        "jump_distance": { "type": "InputFloat", "label": "Jump Distance (Sideview)", "value": 0.0 },
        "agent_radius": { "type": "InputFloat", "label": "Agent Radius", "value": 0.0 },
        "bounds_margin": { "type": "InputFloat", "label": "Bounds Margin", "value": 64.0 },
        "btn_bake": { "type": "Button", "label": "Bake" },
        "show_overlay": { "type": "Checkbox", "label": "Show Nav Overlay", "value": false },
        "start_x": { "type": "InputFloat", "label": "Test Start X", "value": 0.0 },
        "start_y": { "type": "InputFloat", "label": "Test Start Y", "value": 0.0 },
        "end_x": { "type": "InputFloat", "label": "Test End X", "value": 0.0 },
        "end_y": { "type": "InputFloat", "label": "Test End Y", "value": 0.0 },
        "allow_flight": { "type": "Checkbox", "label": "Allow Flight (test)", "value": false },
        "btn_find_path": { "type": "Button", "label": "Find Path" },
        "status": { "type": "Label", "text": "" }
      }
    }
  }
})NAVMESH";

} // namespace

// ── nav_mesh_editor_window ───────────────────────────────────────────────

nav_mesh_editor_window::nav_mesh_editor_window(dynamic&& base) : form(std::move(base)) {}

// No event subscriptions to tear down (see the class doc comment) -- same
// reasoning as ~transform_toolbar().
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
  tree.with("vbox.cell_size", [&](const auto& e) { cell_size_ptr_ = e; });
  tree.with("vbox.mode", [&](const auto& e) { mode_ptr_ = e; });
  tree.with("vbox.jump_height", [&](const auto& e) { jump_height_ptr_ = e; });
  tree.with("vbox.jump_distance", [&](const auto& e) { jump_distance_ptr_ = e; });
  tree.with("vbox.agent_radius", [&](const auto& e) { agent_radius_ptr_ = e; });
  tree.with("vbox.bounds_margin", [&](const auto& e) { bounds_margin_ptr_ = e; });
  tree.with("vbox.btn_bake", [&](const auto& e) { btn_bake_id_ = wish_id_of(e); });
  tree.with("vbox.show_overlay", [&](const auto& e) { show_overlay_id_ = wish_id_of(e); });
  tree.with("vbox.start_x", [&](const auto& e) { start_x_ptr_ = e; });
  tree.with("vbox.start_y", [&](const auto& e) { start_y_ptr_ = e; });
  tree.with("vbox.end_x", [&](const auto& e) { end_x_ptr_ = e; });
  tree.with("vbox.end_y", [&](const auto& e) { end_y_ptr_ = e; });
  tree.with("vbox.allow_flight", [&](const auto& e) { allow_flight_ptr_ = e; });
  tree.with("vbox.btn_find_path", [&](const auto& e) { btn_find_path_id_ = wish_id_of(e); });
  tree.with("vbox.status", [&](const auto& e) { status_ptr_ = e; });

  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  auto* scene_f = findField<std::string>("scene"_key);
  scene_name_ = scene_f ? key_t{*scene_f} : key_t{};

  // Repopulate the controls from the scene's own persisted nav_* fields, if
  // it's already known and has any (a freshly loaded scene that was baked
  // before), so this panel doesn't silently start from stale defaults.
  auto& gs = static_cast<context&>(sess());
  if (gs.scene_manager) {
    if (scene_ptr sc = gs.scene_manager->find(scene_name_)) {
      nav_bake_params params = nav_bake_params_from_scene(*sc);
      (*cell_size_ptr_)["value"_key] = params.cell_size;
      (*mode_ptr_)["value"_key] = params.mode == nav_mode::sideview ? std::int32_t{1} : std::int32_t{0};
      (*jump_height_ptr_)["value"_key] = params.jump_height;
      (*jump_distance_ptr_)["value"_key] = params.jump_distance;
      (*agent_radius_ptr_)["value"_key] = params.agent_radius;
      (*bounds_margin_ptr_)["value"_key] = params.bounds_margin;
    }
  }
}

dynamic nav_mesh_editor_window::on_set(const dynamic& patch) {
  if (auto* v = patch.findField<std::string>("scene"_key); v)
    scene_name_ = key_t{*v};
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

  nav_bake_params params;
  params.cell_size = (*cell_size_ptr_)["value"_key].as<float>();
  params.mode = (*mode_ptr_)["value"_key].as<std::int32_t>() == 1 ? nav_mode::sideview : nav_mode::topdown;
  params.jump_height = (*jump_height_ptr_)["value"_key].as<float>();
  params.jump_distance = (*jump_distance_ptr_)["value"_key].as<float>();
  params.agent_radius = (*agent_radius_ptr_)["value"_key].as<float>();
  params.bounds_margin = (*bounds_margin_ptr_)["value"_key].as<float>();

  // Persist so scene::save() carries these forward and this panel
  // repopulates identically next time (see on_init()'s own read-back).
  (*sc)["nav_grid_cell_size"_key] = params.cell_size;
  (*sc)["nav_mode"_key] = params.mode == nav_mode::sideview ? "Sideview"_key : "Topdown"_key;
  (*sc)["nav_jump_height"_key] = params.jump_height;
  (*sc)["nav_jump_distance"_key] = params.jump_distance;
  (*sc)["nav_agent_radius"_key] = params.agent_radius;
  (*sc)["nav_bounds_margin"_key] = params.bounds_margin;

  gs.nav_manager->bake(*sc, params);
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

  vec2 start{(*start_x_ptr_)["value"_key].as<float>(), (*start_y_ptr_)["value"_key].as<float>()};
  vec2 end{(*end_x_ptr_)["value"_key].as<float>(), (*end_y_ptr_)["value"_key].as<float>()};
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
  // Mirrors transform_toolbar::on_event()'s locked-scope pattern -- Bake/
  // Find Path both mutate scene/nav_manager/editor_manager state, none of
  // which publishes an event to drain, so no dispatch() call follows.
  auto sess = wish::context_wlock{*sync_ctx_};
  auto& gs = static_cast<context&>(*sess);

  if (widget_id == window_id_ && event_name == "closed"_key) {
    remove_internal_objects();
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
  auto proto = dynamic_ptr{"NavMeshEditorWindow"_key, {}};
  proto->addField(
      "scene"_key,
      field{
          std::string{},
          attr<DisplayName>("Scene"),
          attr<Description>("Name of the loaded scene to bake/query."),
          attr<Category>("Content")});
  proto->addMethod(
      "__setter"_key,
      method{[](dynamic& s, const dynamic& p) -> dynamic {
        return static_cast<nav_mesh_editor_window&>(s).on_set(p);
      }});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("NavMeshEditorWindow"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Configures and bakes a scene's navigation grid (nav_manager::bake()), and "
                        "queries a test path between two typed-in points, drawn via "
                        "render_nav_overlay() when the Show Nav Overlay checkbox is on. See "
                        "top-level DESIGN.md's navigation section."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      key_t{0U},
      dynamic::make_factory<nav_mesh_editor_window>("genie"_key, "NavMeshEditorWindow"_key));
}

} // namespace bdg::genie
