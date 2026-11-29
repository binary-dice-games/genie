// MIT License © 2026 Binary Dice Games
/// @file editor_manager.cpp
/// @brief Implementation of editor_manager.
#include "src/editor/editor_manager.hpp"

#include "src/editor/editor_command.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/scene.hpp"
#include "src/logging/genie_log.hpp"
#include "src/server/genie_context.hpp"

#include <filesystem>
#include <iostream>

#include <algorithm>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

editor_manager_ptr editor_manager::instantiate(scene_manager_ptr scene_mgr, event_manager_ptr event_mgr) {
  return std::make_shared<editor_manager>(
      dynamic::instantiate("genie"_key, "__GenieEditorManager"_key), std::move(scene_mgr), std::move(event_mgr));
}

editor_manager::editor_manager(dynamic&& base, scene_manager_ptr scene_mgr, event_manager_ptr event_mgr)
    : dynamic(std::move(base)), scene_manager_(std::move(scene_mgr)), event_manager_(std::move(event_mgr)) {
  // Explicit, not relied on via tool_'s own default construction: unlike
  // selection_ (std::optional, always safely "empty" by default) or the
  // undo/redo stacks (std::vector, always safely empty), transform_tool is a
  // plain enum with no inherent empty state -- synchronized<T>'s default
  // construction of a bare enum leaves it value-initialized only if
  // synchronized<T> itself value-initializes T, which is not guaranteed
  // (and was observed not to happen: TransformToolbarTest.
  // PanStartsActiveAndOthersDoNot caught current_tool() returning
  // uninitialized garbage before this line was added).
  *tool_.wlock() = transform_tool::none;
  // Same explicit-initialization rationale as tool_ above.
  *debug_view_.wlock() = viewport_debug_view::normal;
  *show_grid_.wlock() = false;
  *show_nav_overlay_.wlock() = false;
}

editor_manager::~editor_manager() = default;

bool editor_manager::execute(context& ctx, std::unique_ptr<editor_command> cmd) {
  // A locked layer refuses every edit, whichever UI (or MCP tool) sent it
  // (spec/09_editor/DESIGN.md section 3, "Layer visibility and lock").
  if (cmd->edits_locked_layer(ctx)) {
    log_warning(kLogEditor, "'" + cmd->description() + "' refused: the layer is locked (unlock it in the Hierarchy)");
    return false;
  }
  cmd->redo(ctx);
  ++*revision_.wlock();
  {
    auto grp = group_.wlock();
    if (*grp) {
      (*grp)->add(std::move(cmd));
      if (event_manager_)
        event_manager_->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
      return true;
    }
  }
  undo_stack_.wlock()->push_back(std::move(cmd));
  redo_stack_.wlock()->clear();
  if (event_manager_)
    event_manager_->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
  return true;
}

bool editor_manager::begin_group(std::string label) {
  auto grp = group_.wlock();
  if (*grp)
    return false;
  *grp = std::make_unique<group_command>(std::move(label));
  return true;
}

void editor_manager::end_group() {
  std::unique_ptr<group_command> grp;
  {
    auto lp = group_.wlock();
    grp = std::move(*lp);
  }
  if (!grp || grp->empty())
    return;
  undo_stack_.wlock()->push_back(std::move(grp));
  redo_stack_.wlock()->clear();
}

void editor_manager::abort_group(context& ctx) {
  std::unique_ptr<group_command> grp;
  {
    auto lp = group_.wlock();
    grp = std::move(*lp);
  }
  if (!grp || grp->empty())
    return;
  grp->undo(ctx);
  ++*revision_.wlock();
  if (event_manager_)
    event_manager_->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
}

bool editor_manager::in_group() const {
  return *group_.rlock() != nullptr;
}

uint64_t editor_manager::revision() const {
  return *revision_.rlock();
}

size_t editor_manager::undo_depth() const {
  return undo_stack_.rlock()->size();
}

size_t editor_manager::redo_depth() const {
  return redo_stack_.rlock()->size();
}

