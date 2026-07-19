// MIT License © 2026 Binary Dice Games
/// @file editor_manager.cpp
/// @brief Implementation of editor_manager.
#include "src/editor/editor_manager.hpp"

#include "src/editor/editor_command.hpp"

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
}

editor_manager::~editor_manager() = default;

void editor_manager::execute(context& ctx, std::unique_ptr<editor_command> cmd) {
  cmd->redo(ctx);
  undo_stack_.wlock()->push_back(std::move(cmd));
  redo_stack_.wlock()->clear();
  if (event_manager_)
    event_manager_->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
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
  undo_stack_.wlock()->push_back(std::move(cmd));
  if (event_manager_)
    event_manager_->send("on_editor_scene_changed"_key, key_t{0U}, nullptr);
  return true;
}

bool editor_manager::can_undo() const {
  return !undo_stack_.rlock()->empty();
}

bool editor_manager::can_redo() const {
  return !redo_stack_.rlock()->empty();
}

void editor_manager::select(object_ref ref) {
  *selection_.wlock() = ref;
  if (event_manager_) {
    auto payload = dynamic_ptr{key_t{0U}, {}};
    payload["scene_name"_key] = ref.scene_name;
    payload["object_id"_key] = ref.object_id;
    event_manager_->send("on_editor_select_object"_key, key_t{0U}, payload);
  }
}

void editor_manager::clear_selection() {
  selection_.wlock()->reset();
  if (event_manager_)
    event_manager_->send("on_editor_select_object"_key, key_t{0U}, nullptr);
}

std::optional<object_ref> editor_manager::current_selection() const {
  return *selection_.rlock();
}

void editor_manager::set_tool(transform_tool tool) {
  *tool_.wlock() = tool;
}

transform_tool editor_manager::current_tool() const {
  return *tool_.rlock();
}

void register_editor_manager() {
  auto proto = dynamic_ptr{"__GenieEditorManager"_key, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Editor Manager"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-session undo/redo command queue and transient selection state for "
                        "the editor. Not exposed over RMI -- see editor_manager's class comment."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
