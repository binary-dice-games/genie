// MIT License © 2026 Binary Dice Games
/// @file world_window.cpp
#include "src/editor/world_window.hpp"

#include "src/imgui/ui_scale.hpp"
#include "src/rmi/shared/ids.hpp"

#include <ui/ui_importer.hpp>

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

// Unpositioned, so it docks: EditorShell's DockLayout places it. The map
// takes the wheel and the drags: the window itself must not scroll
// (NoScrollbar | NoScrollWithMouse).
constexpr const char* kWorldWindowLayout = R"json({
  "type": "Window", "title": "World", "width": 800, "height": 420, "flags": 24,
  "children": { "editor": { "type": "WorldEditor" } }
})json";

} // namespace

world_window::world_window(dynamic&& base) : form(std::move(base)) {}

void world_window::on_init() {
  internal_root_key_ = next_available_key("__form_world_window_");
  auto tree = wish::import_json(kWorldWindowLayout);
  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    const key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    scale_ui_sizes(*elem);
  }
  sess().ui_objects.merge(std::move(tree), internal_root_key_);
}

void register_world_window() {
  auto proto = dynamic_ptr{"WorldWindow"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("WorldWindow"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("The map of a world: draw its scenes' bounds, open a scene. See docs/worlds.md."));
  dynamic::addClass("genie"_key, std::move(proto), key_t{0U},
                    dynamic::make_factory<world_window>("genie"_key, "WorldWindow"_key));
}

} // namespace bdg::genie
