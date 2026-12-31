// MIT License © 2026 Binary Dice Games
/// @file game_shell.cpp
/// @brief Implementation of the GameShell form (game_shell.hpp).
#include "src/imgui/ui_scale.hpp"
#include "src/editor/game_shell.hpp"
#include "src/server/scene_manager.hpp"

#include "src/editor/debug_window.hpp"
#include "src/editor/editor_ui_util.hpp"
#include "src/editor/log_window.hpp"
#include "src/editor/performance_window.hpp"
#include "src/config/config.hpp"
#include "src/input/input_manager.hpp"
#include "src/server/genie_context.hpp"

#include "src/rmi/shared/ids.hpp"
#include "src/player/view_fit.hpp"

#include <ui/ui_importer.hpp>

#include <algorithm>
#include <type_traits>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// The game window: NoTitleBar | NoResize | NoMove | NoScrollbar |
/// NoScrollWithMouse | NoBackground | NoBringToFrontOnFocus | NoDocking. It is
/// a plain window covering the whole player (the renderer sizes it), not a
/// dock tile: ImGui puts a NoBringToFrontOnFocus window behind the ones
/// created before it, so it lies behind the dockspace host and everything
/// docked or floating over it never resizes it. The whole window height goes
/// to the game (a pixel-snapped camera gets whole zoom steps: 720 px / 360
/// units = 2x).
constexpr int32_t kPlayerWindowFlags = 1 | 2 | 4 | 8 | 16 | 128 | 8192 | (1 << 19);
/// ImGuiDockNodeFlags_NoWindowMenuButton. The dockspace host (the overlay's
/// docking area) has a pass-through central node, so with nothing docked it
/// is invisible and the game below gets every click.
constexpr int32_t kDockspaceFlags = 16384;
/// ImGuiWindowFlags_NoMouseInputs | NoNavInputs | NoNavFocus: a panel left
/// visible over the running game takes no input.
constexpr int32_t kInertWindowFlags = 512 | 65536 | 131072;
/// The overlay's menu bar window: NoTitleBar | NoResize | NoMove |
/// NoScrollbar | NoScrollWithMouse | NoCollapse | NoSavedSettings | NoDocking.
/// Not NoBringToFrontOnFocus: ImGui creates such a window behind every other
/// one, i.e. behind the game image.
constexpr int32_t kBarWindowFlags = 1 | 2 | 4 | 8 | 16 | 32 | 256 | (1 << 19);
/// Panels start below the menu bar.
constexpr int32_t kPanelTop = 36;
constexpr int32_t kMargin = 8;
/// Default sizes of the Debug and Log panels (their layouts' width/height).
constexpr int32_t kDebugWidth = 240;
constexpr int32_t kLogWidth = 640;
constexpr int32_t kLogHeight = 220;

/// Pauses or resumes the simulation like the editor's play controls do
/// (`editor_manager`); a no-op when already in the wanted state.
void pause_simulation(context& gs, bool pause) {
  const auto want = pause ? context::simulation_state::paused : context::simulation_state::running;
  if (gs.simulation_now() == want)
    return;
  gs.simulation.store(static_cast<int32_t>(want), std::memory_order_release);
  gs.simulation_clock_reset.store(true, std::memory_order_release);
}

std::string menu_entry(const std::string& label, int order) {
  return "{\"type\":\"MenuItem\",\"label\":\"" + label + "\",\"order\":" + std::to_string(order) + "}";
}

