// MIT License © 2026 Binary Dice Games
/// @file history_window.cpp
/// @brief Implementation of the editor's History panel
///        (spec/29_undo_history/DESIGN.md section 4).

#include "src/imgui/ui_scale.hpp"
#include "src/editor/history_window.hpp"
#include "src/events/event_manager.hpp"

#include "src/editor/command_text.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/editor_ui_util.hpp"
#include "src/server/genie_context.hpp"
#include "src/rmi/shared/ids.hpp"

#include <ui/ui_importer.hpp>

#include <chrono>
#include <cstdio>
#include <ctime>

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

// Unpositioned, so it docks: EditorShell's DockLayout places it.
constexpr const char* kHistoryWindowLayout = R"json({
  "type": "Window", "title": "History", "width": 320, "height": 420,
  "children": {
    "vbox": { "type": "VerticalLayout", "children": {
      "toolbar": { "type": "HorizontalLayout", "spacing": 4.0, "order": 0, "children": {
        "undo": { "type": "Button", "label": "", "tooltip": "Undo (Ctrl+Z)", "order": 0 },
        "redo": { "type": "Button", "label": "", "tooltip": "Redo (Ctrl+Y)", "order": 1 },
        "collapse": { "type": "Button", "label": "",
                      "tooltip": "Collapse: discard every step older than the current one", "order": 2 },
        "clear": { "type": "Button", "label": "", "tooltip": "Clear the whole history", "order": 3 },
        "status": { "type": "Label", "text": "", "order": 4 },
        "spring": { "type": "Spring", "order": 5 }
      } },
      "confirm": { "type": "HorizontalLayout", "spacing": 4.0, "order": 1, "visible": false, "children": {
        "text": { "type": "Label", "text": "", "order": 0 },
        "ok": { "type": "Button", "label": "Discard", "order": 1 },
        "cancel": { "type": "Button", "label": "Cancel", "order": 2 }
      } },
      "table": { "type": "Table", "id": "##history_table", "columns": 3,
        "flags": "BordersInnerV|ScrollY", "headers": false,
        "height": -1, "outer_height": -1, "order": 2, "children": {
        "c0": { "type": "TableColumn", "label": "", "flags": "WidthFixed", "init_width": 20 },
        "c1": { "type": "TableColumn", "label": "Action", "flags": "WidthStretch" },
        "c2": { "type": "TableColumn", "label": "Time", "flags": "WidthFixed", "init_width": 44 }
      } }
    } }
  }
})json";

std::string kind_icon(history_kind kind, const std::string& label) {
  switch (kind) {
  case history_kind::create:
    return wish_icon("add");
  case history_kind::remove:
    return wish_icon("delete");
  case history_kind::component:
    return genie_icon("component");
  case history_kind::move:
    return genie_icon("move");
  case history_kind::rotate:
    return genie_icon("rotate");
  case history_kind::scale:
    return genie_icon("scale");
  case history_kind::hierarchy:
    return wish_icon("tree");
  case history_kind::property:
    return wish_icon("edit");
  case history_kind::prefab:
    return genie_icon("prefab");
  case history_kind::group:
    // MCP batches are labelled "AI: ..." (spec/22_mcp_server).
    return label.rfind("AI:", 0) == 0 ? wish_icon("terminal") : wish_icon("package");
  case history_kind::sketch:
    return wish_icon("edit");
  case history_kind::other:
    break;
  }
  return wish_icon("settings");
}

std::string short_time(std::chrono::system_clock::time_point t) {
  const std::time_t secs = std::chrono::system_clock::to_time_t(t);
  std::tm tm_local{};
#if defined(_WIN32)
  localtime_s(&tm_local, &secs);
#else
  localtime_r(&secs, &tm_local);
#endif
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%02d:%02d", tm_local.tm_hour, tm_local.tm_min);
  return buf;
}