std::vector<std::string> editor_manager::undo_descriptions(size_t limit) const {
  std::vector<std::string> out;
  auto lp = undo_stack_.rlock();
  for (auto it = lp->rbegin(); it != lp->rend() && out.size() < limit; ++it)
    out.push_back((*it)->description());
  return out;
}

std::vector<std::string> editor_manager::redo_descriptions(size_t limit) const {
  std::vector<std::string> out;
  auto lp = redo_stack_.rlock();
  for (auto it = lp->rbegin(); it != lp->rend() && out.size() < limit; ++it)
    out.push_back((*it)->description());
  return out;
}

void editor_manager::set_active_scene(key_t scene) {
  *active_scene_.wlock() = scene;
}

key_t editor_manager::active_scene() const {
  return *active_scene_.rlock();
}

void editor_manager::mark_ui_attached() {
  *ui_attached_.wlock() = true;
}

bool editor_manager::ui_attached() const {
  return *ui_attached_.rlock();
}

bool editor_manager::undo(context& ctx) {
  std::unique_ptr<editor_command> cmd;
  {
    auto lp = undo_stack_.wlock();
    if (lp->empty())
      return false;
    cmd = std::move(lp->back());
    lp->pop_back();
  }
  cmd->undo(ctx);
  ++*revision_.wlock();
  redo_stack_.wlock()->push_back(std::move(cmd));
  if (event_manager_)
    event_manager_->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
  return true;
}

bool editor_manager::redo(context& ctx) {
  std::unique_ptr<editor_command> cmd;
  {
    auto lp = redo_stack_.wlock();
    if (lp->empty())
      return false;
    cmd = std::move(lp->back());
    lp->pop_back();
  }
  cmd->redo(ctx);
  ++*revision_.wlock();
  undo_stack_.wlock()->push_back(std::move(cmd));
  if (event_manager_)
    event_manager_->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
  return true;
}

bool editor_manager::can_undo() const {
  return !undo_stack_.rlock()->empty();
}

std::string editor_manager::undo_description() const {
  auto lp = undo_stack_.rlock();
  return lp->empty() ? std::string{} : lp->back()->description();
}

std::string editor_manager::redo_description() const {
  auto lp = redo_stack_.rlock();
  return lp->empty() ? std::string{} : lp->back()->description();
}

void editor_manager::request_frame() {
  ++*frame_requests_.wlock();
  // Wakes the subscribed views (they compare the counter on refresh).
  if (event_manager_)
    event_manager_->send("on_editor_select_object"_key, key_t{0U}, nullptr);
}

uint64_t editor_manager::frame_requests() const {
  return *frame_requests_.rlock();
}

void editor_manager::request_rename() {
  ++*rename_requests_.wlock();
  if (event_manager_)
    event_manager_->send("on_editor_select_object"_key, key_t{0U}, nullptr);
}

uint64_t editor_manager::rename_requests() const {
  return *rename_requests_.rlock();
}

// ── Play mode ────────────────────────────────────────────────────────────────

namespace {

void set_simulation(context& ctx, context::simulation_state st) {
  ctx.simulation.store(static_cast<int32_t>(st), std::memory_order_release);
  ctx.simulation_clock_reset.store(true, std::memory_order_release);
}

} // namespace

editor_manager::play_state editor_manager::current_play_state(const context& ctx) const {
  switch (ctx.simulation_now()) {
  case context::simulation_state::running:
    return play_state::playing;
  case context::simulation_state::paused:
    return play_state::paused;
  case context::simulation_state::stopped:
    break;
  }
  return play_state::editing;
}

void editor_manager::enter_edit_mode(context& ctx) {
  set_simulation(ctx, context::simulation_state::stopped);
  ctx.pending_steps.store(0, std::memory_order_release);
}