std::string layout_json(const std::string& scene) {
  return "{\"type\":\"DockSpaceViewport\",\"id\":\"genie_game\",\"passthru\":true,\"flags\":" +
      std::to_string(kDockspaceFlags) + ",\"children\":{"
      "\"game\":{\"type\":\"Window\",\"title\":\"Game\",\"width\":800,\"height\":600,\"pos_x\":0,\"pos_y\":0,"
      "\"order\":0,\"flags\":" +
      std::to_string(kPlayerWindowFlags) +
      ",\"children\":{\"view\":{\"type\":\"Viewport\",\"scene\":\"" + scene +
      "\",\"width\":-1,\"height\":-1,\"game_view\":true,\"edge_to_edge\":true,\"order\":0}}},"
      // The overlay's menu bar (F12), full window width and one menu bar
      // tall (the renderer sizes it).
      "\"bar\":{\"type\":\"Window\",\"title\":\"Overlay\",\"width\":800,\"height\":27,\"pos_x\":0,\"pos_y\":0,"
      "\"visible\":false,\"order\":1,\"flags\":" + std::to_string(kBarWindowFlags) +
      ",\"children\":{\"menu\":{\"type\":\"MenuBar\",\"children\":{"
      "\"panels\":{\"type\":\"Menu\",\"label\":\"&Panels\",\"order\":0,\"children\":{"
      "\"perf\":{\"type\":\"Menu\",\"label\":\"&Performance\",\"order\":0,\"children\":{\"compact\":" +
      menu_entry("&Compact", 0) + ",\"full\":" + menu_entry("&Full", 1) + "}},"
      "\"debug\":" + menu_entry("&Debug", 1) + ",\"log\":" + menu_entry("&Log", 2) + "}},"
      "\"game\":{\"type\":\"Menu\",\"label\":\"&Game\",\"order\":1,\"children\":{\"pause\":" +
      menu_entry("&Pause While Open", 0) + ",\"close\":" + menu_entry("&Resume Game", 1) + "}}}}}}}}";
}

} // namespace

void game_shell::on_init() {
  internal_root_key_ = next_available_key("__genie_game_shell_");
  static_cast<context&>(sess()).owns_window = true; // spec/44_game_ui section 8.2
  // The player always shows the active scene (spec/35_async_loading section
  // 4); "scene" only names the one it starts with.
  auto tree = wish::import_json(layout_json("*"));
  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    scale_ui_sizes(*elem);
  }
  tree.with("game.view", [&](const auto& e) {
    view_ = e;
    apply_view_fit(*e, ""); // unset: the view fills the window
  });
  auto id_of = [&](const char* path, key_t& out) {
    tree.with(path, [&](const auto& e) { out = e->template as<key_t>("__wish_id"_key); });
  };
  id_of("bar.menu.panels.perf.compact", menu_perf_compact_id_);
  id_of("bar.menu.panels.perf.full", menu_perf_id_);
  id_of("bar.menu.panels.debug", menu_debug_id_);
  id_of("bar.menu.panels.log", menu_log_id_);
  id_of("bar.menu.game.pause", menu_pause_id_);
  id_of("bar.menu.game.close", menu_close_id_);
  bar_path_ = internal_root_key_ + ".bar";
  sess().ui_objects.merge(std::move(tree), internal_root_key_);
  if (auto it = sess().ui_objects.find(bar_path_); it != sess().ui_objects.end())
    static_cast<context&>(sess()).overlay_bar = it->second; // sized by the renderer
  if (auto it = sess().ui_objects.find(internal_root_key_ + ".game"); it != sess().ui_objects.end())
    static_cast<context&>(sess()).player_window = it->second; // sized by the renderer

  if (config::get_as<bool>("perf.allow", true))
    shortcut_id_ = add_shortcut("perf_key", config::get_as<std::string>("perf.key", "F3"), 1);
  if (config::get_as<bool>("debug.allow", true))
    debug_key_id_ = add_shortcut("debug_key", config::get_as<std::string>("debug.key", "F4"), 2);
  if (config::get_as<bool>("log.allow", true))
    log_key_id_ = add_shortcut("log_key", config::get_as<std::string>("log.key", "F5"), 3);
  if (config::get_as<bool>("overlay.allow", true))
    overlay_key_id_ = add_shortcut("overlay_key", config::get_as<std::string>("overlay.key", "F12"), 4);
}

key_t game_shell::add_shortcut(const std::string& name, const std::string& keys, int32_t order) {
  auto shortcut = wish::ui_element_ptr::create("wish"_key, "Shortcut"_key);
  key_t id = rmi::shared::generate_id();
  ctx().put_object(id, shortcut);
  shortcut["__wish_id"_key] = id;
  (*shortcut)["keys"_key] = keys;
  (*shortcut)["scope"_key] = std::string{"app"};
  (*shortcut)["order"_key] = order;
  // A child of the game window, so it is drawn (and so polled) every frame.
  auto& objects = sess().ui_objects;
  if (auto it = objects.find(internal_root_key_ + ".game"); it != objects.end() && it->second) {
    objects[internal_root_key_ + ".game." + name] = shortcut;
    if (auto* children = it->second->findField<dynamic_ptr>("children"_key); children && *children)
      (**children)[key_t{name}] = dynamic_ptr{shortcut};
    it->second->refresh_children_order();
  }
  return id;
}

