// MIT License © 2026 Binary Dice Games
/// @file debug_window.cpp
/// @brief Implementation of the player's Debug panel.

#include "src/imgui/ui_scale.hpp"
#include "src/editor/debug_window.hpp"

#include "src/editor/editor_manager.hpp"
#include "src/editor/editor_ui_util.hpp"
#include "src/server/genie_context.hpp"
#include "src/rmi/shared/ids.hpp"

#include <ui/ui_importer.hpp>

#include <algorithm>

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

template <typename Element>
key_t wish_id_of(const Element& element) {
  return element->template as<key_t>("__wish_id"_key);
}

// Items follow `viewport_debug_view`, by enum index.
constexpr const char* kDebugWindowLayout = R"({
  "type": "Window", "title": "Debug", "width": 240, "height": 190,
  "children": {
    "vbox": { "type": "VerticalLayout", "children": {
      "view_label": { "type": "Label", "text": "View", "order": 0 },
      "view": { "type": "Combo", "label": "##debug_view",
                "items": "Lit\nWireframe\nAlbedo\nNormals\nLighting Only\nShadow Buffer\nOcclusion",
                "value": 0, "order": 1 },
      "overlay_label": { "type": "Label", "text": "Overlays", "order": 2 },
      "grid": { "type": "Checkbox", "label": "Grid", "value": false, "order": 3 },
      "nav": { "type": "Checkbox", "label": "Navigation", "value": false, "order": 4 },
      "collision": { "type": "Checkbox", "label": "Collision & Occluders", "value": false, "order": 5 }
    } }
  }
})";

constexpr int32_t kViewCount = 6;

} // namespace

debug_window::debug_window(dynamic&& base) : form(std::move(base)) {}

debug_window::~debug_window() {
  if (!active_ || !sync_ctx_)
    return;
  auto reset = [](const context& gs) {
    if (gs.editor_manager)
      gs.editor_manager->set_game_debug_tools(false);
  };
  if (wish::detail::current_context) {
    reset(static_cast<const context&>(*wish::detail::current_context));
  } else {
    auto sess = wish::context_rlock{*sync_ctx_};
    reset(static_cast<const context&>(*sess));
  }
}

void debug_window::on_init() {
  internal_root_key_ = next_available_key("__form_debug_window_");
  auto tree = wish::import_json(kDebugWindowLayout);

  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    scale_ui_sizes(*elem);
  }
  tree.with("vbox.view", [&](const auto& e) { view_id_ = wish_id_of(e); });
  tree.with("vbox.grid", [&](const auto& e) { grid_id_ = wish_id_of(e); });
  tree.with("vbox.nav", [&](const auto& e) { nav_id_ = wish_id_of(e); });
  tree.with("vbox.collision",
            [&](const auto& e) { collision_id_ = wish_id_of(e); });
  sess().ui_objects.merge(std::move(tree), internal_root_key_);
  set_active(true);
}

void debug_window::set_active(bool active) {
  auto& gs = static_cast<context&>(sess());
  active_ = active;
  if (!gs.editor_manager)
    return;
  gs.editor_manager->set_game_debug_tools(active);
  if (!active) {
    gs.editor_manager->set_debug_view(viewport_debug_view::normal);
    gs.editor_manager->set_show_grid(false);
    gs.editor_manager->set_show_nav_overlay(false);
    gs.editor_manager->set_show_physics_overlay(false);
  }
}

void debug_window::on_event(key_t widget_id, key_t event_name,
                            const dynamic& payload) {
  if (event_name != "changed"_key)
    return;
  auto lock = wish::context_wlock{*sync_ctx_};
  dispatch_scope scope{*lock};
  auto& gs = static_cast<context&>(*lock);
  if (!gs.editor_manager)
    return;
  if (widget_id == view_id_) {
    const int32_t index = std::clamp(
        payload.get_as<int32_t>("value"_key, 0), 0, kViewCount - 1);
    gs.editor_manager->set_debug_view(static_cast<viewport_debug_view>(index));
  } else if (widget_id == grid_id_) {
    gs.editor_manager->set_show_grid(payload.get_as<bool>("value"_key, false));
  } else if (widget_id == nav_id_) {
    gs.editor_manager->set_show_nav_overlay(
        payload.get_as<bool>("value"_key, false));
  } else if (widget_id == collision_id_) {
    gs.editor_manager->set_show_physics_overlay(
        payload.get_as<bool>("value"_key, false));
  }
}

void register_debug_window() {
  auto proto = dynamic_ptr{"DebugWindow"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("DebugWindow"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "The player's Debug panel: render view modes and overlays. See "
      "spec/21_editor_ux/DESIGN.md."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      key_t{0U},
      dynamic::make_factory<debug_window>("genie"_key, "DebugWindow"_key));
}

} // namespace bdg::genie
