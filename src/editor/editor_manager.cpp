// MIT License © 2026 Binary Dice Games
/// @file editor_manager.cpp
/// @brief Implementation of editor_manager.
#include "src/editor/animation_session.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/input/input_manager.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/server/scene_manager.hpp"

#include "src/editor/editor_command.hpp"
#include "src/editor/sketch_tool.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/scene.hpp"
#include "src/logging/genie_log.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/package_manager.hpp"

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
  // (and was observed not to happen: a test caught current_tool() returning
  // uninitialized garbage before this line was added).
  *tool_.wlock() = transform_tool::none;
  *pivot_mode_.wlock() = pivot_mode::center;
  *gizmo_space_.wlock() = gizmo_space::local;
  // What the Scene windows first show: top, front, side and isometric.
  views_[1].pitch = view_pitch::side;
  views_[2].pitch = view_pitch::side;
  views_[2].direction = view_heading::east;
  views_[3].pitch = view_pitch::isometric;
  // Same explicit-initialization rationale as tool_ above.
  *show_grid_.wlock() = false;
  *show_nav_overlay_.wlock() = false;
  *show_physics_overlay_.wlock() = false;
  *show_sketch_.wlock() = true;
  *sketch_inactive_alpha_.wlock() = 0.35f;
  *sketch_mode_.wlock() = false;
  sketch_tool_ = std::make_unique<sketch_tool>();
}

editor_manager::~editor_manager() = default;

bool editor_manager::execute(context& ctx, std::unique_ptr<editor_command> cmd, uint64_t merge_id) {
  // A locked layer refuses every edit, whichever UI (or MCP tool) sent it
  // (spec/09_editor/DESIGN.md section 3, "Layer visibility and lock").
  if (cmd->edits_locked_layer(ctx)) {
    log_warning(kLogEditor, "'" + cmd->describe(ctx) + "' refused: the layer is locked (unlock it in the Hierarchy)");
    return false;
  }
  // The label describes the state before the command runs (a removed
  // object's name), so it is captured first (spec/29_undo_history 5.1).
  cmd->capture_label(ctx);
  // Record mode turns a property edit into animation keys (spec/37).
  if (ctx.animation_session && ctx.animation_session->record(ctx, *cmd, merge_id))
    return true;
  cmd->redo(ctx);
  ++*revision_.wlock();
  {
    auto grp = group_.wlock();
    if (*grp) {
      (*grp)->add(std::move(cmd));
      *merge_id_.wlock() = 0;
      if (event_manager_)
        event_manager_->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
      return true;
    }
  }
  // One gesture on one property is one entry (spec/29_undo_history 6).
  const uint64_t previous_merge_id = std::exchange(*merge_id_.wlock(), merge_id);
  bool merged = false;
  if (merge_id != 0 && merge_id == previous_merge_id) {
    const size_t depth = undo_depth();
    if (depth > 0 && !has_save_point_at(depth)) {
      auto lp = undo_stack_.wlock();
      merged = !lp->empty() && lp->back()->try_merge(*cmd);
    }
  }
  if (!merged) {
    const size_t depth = undo_depth();
    drop_save_points_above(depth);
    undo_stack_.wlock()->push_back(std::move(cmd));
    redo_stack_.wlock()->clear();
  }
  history_changed();
  if (event_manager_)
    event_manager_->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
  return true;
}

bool editor_manager::begin_group(std::string label, std::optional<std::string> single_child_prefix) {
  auto grp = group_.wlock();
  if (*grp)
    return false;
  *grp = std::make_unique<group_command>(std::move(label), std::move(single_child_prefix));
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
  drop_save_points_above(undo_depth());
  undo_stack_.wlock()->push_back(std::move(grp));
  redo_stack_.wlock()->clear();
  *merge_id_.wlock() = 0;
  history_changed();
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
  history_changed();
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
    out.push_back((*it)->label());
  return out;
}

std::vector<std::string> editor_manager::redo_descriptions(size_t limit) const {
  std::vector<std::string> out;
  auto lp = redo_stack_.rlock();
  for (auto it = lp->rbegin(); it != lp->rend() && out.size() < limit; ++it)
    out.push_back((*it)->label());
  return out;
}