std::string long_time(std::chrono::system_clock::time_point t) {
  const std::time_t secs = std::chrono::system_clock::to_time_t(t);
  std::tm tm_local{};
#if defined(_WIN32)
  localtime_s(&tm_local, &secs);
#else
  localtime_r(&secs, &tm_local);
#endif
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d", tm_local.tm_year + 1900, tm_local.tm_mon + 1,
                tm_local.tm_mday, tm_local.tm_hour, tm_local.tm_min, tm_local.tm_sec);
  return buf;
}

/// @brief The newest save point overall: the file the user last saved or
///        opened, whose saved/unsaved state the status text reports.
const save_point* newest_point(const std::vector<save_point>& points) {
  const save_point* newest = nullptr;
  for (const auto& p : points)
    if (!newest || p.time >= newest->time)
      newest = &p;
  return newest;
}

} // namespace

// ── history_window ───────────────────────────────────────────────────────────

history_window::history_window(dynamic&& base) : form(std::move(base)) {}

history_window::~history_window() {
  if (!sync_ctx_)
    return;
  auto do_unsubscribe = [&](const context& gs) {
    if (gs.event_manager)
      gs.event_manager->unsubscribe(history_sub_);
  };
  // Not always "outside dispatch": see hierarchy_window::~hierarchy_window().
  if (wish::detail::current_context) {
    do_unsubscribe(static_cast<const context&>(*wish::detail::current_context));
  } else {
    auto sess = wish::context_rlock{*sync_ctx_};
    do_unsubscribe(static_cast<const context&>(*sess));
  }
}

void history_window::on_init() {
  internal_root_key_ = next_available_key("__form_history_window_");
  auto tree = wish::import_json(kHistoryWindowLayout);

  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    scale_ui_sizes(*elem);
  }
  window_id_ = (*tree[""])["__wish_id"_key].as<key_t>();
  auto bind = [&](const char* path, key_t& id, wish::ui_element_ptr& ptr, const char* icon) {
    tree.with(path, [&](const auto& e) {
      id = e->template as<key_t>("__wish_id"_key);
      ptr = e;
      if (icon)
        (*e)["icon"_key] = wish_icon(icon);
    });
  };
  bind("vbox.toolbar.undo", undo_id_, undo_ptr_, "undo");
  bind("vbox.toolbar.redo", redo_id_, redo_ptr_, "redo");
  bind("vbox.toolbar.collapse", collapse_id_, collapse_ptr_, "merge");
  bind("vbox.toolbar.clear", clear_id_, clear_ptr_, "delete");
  wish::ui_element_ptr unused;
  key_t unused_id;
  bind("vbox.confirm.ok", confirm_ok_id_, unused, nullptr);
  bind("vbox.confirm.cancel", confirm_cancel_id_, unused, nullptr);
  bind("vbox.confirm", unused_id, confirm_ptr_, nullptr);
  bind("vbox.confirm.text", unused_id, confirm_text_ptr_, nullptr);
  bind("vbox.toolbar.status", unused_id, status_ptr_, nullptr);
  bind("vbox.table", table_id_, table_ptr_, nullptr);

  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  auto& gs = static_cast<context&>(sess());
  if (gs.event_manager) {
    auto on_history = [this](const event&) {
      auto sess_lock = wish::context_wlock{*sync_ctx_};
      dispatch_scope scope{*sess_lock};
      refresh(static_cast<context&>(*sess_lock), false);
    };
    history_sub_ = gs.event_manager->subscribe(editor_manager::kHistoryChannel, on_history);
  }
  refresh(gs, true);
}

// ── History -> rows ──────────────────────────────────────────────────────────

void history_window::clear_rows(context& gs) {
  auto& c = ctx();
  for (key_t old_id : row_ids_)
    c.objects.erase(old_id.id);
  row_ids_.clear();
  for (const auto& old_path : row_paths_)
    gs.ui_objects.erase(old_path);
  row_paths_.clear();
  rows_.clear();
  collapse_items_.clear();
}

