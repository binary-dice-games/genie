// MIT License © 2026 Binary Dice Games
/// @file transform_toolbar.cpp
/// @brief Implementation of the TransformToolbar form.
#include "src/editor/transform_toolbar.hpp"

#include "src/server/genie_context.hpp"

#include "src/rmi/shared/ids.hpp"

#include <ui/ui_importer.hpp>

#include <cstdint>
#include <iterator>

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

template <typename Element>
key_t wish_id_of(const Element& element) {
  return element->template as<key_t>("__wish_id"_key);
}

// Positioned above app/demo_client.cpp's demo Viewport window (pos_x=20,
// pos_y=110) so the toolbar reads as sitting "at the top of the viewport" even
// though it is, architecturally, its own top-level Window like
// Hierarchy/Inspector (see spec/09_editor/DESIGN.md) rather than embedded
// inside the demo window's own layout. "Color Buffer"/"Normal Buffer"/"Depth
// Buffer" only actually do anything under a "Deferred" Viewport
// (editor_manager::viewport_debug_view's doc comment) -- offered here
// unconditionally anyway (this toolbar has no reference to any particular
// Viewport's own "render_mode" field to gate on, the
// single-toolbar-drives-whichever-Viewport-is-rendering convention in
// spec/09_editor/DESIGN.md's "Render-mode debug view + grid overlay" section)
// rather than needing a second, Viewport-aware widget set; a Forward Viewport
// just degrades to "Normal" for those three, same as
// render_viewport_deferred()'s own contract for a non-deferred-capable
// renderer.
constexpr const char* kToolbarLayout = R"({
  "type": "Window",
  "title": "Transform Tools",
  "width": 300, "height": 150,
  "pos_x": 20, "pos_y": 20,
  "children": {
    "toolbar": {
      "type": "HorizontalLayout",
      "spacing": 12.0,
      "children": {
        "tool_pan": { "type": "RadioButton", "label": "Pan", "active": true },
        "tool_move": { "type": "RadioButton", "label": "Move", "active": false },
        "tool_rotate": { "type": "RadioButton", "label": "Rotate", "active": false },
        "tool_scale": { "type": "RadioButton", "label": "Scale", "active": false }
      }
    },
    "render_mode": {
      "type": "Combo",
      "label": "Render Mode",
      "items": "Normal\nWireframe\nColor Buffer\nNormal Buffer\nDepth Buffer",
      "value": 0
    },
    "show_grid": {
      "type": "Checkbox",
      "label": "Show Grid",
      "value": false
    }
  }
})";

} // namespace

// ── transform_toolbar ────────────────────────────────────────────────────────

transform_toolbar::transform_toolbar(dynamic&& base) : form(std::move(base)) {}

// No event subscriptions to tear down (see the class doc comment) -- unlike
// ~hierarchy_window()/~inspector_window(), there is nothing to unsubscribe.
transform_toolbar::~transform_toolbar() = default;

void transform_toolbar::on_init() {
  internal_root_key_ = next_available_key("__form_transform_toolbar_");
  auto tree = wish::import_json(kToolbarLayout);

  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
  }

  window_id_ = (*tree[""])["__wish_id"_key].as<key_t>();
  tree.with("toolbar.tool_pan", [&](const auto& e) {
    tool_pan_ptr_ = e;
    tool_pan_id_ = wish_id_of(e);
  });
  tree.with("toolbar.tool_move", [&](const auto& e) {
    tool_move_ptr_ = e;
    tool_move_id_ = wish_id_of(e);
  });
  tree.with("toolbar.tool_rotate", [&](const auto& e) {
    tool_rotate_ptr_ = e;
    tool_rotate_id_ = wish_id_of(e);
  });
  tree.with("toolbar.tool_scale", [&](const auto& e) {
    tool_scale_ptr_ = e;
    tool_scale_id_ = wish_id_of(e);
  });
  tree.with("render_mode", [&](const auto& e) { render_mode_id_ = wish_id_of(e); });
  tree.with("show_grid", [&](const auto& e) { show_grid_id_ = wish_id_of(e); });

  sess().ui_objects.merge(std::move(tree), internal_root_key_);
}