void editor_manager::play(context& ctx) {
  const auto state = current_play_state(ctx);
  if (state == play_state::playing)
    return;
  log_info(kLogEditor, state == play_state::paused ? "resume play mode" : "enter play mode");
  if (state == play_state::editing && scene_manager_) {
    // Snapshot every loaded scene, so Stop can bring back the edit-time state.
    std::vector<std::pair<key_t, std::string>> snapshots;
    std::error_code ec;
    std::filesystem::create_directories(ctx.resource_dir / "genie" / "play", ec);
    int index = 0;
    scene_manager_->for_each_scene([&](key_t name, scene&) {
      snapshots.emplace_back(name, "genie/play/" + std::to_string(index++) + ".scene");
    });
    for (auto& [name, path] : snapshots) {
      try {
        scene_manager_->save(name, path);
      } catch (const std::exception& e) {
        log_error(kLogEditor, std::string("play: cannot snapshot scene: ") + e.what());
      }
    }
    *play_snapshots_.wlock() = std::move(snapshots);
    *play_undo_mark_.wlock() = undo_stack_.rlock()->size();
  }
  set_simulation(ctx, context::simulation_state::running);
  if (event_manager_)
    event_manager_->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
}

void editor_manager::pause(context& ctx) {
  if (current_play_state(ctx) != play_state::playing)
    return;
  set_simulation(ctx, context::simulation_state::paused);
  if (event_manager_)
    event_manager_->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
}

void editor_manager::step(context& ctx) {
  const auto state = current_play_state(ctx);
  if (state == play_state::editing)
    play(ctx); // Unity: Step from edit mode starts playing, paused
  if (current_play_state(ctx) == play_state::playing)
    set_simulation(ctx, context::simulation_state::paused);
  ctx.pending_steps.fetch_add(1, std::memory_order_acq_rel);
  if (event_manager_)
    event_manager_->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
}

void editor_manager::stop(context& ctx) {
  log_info(kLogEditor, "stop play mode");
  if (current_play_state(ctx) == play_state::editing)
    return;
  set_simulation(ctx, context::simulation_state::stopped);
  ctx.pending_steps.store(0, std::memory_order_release);
  auto snapshots = std::move(*play_snapshots_.wlock());
  play_snapshots_.wlock()->clear();
  if (scene_manager_) {
    for (auto& [name, path] : snapshots) {
      try {
        scene_manager_->load(path, name);
      } catch (const std::exception& e) {
        log_error(kLogEditor, std::string("stop: cannot restore scene: ") + e.what());
      }
      std::error_code ec;
      std::filesystem::remove(ctx.resource_dir / path, ec);
    }
  }
  // Edits made while playing applied to the discarded play-time scene:
  // drop them from the history (Unity discards play-mode changes too).
  {
    size_t mark = *play_undo_mark_.rlock();
    auto lp = undo_stack_.wlock();
    if (lp->size() > mark)
      lp->resize(mark);
  }
  redo_stack_.wlock()->clear();
  // The selection survives by stable id; drop entries that no longer exist.
  {
    auto lp = selection_.wlock();
    lp->erase(std::remove_if(lp->begin(), lp->end(),
                             [&](const object_ref& ref) { return resolve_object(ctx, ref) == nullptr; }),
              lp->end());
  }
  if (event_manager_) {
    event_manager_->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
    event_manager_->send("on_editor_select_object"_key, key_t{0U}, nullptr);
  }
}

void editor_manager::clear_history() {
  undo_stack_.wlock()->clear();
  redo_stack_.wlock()->clear();
}

bool editor_manager::can_redo() const {
  return !redo_stack_.rlock()->empty();
}

namespace {

/// @brief Publishes `"on_editor_select_object"_key` reflecting @p selection's
///        primary (last) entry, or a null payload if empty -- the exact
///        shape `select()`/`clear_selection()` always published, reused here
///        for `toggle_selection()`/`set_selection()` too, since every
///        subscriber does a full refresh regardless of payload content (see
///        the class doc comment's "Event delivery is enqueue-only" section).
void publish_selection_changed(event_manager& em, const std::vector<object_ref>& selection) {
  if (selection.empty()) {
    em.send("on_editor_select_object"_key, key_t{0U}, nullptr);
    return;
  }
  const object_ref& primary = selection.back();
  auto payload = dynamic_ptr{key_t{0U}, {}};
  payload["scene_name"_key] = primary.scene_name;
  payload["object_id"_key] = primary.object_id;
  em.send("on_editor_select_object"_key, key_t{0U}, payload);
}

} // namespace