void history_window::refresh(context& gs, bool force) {
  if (!gs.editor_manager)
    return;
  editor_manager& em = *gs.editor_manager;
  if (!force && built_ && em.history_serial() == shown_serial_)
    return;
  const history_snapshot h = em.history(kMaxRows);
  shown_serial_ = h.serial;
  built_ = true;
  // A confirmation was asked against the old rows: drop it.
  hide_confirm();

  clear_rows(gs);
  auto* children_p = table_ptr_->findField<dynamic_ptr>("children"_key);
  if (!children_p || !*children_p)
    return;
  dynamic_ptr children = *children_p;
  children->clear(); // numeric (row) children only; columns stay.

  auto& c = ctx();
  auto stamp = [&](const char* klass, const std::string& path) {
    wish::ui_element_ptr elem = wish::ui_element_ptr::create("wish"_key, key_t{hash(klass)});
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    scale_ui_sizes(*elem);
    elem["__path__"_key] = path;
    row_ids_.push_back(id);
    gs.ui_objects[path] = elem;
    row_paths_.push_back(path);
    return elem;
  };

  const std::string base = internal_root_key_ + ".vbox.table";
  size_t row_index = 0;
  // One row: icon, text, time; @p text_color empty for the default.
  auto add_row = [&](const std::string& icon, const std::string& text, const std::string& time,
                     const std::string& text_color, const std::string& tooltip, const std::string& background,
                     bool selected, row_action action) {
    const std::string row_path = base + ".r" + std::to_string(row_index);
    auto row = stamp("TableRow", row_path);
    // The current row is marked by its own band, not TableRow.selected:
    // ImGui's selection highlight is opaque and would hide the band.
    // "current" is a plain marker field for tests and automation.
    (*row)["current"_key] = selected;
    if (!background.empty())
      (*row)["background_color"_key] = background;
    else if (selected)
      (*row)["background_color"_key] = std::string{kCurrentRowColor};
    if (!tooltip.empty())
      (*row)["tooltip"_key] = tooltip;
    auto cells = dynamic_ptr{key_t{0U}, {}};
    auto image = stamp("Image", row_path + ".icon");
    (*image)["src"_key] = icon;
    (*image)["width"_key] = int32_t{16};
    (*image)["height"_key] = int32_t{16};
    scale_ui_sizes(*image);
    if (!text_color.empty())
      (*image)["tint"_key] = text_color;
    (*image)["order"_key] = int32_t{0};
    (*cells)[size_t{0}] = dynamic_ptr{image};
    auto label = stamp("Label", row_path + ".text");
    (*label)["text"_key] = ellipsize(text, kMaxLabel);
    if (!text_color.empty())
      (*label)["text_color"_key] = text_color;
    (*label)["order"_key] = int32_t{1};
    (*cells)[size_t{1}] = dynamic_ptr{label};
    auto time_label = stamp("Label", row_path + ".time");
    (*time_label)["text"_key] = time;
    (*time_label)["text_color"_key] = std::string{text_color.empty() ? kRedoTextColor : text_color};
    (*time_label)["order"_key] = int32_t{2};
    (*cells)[size_t{2}] = dynamic_ptr{time_label};
    if (action.collapse_index) {
      auto menu = stamp("ContextMenu", row_path + ".menu");
      auto item = stamp("MenuItem", row_path + ".menu.collapse");
      (*item)["label"_key] = std::string{"Collapse Older History"};
      (*item)["icon"_key] = wish_icon("merge");
      auto items = dynamic_ptr{key_t{0U}, {}};
      (*items)[size_t{0}] = dynamic_ptr{item};
      (*menu)["children"_key] = items;
      menu->refresh_children_order();
      (*menu)["order"_key] = int32_t{3};
      (*cells)[size_t{3}] = dynamic_ptr{menu};
      collapse_items_[element_id(item).id] = row_index;
    }
    (*row)["children"_key] = cells;
    row->refresh_children_order();
    (*children)[row_index] = dynamic_ptr{row};
    rows_.push_back(action);
    ++row_index;
  };

  // Save rows of one position, newest first (the list is newest first).
  auto add_save_rows = [&](size_t position, bool skip_opened) {
    for (auto it = h.save_points.rbegin(); it != h.save_points.rend(); ++it) {
      const save_point& p = *it;
      if (p.position != position || (skip_opened && p.opened))
        continue;
      const bool redo = p.position > h.position;
      row_action action;
      action.what = row_action::kind::save;
      action.target_position = p.position;
      if (p.position >= 1 && p.position <= h.position)
        action.collapse_index = p.position;
      const std::string verb = p.opened ? "Opened " : "Saved ";
      add_row(wish_icon(p.opened ? "folder_open" : "save"), verb + quoted(file_name_of(p.path)), short_time(p.time),
              redo ? kRedoTextColor : kSaveTextColor,
              verb + p.path + "\n" + long_time(p.time) + "\nClick to go back to this saved state.",
              redo ? kSaveRowTintRedo : kSaveRowTint, false, action);
    }
  };

  const size_t lo = h.first_index;
  const size_t hi = h.first_index + h.entries.size();
  for (size_t i = hi; i-- > lo;) {
    add_save_rows(i + 1, false);
    const history_entry& e = h.entries[i - lo];
    const bool redo = i >= h.position;
    std::string tooltip = e.label;
    if (e.child_count) {
      for (const auto& child : e.children)
        tooltip += "\n  " + child;
      if (e.child_count > e.children.size())
        tooltip += "\n  ... and " + std::to_string(e.child_count - e.children.size()) + " more";
    }
    if (redo)
      tooltip += "\nClick to redo up to here.";
    row_action action;
    action.target_position = i + 1;
    if (i >= 1 && i < h.position)
      action.collapse_index = i;
    add_row(kind_icon(e.kind, e.label), e.label, std::string{}, redo ? kRedoTextColor : std::string{}, tooltip,
            std::string{}, i + 1 == h.position, action);
  }
  if (lo > 0) {
    row_action action;
    action.what = row_action::kind::older;
    add_row(wish_icon("more"), "... " + std::to_string(lo) + " older steps", std::string{}, kRedoTextColor,
            "Older steps are not listed; Ctrl+Z still reaches them.", std::string{}, false, action);
  } else {
    // The bottom row: the file the history starts from, or "Initial state".
    const save_point* opened = nullptr;
    for (const auto& p : h.save_points)
      if (p.position == 0 && p.opened)
        opened = &p;
    add_save_rows(0, true);
    row_action action;
    action.what = row_action::kind::initial;
    action.target_position = 0;
    if (opened)
      add_row(wish_icon("folder_open"), "Opened " + quoted(file_name_of(opened->path)), short_time(opened->time),
              h.position == 0 ? std::string{} : kSaveTextColor,
              "Opened " + opened->path + "\n" + long_time(opened->time) + "\nClick to undo everything.",
              kSaveRowTint, h.position == 0, action);
    else
      add_row(wish_icon("history"), "Initial state", std::string{}, std::string{}, "Click to undo everything.",
              std::string{}, h.position == 0, action);
  }
  table_ptr_->refresh_children_order();

  // Toolbar.
  (*undo_ptr_)["enabled"_key] = !h.in_group && h.position > 0;
  (*redo_ptr_)["enabled"_key] = !h.in_group && h.position < h.total;
  (*collapse_ptr_)["enabled"_key] = !h.in_group && h.position >= 2;
  (*clear_ptr_)["enabled"_key] = !h.in_group && (h.total > 0 || !h.save_points.empty());
  std::string status;
  if (h.in_group) {
    status = "Applying...";
  } else {
    status = std::to_string(h.total) + (h.total == 1 ? " step" : " steps");
    if (const save_point* p = newest_point(h.save_points))
      status += p->position == h.position ? "  -  saved" : "  -  unsaved";
  }
  (*status_ptr_)["text"_key] = status;
}

