// MIT License © 2026 Binary Dice Games
/// @file transform_toolbar.cpp
/// @brief Implementation of the TransformToolbar form.
#include "src/editor/transform_toolbar.hpp"

#include "src/server/genie_context.hpp"

#include "src/rmi/shared/ids.hpp"

#include <ui/ui_importer.hpp>

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

template <typename Element>
key_t wish_id_of(const Element& element) {
  return element->template as<key_t>("__wish_id"_key);
}

// Positioned above app/main.cpp's demo Viewport window (pos_x=20, pos_y=110)
// so the toolbar reads as sitting "at the top of the viewport" even though
// it is, architecturally, its own top-level Window like Hierarchy/Inspector
// (see src/editor/DESIGN.md) rather than embedded inside the demo window's
// own layout.
constexpr const char* kToolbarLayout = R"({
  "type": "Window",
  "title": "Transform Tools",
  "width": 300, "height": 70,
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

void transform_toolbar::on_event(key_t widget_id, key_t event_name, const dynamic&) {
  // Mirrors hierarchy_window::on_event()'s locked-scope pattern -- required
  // here too, since select_tool() mutates the RadioButtons' own "active"
  // fields in ctx().objects. Unlike hierarchy_window/inspector_window, no
  // dispatch() call follows: set_tool() publishes no event to drain (see
  // editor_manager.hpp's doc comment on why a Viewport doesn't need one).
  auto sess = wish::context_wlock{*sync_ctx_};
  auto& gs = static_cast<context&>(*sess);

  if (widget_id == window_id_ && event_name == "closed"_key) {
    remove_internal_objects();
    return;
  }
  if (event_name != "clicked"_key)
    return;
  if (widget_id == tool_pan_id_)
    select_tool(gs, transform_tool::none);
  else if (widget_id == tool_move_id_)
    select_tool(gs, transform_tool::move);
  else if (widget_id == tool_rotate_id_)
    select_tool(gs, transform_tool::rotate);
  else if (widget_id == tool_scale_id_)
    select_tool(gs, transform_tool::scale);
}

// ── registration ──────────────────────────────────────────────────────────────

void register_transform_toolbar() {
  auto proto = dynamic_ptr{"TransformToolbar"_key, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("TransformToolbar"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Unity-style Move/Rotate/Scale toolbar: drives editor_manager::set_tool(), "
                        "read by render_viewport() to draw/drive the selected object's transform "
                        "gizmo. See src/editor/DESIGN.md."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      key_t{0U},
      dynamic::make_factory<transform_toolbar>("genie"_key, "TransformToolbar"_key));
}

} // namespace bdg::genie