// ── Event routing ─────────────────────────────────────────────────────────────

void transform_toolbar::select_tool(context& gs, transform_tool tool) {
  tool_pan_ptr_["active"_key] = tool == transform_tool::none;
  tool_move_ptr_["active"_key] = tool == transform_tool::move;
  tool_rotate_ptr_["active"_key] = tool == transform_tool::rotate;
  tool_scale_ptr_["active"_key] = tool == transform_tool::scale;

  if (gs.editor_manager)
    gs.editor_manager->set_tool(tool);
}

// Maps the render-mode Combo's 0-based selected index (its "items" order,
// kToolbarLayout above) onto viewport_debug_view -- an out-of-range index
// (shouldn't happen: the client can only select an actual "items" entry)
// falls back to "Normal" rather than leaving the prior mode in place, so a
// malformed payload can't silently wedge the Viewport into a stale debug
// view.
void transform_toolbar::select_debug_view(context& gs, int32_t combo_index) {
  static constexpr viewport_debug_view kViews[] = {
      viewport_debug_view::normal,
      viewport_debug_view::wireframe,
      viewport_debug_view::color_buffer,
      viewport_debug_view::normal_buffer,
      viewport_debug_view::depth_buffer,
  };
  viewport_debug_view view = viewport_debug_view::normal;
  if (combo_index >= 0 && static_cast<size_t>(combo_index) < std::size(kViews))
    view = kViews[combo_index];
  if (gs.editor_manager)
    gs.editor_manager->set_debug_view(view);
}

void transform_toolbar::on_event(key_t widget_id, key_t event_name, const dynamic& payload) {
  // Mirrors hierarchy_window::on_event()'s locked-scope pattern -- required
  // here too, since select_tool() mutates the RadioButtons' own "active"
  // fields in ctx().objects. Unlike hierarchy_window/inspector_window, no
  // dispatch() call follows: none of set_tool()/set_debug_view()/
  // set_show_grid() publishes an event to drain (see editor_manager.hpp's
  // doc comment on why a Viewport doesn't need one).
  auto sess = wish::context_wlock{*sync_ctx_};
  auto& gs = static_cast<context&>(*sess);

  if (widget_id == window_id_ && event_name == "closed"_key) {
    remove_internal_objects();
    return;
  }
  if (event_name == "clicked"_key) {
    if (widget_id == tool_pan_id_)
      select_tool(gs, transform_tool::none);
    else if (widget_id == tool_move_id_)
      select_tool(gs, transform_tool::move);
    else if (widget_id == tool_rotate_id_)
      select_tool(gs, transform_tool::rotate);
    else if (widget_id == tool_scale_id_)
      select_tool(gs, transform_tool::scale);
    return;
  }
  if (event_name != "changed"_key)
    return;
  if (widget_id == render_mode_id_)
    select_debug_view(gs, payload.as<int32_t>("value"_key));
  else if (widget_id == show_grid_id_ && gs.editor_manager)
    gs.editor_manager->set_show_grid(payload.as<bool>("value"_key));
}

// ── registration ──────────────────────────────────────────────────────────────

void register_transform_toolbar() {
  auto proto = dynamic_ptr{"TransformToolbar"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("TransformToolbar"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Unity-style Move/Rotate/Scale toolbar: drives editor_manager::set_tool(), read by "
      "render_viewport() to draw/drive the selected object's transform gizmo. Also drives "
      "set_debug_view() (render mode: Normal/Wireframe/Color/Normal/Depth buffer) and "
      "set_show_grid() (viewport grid overlay + gizmo Ctrl-snap). See spec/09_editor/DESIGN.md."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      key_t{0U},
      dynamic::make_factory<transform_toolbar>("genie"_key, "TransformToolbar"_key));
}

} // namespace bdg::genie