// ── Confirmation ─────────────────────────────────────────────────────────────

void history_window::ask_confirm(context& gs, pending_confirm what, const std::string& text) {
  (void)gs;
  confirm_ = what;
  (*confirm_text_ptr_)["text"_key] = text;
  (*confirm_ptr_)["visible"_key] = true;
}

void history_window::hide_confirm() {
  confirm_.reset();
  if (confirm_ptr_)
    (*confirm_ptr_)["visible"_key] = false;
}

// ── Event routing ────────────────────────────────────────────────────────────

void history_window::on_row_clicked(context& gs, int32_t index) {
  if (index < 0 || static_cast<size_t>(index) >= rows_.size() || !gs.editor_manager)
    return;
  const row_action& action = rows_[static_cast<size_t>(index)];
  if (action.what == row_action::kind::older)
    return;
  // A stale click (the history changed since these rows were built) is
  // refused by jump_to(); the rebuild below shows the fresh rows.
  if (!gs.editor_manager->jump_to(gs, action.target_position, shown_serial_))
    refresh(gs, true);
}

void history_window::on_event(key_t widget_id, key_t event_name, const dynamic& payload) {
  auto sess = wish::context_wlock{*sync_ctx_};
  dispatch_scope scope{*sess};
  auto& gs = static_cast<context&>(*sess);

  if (widget_id == window_id_ && event_name == "closed"_key) {
    remove_internal_objects();
    return;
  }
  if (!gs.editor_manager)
    return;
  editor_manager& em = *gs.editor_manager;

  if (widget_id == table_id_ && (event_name == "row_selected"_key || event_name == "row_activated"_key)) {
    on_row_clicked(gs, payload.get_as<int32_t>("index"_key, -1));
  } else if (widget_id == undo_id_ && event_name == "clicked"_key) {
    em.undo(gs);
  } else if (widget_id == redo_id_ && event_name == "clicked"_key) {
    em.redo(gs);
  } else if (widget_id == collapse_id_ && event_name == "clicked"_key) {
    const size_t position = em.undo_depth();
    if (position >= 2)
      ask_confirm(gs, pending_confirm{false, position - 1},
                  "Discard the " + std::to_string(position - 1) + " older steps? This cannot be undone.");
  } else if (widget_id == clear_id_ && event_name == "clicked"_key) {
    ask_confirm(gs, pending_confirm{true, 0}, "Clear the whole history? This cannot be undone.");
  } else if (event_name == "clicked"_key && collapse_items_.count(widget_id.id)) {
    const size_t row = collapse_items_[widget_id.id];
    if (row < rows_.size() && rows_[row].collapse_index) {
      const size_t index = *rows_[row].collapse_index;
      ask_confirm(gs, pending_confirm{false, index},
                  "Discard the " + std::to_string(index) + (index == 1 ? " older step" : " older steps") +
                      "? This cannot be undone.");
    }
  } else if (widget_id == confirm_ok_id_ && event_name == "clicked"_key) {
    auto what = confirm_;
    hide_confirm();
    if (what) {
      if (what->clear)
        em.clear_history();
      else if (!em.collapse_before(what->collapse_index, shown_serial_))
        refresh(gs, true);
    }
  } else if (widget_id == confirm_cancel_id_ && event_name == "clicked"_key) {
    hide_confirm();
  }
}

// ── registration ─────────────────────────────────────────────────────────────

void register_history_window() {
  auto proto = dynamic_ptr{"HistoryWindow"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("HistoryWindow"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "The undo/redo history: click a step or a saved file to go back to it; collapse older steps. See "
      "spec/29_undo_history/DESIGN.md."));
  dynamic::addClass("genie"_key, std::move(proto), key_t{0U},
                    dynamic::make_factory<history_window>("genie"_key, "HistoryWindow"_key));
}

} // namespace bdg::genie