void editor_manager::set_active_scene(key_t scene) {
  const bool changed = std::exchange(*active_scene_.wlock(), scene) != scene;
  // The shell follows the active scene when its panels refresh.
  if (changed && event_manager_)
    event_manager_->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
  // The scene being edited is also the one simulated and shown by "*"
  // viewports (spec/35_async_loading section 4).
  if (scene_manager_ && scene.id != 0U && scene_manager_->find(scene))
    scene_manager_->set_active(scene);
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

bool editor_manager::undo_step(context& ctx) {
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
  *merge_id_.wlock() = 0;
  return true;
}

bool editor_manager::redo_step(context& ctx) {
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
  *merge_id_.wlock() = 0;
  return true;
}

bool editor_manager::history_crosses_sketch(size_t from, size_t to) const {
  auto undo = undo_stack_.rlock();
  auto redo = redo_stack_.rlock();
  const size_t depth = undo->size();
  if (to < from) {
    for (size_t i = to; i < from && i < depth; ++i)
      if ((*undo)[i]->is_sketch())
        return true;
  } else {
    // redo_stack_ keeps the next redo at the back.
    for (size_t k = 0; k < to - from && k < redo->size(); ++k)
      if ((*redo)[redo->size() - 1 - k]->is_sketch())
        return true;
  }
  return false;
}

bool editor_manager::undo(context& ctx) {
  if (!undo_step(ctx))
    return false;
  history_changed();
  if (event_manager_)
    event_manager_->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
  return true;
}

bool editor_manager::redo(context& ctx) {
  if (!redo_step(ctx))
    return false;
  history_changed();
  if (event_manager_)
    event_manager_->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
  return true;
}

// ── History view (spec/29_undo_history/DESIGN.md section 3) ─────────────────

void editor_manager::history_changed() {
  ++*history_serial_.wlock();
  if (event_manager_)
    event_manager_->send(kHistoryChannel, key_t{0U}, nullptr);
}

void editor_manager::drop_save_points_above(size_t max_position) {
  auto lp = save_points_.wlock();
  lp->erase(std::remove_if(lp->begin(), lp->end(), [&](const save_point& p) { return p.position > max_position; }),
            lp->end());
}

bool editor_manager::has_save_point_at(size_t position) const {
  auto lp = save_points_.rlock();
  return std::any_of(lp->begin(), lp->end(), [&](const save_point& p) { return p.position == position; });
}

uint64_t editor_manager::history_serial() const {
  return *history_serial_.rlock();
}

namespace {

history_entry make_entry(const editor_command& cmd) {
  history_entry e;
  e.label = cmd.label();
  e.kind = cmd.kind();
  e.child_count = cmd.child_count();
  if (e.child_count)
    e.children = cmd.child_labels(editor_manager::kMaxGroupChildren);
  return e;
}

} // namespace

history_snapshot editor_manager::history(size_t limit) const {
  history_snapshot out;
  out.serial = history_serial();
  out.in_group = in_group();
  out.save_points = *save_points_.rlock();
  auto undo = undo_stack_.rlock();
  auto redo = redo_stack_.rlock();
  out.position = undo->size();
  out.total = undo->size() + redo->size();
  // A window of at most `limit` entries around the position: favor the
  // entries just above and below it, which are the ones a user jumps to.
  size_t hi = std::min(out.total, out.position + std::max(limit / 2, limit > out.position ? limit - out.position : 0));
  size_t lo = hi > limit ? hi - limit : 0;
  out.first_index = lo;
  out.entries.reserve(hi - lo);
  for (size_t i = lo; i < hi; ++i) {
    const editor_command& cmd = i < undo->size() ? *(*undo)[i] : *(*redo)[redo->size() - 1 - (i - undo->size())];
    out.entries.push_back(make_entry(cmd));
  }
  return out;
}

bool editor_manager::jump_to(context& ctx, size_t target_position, uint64_t expected_serial) {
  if (expected_serial != history_serial() || in_group())
    return false;
  const size_t position = undo_depth();
  if (target_position == position || target_position > position + redo_depth())
    return false;
  while (undo_depth() > target_position)
    if (!undo_step(ctx))
      break;
  while (undo_depth() < target_position)
    if (!redo_step(ctx))
      break;
  history_changed();
  if (event_manager_)
    event_manager_->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
  return true;
}

std::string editor_manager::scene_path(key_t scene) const {
  auto lp = save_points_.rlock();
  const save_point* newest = nullptr;
  for (const auto& p : *lp)
    if (p.scene == scene && (!newest || p.time >= newest->time))
      newest = &p;
  return newest ? newest->path : std::string{};
}

void editor_manager::mark_saved(key_t scene, std::string path, bool opened) {
  const size_t position = undo_depth();
  const auto now = std::chrono::system_clock::now();
  {
    auto lp = save_points_.wlock();
    auto it = std::find_if(lp->begin(), lp->end(), [&](const save_point& p) {
      return p.position == position && p.path == path && p.scene == scene;
    });
    if (it != lp->end()) {
      it->time = now;
      it->opened = it->opened && opened;
    } else {
      lp->push_back(save_point{position, std::move(path), scene, now, opened});
    }
    std::stable_sort(lp->begin(), lp->end(), [](const save_point& a, const save_point& b) {
      return a.position != b.position ? a.position < b.position : a.time < b.time;
    });
  }
  // A save ends the current gesture: a later edit must not merge into the
  // saved state (spec/29_undo_history 6).
  *merge_id_.wlock() = 0;
  history_changed();
}

bool editor_manager::is_saved(key_t scene, const std::string& path) const {
  const size_t position = undo_depth();
  auto lp = save_points_.rlock();
  const save_point* newest = nullptr;
  for (const auto& p : *lp)
    if (p.path == path && p.scene == scene && (!newest || p.time >= newest->time))
      newest = &p;
  if (!newest)
    return false;
  // Steps since then that left the scene alone (a world edit) do not count.
  if (newest->position <= position) {
    auto undo = undo_stack_.rlock();
    return std::none_of(undo->begin() + static_cast<std::ptrdiff_t>(newest->position), undo->end(),
        [](const auto& cmd) { return cmd->edits_scene(); });
  }
  auto redo = redo_stack_.rlock(); // the next redo is last
  const size_t undone = newest->position - position;
  return undone <= redo->size() &&
      std::none_of(redo->end() - static_cast<std::ptrdiff_t>(undone), redo->end(),
          [](const auto& cmd) { return cmd->edits_scene(); });
}

size_t editor_manager::collapse_before(size_t index, uint64_t expected_serial) {
  if (expected_serial != history_serial() || in_group() || index == 0 || index > undo_depth())
    return 0;
  {
    auto lp = undo_stack_.wlock();
    lp->erase(lp->begin(), lp->begin() + static_cast<std::ptrdiff_t>(index));
  }
  {
    auto lp = save_points_.wlock();
    lp->erase(std::remove_if(lp->begin(), lp->end(), [&](const save_point& p) { return p.position < index; }),
              lp->end());
    for (auto& p : *lp)
      p.position -= index;
  }
  {
    // Play-mode stop truncates back to this mark: keep it pointing at the
    // same command.
    auto mark = play_undo_mark_.wlock();
    *mark = *mark > index ? *mark - index : 0;
  }
  *merge_id_.wlock() = 0;
  history_changed();
  return index;
}

bool editor_manager::can_undo() const {
  return !undo_stack_.rlock()->empty();
}

std::string editor_manager::undo_description() const {
  auto lp = undo_stack_.rlock();
  return lp->empty() ? std::string{} : lp->back()->label();
}

std::string editor_manager::redo_description() const {
  auto lp = redo_stack_.rlock();
  return lp->empty() ? std::string{} : lp->back()->label();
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

void editor_manager::request_panel(std::string name) {
  {
    auto lp = panel_request_.wlock();
    ++lp->first;
    lp->second = std::move(name);
  }
  if (event_manager_)
    event_manager_->send("on_editor_select_object"_key, key_t{0U}, nullptr);
}

std::pair<uint64_t, std::string> editor_manager::panel_request() const {
  return *panel_request_.rlock();
}

void editor_manager::request_open_scene(std::string path) {
  {
    auto lp = open_scene_request_.wlock();
    ++lp->first;
    lp->second = std::move(path);
  }
  notify_view_changed();
}

std::pair<uint64_t, std::string> editor_manager::open_scene_request() const {
  return *open_scene_request_.rlock();
}

void editor_manager::request_view(view_request request) {
  {
    auto lp = view_request_.wlock();
    ++lp->first;
    lp->second = std::move(request);
  }
  if (event_manager_)
    event_manager_->send("on_editor_select_object"_key, key_t{0U}, nullptr);
}

std::pair<uint64_t, view_request> editor_manager::scene_view_request() const {
  return *view_request_.rlock();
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

/// The render loop only draws a dirty session, and only a drawn frame
/// simulates: a change made without any input (an MCP client, an idle editor)
/// must ask for one itself.
void request_simulation_frame(context& ctx) {
  ctx.dirty.store(wish::kDirtySettleFrames, std::memory_order_release);
}

void set_simulation(context& ctx, context::simulation_state st) {
  ctx.simulation.store(static_cast<int32_t>(st), std::memory_order_release);
  ctx.simulation_clock_reset.store(true, std::memory_order_release);
  if (st == context::simulation_state::stopped && ctx.input_manager)
    ctx.input_manager->clear_players();
  request_simulation_frame(ctx);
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
  if (state == play_state::editing && ctx.animation_session)
    ctx.animation_session->stop(ctx); // snapshot the real values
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
    // Rehearse the player's package boundaries (spec/36_asset_packages
    // section 4.4): each scene holds its visible set as it is now (links
    // may have changed since it loaded), then reads outside them fail.
    if (ctx.package_manager && !ctx.package_manager->packaged() &&
        !ctx.package_manager->package_names().empty()) {
      std::vector<std::pair<key_t, std::vector<std::string>>> holders;
      scene_manager_->for_each_scene([&](key_t name, scene& sc) { holders.emplace_back(name, sc.packages()); });
      for (auto& [name, links] : holders) {
        const std::string path = scene_path(name);
        auto names = path.empty() ? std::vector<std::string>{} : ctx.package_manager->scene_packages(path);
        names.insert(names.end(), links.begin(), links.end());
        const std::string holder = scene_manager::holder_of(name);
        ctx.package_manager->replace(holder, {});
        ctx.package_manager->acquire_links(holder, names);
      }
      ctx.package_manager->set_play_filter(true);
    }
    // Every Play starts the simulation over from the edit-time scene.
    if (ctx.physics_manager)
      ctx.physics_manager->reset_worlds();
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
  request_simulation_frame(ctx); // already paused: the state did not change
  if (event_manager_)
    event_manager_->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
}

void editor_manager::stop(context& ctx) {
  log_info(kLogEditor, "stop play mode");
  if (current_play_state(ctx) == play_state::editing)
    return;
  set_simulation(ctx, context::simulation_state::stopped);
  ctx.pending_steps.store(0, std::memory_order_release);
  if (ctx.game_time)
    ctx.game_time->set_scale(1.0f); // a paused game never leaks into the next Play
  if (ctx.package_manager)
    ctx.package_manager->set_play_filter(false); // edit mode reads everything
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
  // The restored scene must not be driven by the play-time bodies.
  if (ctx.physics_manager)
    ctx.physics_manager->reset_worlds();
  // Edits made while playing applied to the discarded play-time scene:
  // drop them from the history (Unity discards play-mode changes too).
  {
    size_t mark = *play_undo_mark_.rlock();
    {
      auto lp = undo_stack_.wlock();
      if (lp->size() > mark)
        lp->resize(mark);
    }
    drop_save_points_above(mark);
  }
  redo_stack_.wlock()->clear();
  *merge_id_.wlock() = 0;
  history_changed();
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
  save_points_.wlock()->clear();
  *merge_id_.wlock() = 0;
  history_changed();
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
  note_selection_changed();
  *layer_selection_.wlock() = std::nullopt;
  *scene_selection_.wlock() = std::nullopt;
  *asset_selection_.wlock() = std::nullopt;
  *selection_.wlock() = std::vector<object_ref>{ref};
  if (event_manager_)
    publish_selection_changed(*event_manager_, {ref});
}

void editor_manager::toggle_selection(object_ref ref) {
  note_selection_changed();
  *layer_selection_.wlock() = std::nullopt;
  *scene_selection_.wlock() = std::nullopt;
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
  note_selection_changed();
  *layer_selection_.wlock() = std::nullopt;
  *scene_selection_.wlock() = std::nullopt;
  *asset_selection_.wlock() = std::nullopt;
  *selection_.wlock() = refs;
  if (event_manager_)
    publish_selection_changed(*event_manager_, refs);
}

void editor_manager::select_asset(std::string asset_class, std::string path) {
  note_selection_changed();
  *layer_selection_.wlock() = std::nullopt;
  *scene_selection_.wlock() = std::nullopt;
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
  note_selection_changed();
  *layer_selection_.wlock() = std::nullopt;
  *scene_selection_.wlock() = std::nullopt;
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
  note_selection_changed();
  *scene_selection_.wlock() = std::nullopt;
  *asset_selection_.wlock() = std::nullopt;
  selection_.wlock()->clear();
  *layer_selection_.wlock() = std::make_pair(scene_name, layer_key);
  set_active_layer(scene_name, layer_key);
  if (event_manager_)
    event_manager_->send("on_editor_select_object"_key, key_t{0U}, nullptr);
}

void editor_manager::select_scene(key_t scene_name) {
  note_selection_changed();
  *asset_selection_.wlock() = std::nullopt;
  *layer_selection_.wlock() = std::nullopt;
  selection_.wlock()->clear();
  *scene_selection_.wlock() = scene_name;
  if (event_manager_)
    event_manager_->send("on_editor_select_object"_key, key_t{0U}, nullptr);
}

std::optional<key_t> editor_manager::selected_scene() const {
  return *scene_selection_.rlock();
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

void editor_manager::set_block_brush(block_brush brush) {
  brush.height = std::clamp(brush.height, 1, 16);
  brush.block.turns &= 3;
  *block_brush_.wlock() = brush;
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

bool editor_manager::set_active_view(int32_t view) {
  const int32_t shown = std::clamp(view, 0, kMaxSceneViews - 1);
  return active_view_.exchange(shown, std::memory_order_relaxed) != shown;
}

void editor_manager::notify_view_changed() {
  if (event_manager_)
    event_manager_->send(kViewChannel, key_t{0U}, nullptr);
}

void editor_manager::set_debug_view(viewport_debug_view mode, int32_t view) {
  log_debug(kLogRendering, "viewport debug view -> " + std::to_string(static_cast<int>(mode)));
  view_at(view).mode.store(mode, std::memory_order_relaxed);
}

viewport_debug_view editor_manager::current_debug_view(int32_t view) const {
  return view_at(view).mode.load(std::memory_order_relaxed);
}

void editor_manager::set_show_grid(bool show) {
  *show_grid_.wlock() = show;
}

bool editor_manager::show_grid() const {
  return *show_grid_.rlock();
}

void editor_manager::set_game_debug_tools(bool on) {
  game_debug_tools_.store(on, std::memory_order_relaxed);
}

bool editor_manager::game_debug_tools() const {
  return game_debug_tools_.load(std::memory_order_relaxed);
}

void editor_manager::set_post_preview(bool on) {
  post_preview_.store(on, std::memory_order_relaxed);
}

bool editor_manager::post_preview() const {
  return post_preview_.load(std::memory_order_relaxed);
}

void editor_manager::set_cull_preview(bool on) {
  cull_preview_.store(on, std::memory_order_relaxed);
}

bool editor_manager::cull_preview() const {
  return cull_preview_.load(std::memory_order_relaxed);
}

void editor_manager::set_post_solo_slot(int32_t slot) {
  post_solo_slot_.store(slot, std::memory_order_relaxed);
}

int32_t editor_manager::post_solo_slot() const {
  return post_solo_slot_.load(std::memory_order_relaxed);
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

void editor_manager::set_show_physics_overlay(bool show) {
  *show_physics_overlay_.wlock() = show;
}

bool editor_manager::show_physics_overlay() const {
  return *show_physics_overlay_.rlock();
}

void editor_manager::note_selection_changed() {
  sketch_selection_.wlock()->ids.clear();
  selection_revision_.fetch_add(1);
}

void editor_manager::set_sketch_selection(key_t scene_name, key_t layer_key, std::vector<int32_t> ids) {
  if (!ids.empty()) {
    *layer_selection_.wlock() = std::nullopt;
  *scene_selection_.wlock() = std::nullopt;
    *asset_selection_.wlock() = std::nullopt;
    selection_.wlock()->clear();
  }
  *sketch_selection_.wlock() = sketch_selection_state{scene_name, layer_key, std::move(ids)};
  selection_revision_.fetch_add(1);
  if (event_manager_)
    event_manager_->send("on_editor_select_object"_key, key_t{0U}, nullptr);
}

sketch_selection_state editor_manager::sketch_selection() const {
  return *sketch_selection_.rlock();
}

uint64_t editor_manager::selection_revision() const {
  return selection_revision_.load();
}

void editor_manager::set_viewport_state(const viewport_state& state) {
  *viewport_state_.wlock() = state;
}

viewport_state editor_manager::current_viewport_state() const {
  return *viewport_state_.rlock();
}

void editor_manager::set_show_sketch(bool show) {
  *show_sketch_.wlock() = show;
}

bool editor_manager::show_sketch() const {
  return *show_sketch_.rlock();
}

void editor_manager::set_sketch_inactive_alpha(float alpha) {
  *sketch_inactive_alpha_.wlock() = std::clamp(alpha, 0.1f, 1.0f);
}

float editor_manager::sketch_inactive_alpha() const {
  return *sketch_inactive_alpha_.rlock();
}

sketch_tool& editor_manager::sketch() {
  return *sketch_tool_;
}

void editor_manager::set_sketch_mode(bool on) {
  *sketch_mode_.wlock() = on;
}

bool editor_manager::sketch_mode() const {
  return *sketch_mode_.rlock();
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

void editor_manager::run_on_click_release(std::function<void()> action) {
  if (pointer_down_)
    pending_click_ = std::move(action);
  else
    action();
}

bool editor_manager::update_pointer(bool down, bool dragging) {
  pointer_down_ = down;
  if (dragging)
    pending_click_ = nullptr;
  if (down || !pending_click_)
    return false;
  std::exchange(pending_click_, nullptr)();
  return true;
}

} // namespace bdg::genie