void editor_manager::select(object_ref ref) {
  *layer_selection_.wlock() = std::nullopt;
  *asset_selection_.wlock() = std::nullopt;
  *selection_.wlock() = std::vector<object_ref>{ref};
  if (event_manager_)
    publish_selection_changed(*event_manager_, {ref});
}

void editor_manager::toggle_selection(object_ref ref) {
  *layer_selection_.wlock() = std::nullopt;
  *asset_selection_.wlock() = std::nullopt;
  std::vector<object_ref> updated;
  {
    auto lp = selection_.wlock();
    auto it = std::find(lp->begin(), lp->end(), ref);
    if (it != lp->end())
      lp->erase(it);
    else
      lp->push_back(ref);
    updated = *lp;
  }
  if (event_manager_)
    publish_selection_changed(*event_manager_, updated);
}

void editor_manager::set_selection(std::vector<object_ref> refs) {
  *layer_selection_.wlock() = std::nullopt;
  *asset_selection_.wlock() = std::nullopt;
  *selection_.wlock() = refs;
  if (event_manager_)
    publish_selection_changed(*event_manager_, refs);
}

void editor_manager::select_asset(std::string asset_class, std::string path) {
  *layer_selection_.wlock() = std::nullopt;
  selection_.wlock()->clear();
  *asset_selection_.wlock() = std::make_pair(std::move(asset_class), std::move(path));
  if (event_manager_)
    event_manager_->send("on_editor_select_object"_key, key_t{0U}, nullptr);
}

void editor_manager::notify_asset_loaded(const std::string& asset_class, const std::string& path) {
  {
    auto lp = asset_selection_.rlock();
    if (!*lp || (*lp)->first != asset_class || (*lp)->second != path)
      return;
  }
  if (event_manager_)
    event_manager_->send("on_editor_select_object"_key, key_t{0U}, nullptr);
}

std::optional<std::pair<std::string, std::string>> editor_manager::current_asset() const {
  return *asset_selection_.rlock();
}

void editor_manager::clear_selection() {
  *layer_selection_.wlock() = std::nullopt;
  *asset_selection_.wlock() = std::nullopt;
  selection_.wlock()->clear();
  if (event_manager_)
    event_manager_->send("on_editor_select_object"_key, key_t{0U}, nullptr);
}

void editor_manager::set_active_layer(key_t scene_name, key_t layer_key) {
  *active_layer_.wlock() = std::make_pair(scene_name, layer_key);
}

std::optional<key_t> editor_manager::active_layer(context& ctx, key_t scene_name) {
  scene_ptr sc = scene_manager_ ? scene_manager_->find(scene_name) : nullptr;
  if (!sc)
    return std::nullopt;

  // The primary selected object's layer wins, so the grid and the gizmo's
  // snap always agree (DESIGN 3.3 invariant).
  if (auto primary = current_selection(); primary && primary->scene_name == scene_name) {
    if (object* obj = resolve_object(ctx, *primary)) {
      auto ud = std::dynamic_pointer_cast<object_parent>(obj->getUserdata());
      std::optional<key_t> found;
      if (ud && ud->owning_layer) {
        sc->for_each_layer_ordered([&](key_t key, layer& lyr) {
          if (&lyr == ud->owning_layer)
            found = key;
        });
      }
      if (found) {
        set_active_layer(scene_name, *found);
        return found;
      }
    }
  }

  if (auto stored = *active_layer_.rlock();
      stored && stored->first == scene_name && resolve_layer(ctx, scene_name, stored->second))
    return stored->second;

  // Fallback: the first reference-plane layer (distance 1, not screen-space)
  // in draw order -- the gameplay layer of a parallax scene -- else the first
  // layer.
  std::optional<key_t> first;
  std::optional<key_t> first_reference;
  sc->for_each_layer_ordered([&](key_t key, layer& lyr) {
    if (!first)
      first = key;
    if (!first_reference && !lyr.screen_space() && lyr.camera_distance() == 1.0f)
      first_reference = key;
  });
  return first_reference ? first_reference : first;
}