void game_shell::on_event(key_t widget_id, key_t event_name, const dynamic&) {
  if (!widget_id.id)
    return;
  const bool pressed = event_name == "pressed"_key;
  const bool clicked = event_name == "clicked"_key;
  auto is = [&](key_t id) { return id.id && widget_id == id; };
  const bool is_perf = pressed && is(shortcut_id_);
  const bool is_debug = pressed && is(debug_key_id_);
  const bool is_log = pressed && is(log_key_id_);
  const bool is_overlay = pressed && is(overlay_key_id_);
  const bool is_menu = clicked && (is(menu_perf_id_) || is(menu_perf_compact_id_) || is(menu_debug_id_) || is(menu_log_id_) ||
                                      is(menu_pause_id_) || is(menu_close_id_));
  if (!is_perf && !is_debug && !is_log && !is_overlay && !is_menu)
    return;
  auto lock = wish::context_wlock{*sync_ctx_};
  dispatch_scope scope{*lock};
  if (is_perf)
    show_performance(static_cast<perf_view>((static_cast<int>(perf_view_) + 1) % 3));
  else if (is_debug || (is_menu && is(menu_debug_id_))) {
    // Default placement: top right.
    const int32_t w = view_width();
    show_panel(debug_, debug_path_, "DebugWindow", debug_visible_ = !debug_visible_,
        std::max(kMargin, w - kDebugWidth - kMargin), kPanelTop);
  } else if (is_log || (is_menu && is(menu_log_id_))) {
    // Default placement: bottom right.
    show_panel(log_, log_path_, "LogWindow", log_visible_ = !log_visible_,
        std::max(kMargin, view_width() - kLogWidth - kMargin),
        std::max(kPanelTop, view_height() - kLogHeight - kMargin));
  }
  else if (is_overlay)
    set_overlay(!overlay_);
  else if (is(menu_perf_id_) || is(menu_perf_compact_id_)) {
    // Clicking the active mode hides the panel again.
    const perf_view want = is(menu_perf_id_) ? perf_view::full : perf_view::compact;
    show_performance(perf_view_ == want ? perf_view::hidden : want);
  }
  else if (is(menu_pause_id_)) {
    pause_on_overlay_ = !pause_on_overlay_;
    if (overlay_)
      pause_simulation(static_cast<context&>(*lock), pause_on_overlay_);
  } else if (is(menu_close_id_))
    set_overlay(false);
  sync_menu();
}

int32_t game_shell::view_width() {
  const int32_t w = static_cast<context&>(sess()).game_view_width.load();
  return w > 0 ? w : 800;
}

int32_t game_shell::view_height() {
  const int32_t h = static_cast<context&>(sess()).game_view_height.load();
  return h > 0 ? h : 600;
}

int32_t game_shell::panel_flags() const {
  // Docking stays allowed: dragging a panel onto the dockspace docks it.
  return overlay_ ? 0 : kInertWindowFlags;
}

void game_shell::apply_panel_flags() {
  auto& objects = sess().ui_objects;
  for (const std::string* path : {&performance_path_, &debug_path_, &log_path_})
    if (auto it = objects.find(*path); !path->empty() && it != objects.end() && it->second)
      (*it->second)["flags"_key] = panel_flags();
}

void game_shell::sync_menu() {
  auto& objects = sess().ui_objects;
  auto check = [&](const char* name, bool on) {
    if (auto it = objects.find(internal_root_key_ + ".bar.menu." + name); it != objects.end() && it->second)
      (*it->second)["checked"_key] = on;
  };
  check("panels.perf.compact", perf_view_ == perf_view::compact);
  check("panels.perf.full", perf_view_ == perf_view::full);
  check("panels.debug", debug_visible_);
  check("panels.log", log_visible_);
  check("game.pause", pause_on_overlay_);
}