void editor_manager::select_layer(key_t scene_name, key_t layer_key) {
  *asset_selection_.wlock() = std::nullopt;
  selection_.wlock()->clear();
  *layer_selection_.wlock() = std::make_pair(scene_name, layer_key);
  set_active_layer(scene_name, layer_key);
  if (event_manager_)
    event_manager_->send("on_editor_select_object"_key, key_t{0U}, nullptr);
}

std::optional<std::pair<key_t, key_t>> editor_manager::selected_layer() const {
  return *layer_selection_.rlock();
}

std::optional<object_ref> editor_manager::current_selection() const {
  auto lp = selection_.rlock();
  if (lp->empty())
    return std::nullopt;
  return lp->back();
}

std::vector<object_ref> editor_manager::selected_objects() const {
  return *selection_.rlock();
}

bool editor_manager::is_selected(const object_ref& ref) const {
  auto lp = selection_.rlock();
  return std::find(lp->begin(), lp->end(), ref) != lp->end();
}

void editor_manager::set_tool(transform_tool tool) {
  *tool_.wlock() = tool;
  if (tool != transform_tool::none)
    *tile_tool_.wlock() = tile_tool::none;
}

void editor_manager::set_tile_tool(tile_tool tool) {
  *tile_tool_.wlock() = tool;
  if (tool != tile_tool::none)
    *tool_.wlock() = transform_tool::none;
}

tile_tool editor_manager::current_tile_tool() const {
  return *tile_tool_.rlock();
}

void editor_manager::set_tile_brush(tile_brush brush) {
  *tile_brush_.wlock() = brush;
}

tile_brush editor_manager::current_tile_brush() const {
  return *tile_brush_.rlock();
}

void editor_manager::set_tile_brush_size(int32_t size) {
  *tile_brush_size_.wlock() = std::clamp<int32_t>(size, 1, 9);
}

int32_t editor_manager::tile_brush_size() const {
  return *tile_brush_size_.rlock();
}

void editor_manager::set_show_tile_grid(bool show) {
  *show_tile_grid_.wlock() = show;
}

bool editor_manager::show_tile_grid() const {
  return *show_tile_grid_.rlock();
}

transform_tool editor_manager::current_tool() const {
  return *tool_.rlock();
}

void editor_manager::set_debug_view(viewport_debug_view view) {
  log_debug(kLogRendering, "viewport debug view -> " + std::to_string(static_cast<int>(view)));
  *debug_view_.wlock() = view;
}

viewport_debug_view editor_manager::current_debug_view() const {
  return *debug_view_.rlock();
}

void editor_manager::set_show_grid(bool show) {
  *show_grid_.wlock() = show;
}

bool editor_manager::show_grid() const {
  return *show_grid_.rlock();
}

void editor_manager::set_gizmo_category_visible(const std::string& category, bool visible) {
  auto hidden = hidden_gizmo_categories_.wlock();
  if (visible)
    hidden->erase(category);
  else
    hidden->insert(category);
}

bool editor_manager::gizmo_category_visible(const std::string& category) const {
  return !hidden_gizmo_categories_.rlock()->count(category);
}

void editor_manager::set_show_nav_overlay(bool show) {
  *show_nav_overlay_.wlock() = show;
}

bool editor_manager::show_nav_overlay() const {
  return *show_nav_overlay_.rlock();
}

void editor_manager::set_nav_test_path(std::vector<vec2> path) {
  *nav_test_path_.wlock() = std::move(path);
}

std::vector<vec2> editor_manager::nav_test_path() const {
  return *nav_test_path_.rlock();
}

void register_editor_manager() {
  auto proto = dynamic_ptr{"__GenieEditorManager"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Editor Manager"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-session undo/redo command queue and transient selection state for "
                        "the editor. Not exposed over RMI -- see editor_manager's class comment."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