void game_shell::set_overlay(bool open) {
  if (overlay_ == open)
    return;
  overlay_ = open;
  auto& gs = static_cast<context&>(sess());
  if (gs.input_manager)
    gs.input_manager->set_captured(open);
  if (pause_on_overlay_)
    pause_simulation(gs, open);
  auto& objects = sess().ui_objects;
  if (auto it = objects.find(bar_path_); it != objects.end() && it->second)
    (*it->second)["visible"_key] = open;
  apply_panel_flags();
  sync_menu();
}

template <typename Window>
void game_shell::show_panel(
    std::shared_ptr<Window>& panel, std::string& path, const char* class_name, bool visible, int32_t x, int32_t y) {
  auto& objects = sess().ui_objects;
  if (!panel) {
    if (!visible)
      return;
    panel = dynamic::instantiate<Window>("genie"_key, key_t{hash(class_name)});
    panel->init(ctx(), sync_ctx_);
    for (auto& [p, elem] : objects) {
      if (!elem || p.find('.') != std::string::npos)
        continue;
      auto h = sess().top_level_handlers.find(key_t{p});
      if (h == sess().top_level_handlers.end() || h->second != panel.get())
        continue;
      path = p;
      (*elem)["closable"_key] = false;
      (*elem)["flags"_key] = panel_flags();
      (*elem)["pos_x"_key] = x;
      (*elem)["pos_y"_key] = y;
      break;
    }
  }
  if (auto it = objects.find(path); it != objects.end() && it->second)
    (*it->second)["visible"_key] = visible;
  if constexpr (std::is_same_v<Window, debug_window>)
    panel->set_active(visible);
  sync_menu();
}

void game_shell::show_performance(perf_view view) {
  if (!shortcut_id_.id) // perf.allow: false
    return;
  perf_view_ = view;
  auto& objects = sess().ui_objects;
  if (!performance_) {
    if (view == perf_view::hidden)
      return;
    performance_ = dynamic::instantiate<performance_window>("genie"_key, "PerformanceWindow"_key);
    performance_->init(ctx(), sync_ctx_);
    for (auto& [path, elem] : objects) {
      if (!elem || path.find('.') != std::string::npos)
        continue;
      auto h = sess().top_level_handlers.find(key_t{path});
      if (h == sess().top_level_handlers.end() || h->second != performance_.get())
        continue;
      performance_path_ = path;
      (*elem)["closable"_key] = false;
      (*elem)["flags"_key] = panel_flags();
      (*elem)["pos_x"_key] = kMargin; // top left
      (*elem)["pos_y"_key] = kPanelTop;
      break;
    }
  }
  auto it = objects.find(performance_path_);
  if (it == objects.end() || !it->second)
    return;
  (*it->second)["visible"_key] = view != perf_view::hidden;
  performance_->set_compact(view == perf_view::compact);
  performance_->set_collecting(view != perf_view::hidden);
  sync_menu();
}

dynamic game_shell::on_set(const dynamic& patch) {
  if (auto* v = patch.findField<std::string>("scene"_key); v && !v->empty()) {
    register_key_name(hash(v->c_str()), *v);
    auto& gs = static_cast<context&>(sess());
    if (gs.scene_manager && gs.scene_manager->find(key_t{*v}))
      gs.scene_manager->set_active(key_t{*v});
  }
  if (auto* v = patch.findField<std::string>("perf"_key); v)
    show_performance(*v == "full" ? perf_view::full : *v == "compact" ? perf_view::compact : perf_view::hidden);
  return patch;
}

void register_game_shell() {
  auto proto = dynamic_ptr{"GameShell"_rkey, {}};
  proto->addField(
      "scene"_rkey,
      field{std::string{}, attr<DisplayName>("Scene"), attr<Description>("Name of the loaded scene to play."),
          attr<Category>("Content")});
  proto->addField(
      "perf"_rkey,
      field{std::string{"hidden"}, attr<DisplayName>("Performance"),
          attr<Description>("Performance overlay: \"hidden\", \"compact\" or \"full\"."),
          attr<Category>("Content")});
  proto->addMethod(
      "__setter"_rkey,
      method{[](dynamic& s, const dynamic& p) -> dynamic { return static_cast<game_shell&>(s).on_set(p); }});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("GameShell"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "The player: a full-window in-game view with no editor panels. See "
      "spec/21_editor_ux/DESIGN.md."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      key_t{0U},
      dynamic::make_factory<game_shell>("genie"_key, "GameShell"_key));
}

} // namespace bdg::genie
