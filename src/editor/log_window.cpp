// MIT License © 2026 Binary Dice Games
/// @file log_window.cpp
/// @brief Implementation of the editor's Log panel.

#include "src/imgui/ui_scale.hpp"
#include "src/editor/log_window.hpp"
#include "src/events/event_manager.hpp"

#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_ui_util.hpp"
#include "src/server/genie_context.hpp"
#include "src/rmi/shared/ids.hpp"

#include <ui/ui_importer.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

template <typename Element>
key_t wish_id_of(const Element& element) {
  return element->template as<key_t>("__wish_id"_key);
}

// Unpositioned, so it docks: EditorShell's DockLayout places it.
constexpr const char* kLogWindowLayout = R"({
  "type": "Window", "title": "Log", "width": 640, "height": 220,
  "children": {
    "vbox": { "type": "VerticalLayout", "children": {
      "toolbar": { "type": "HorizontalLayout", "spacing": 4.0, "order": 0, "children": {
        "btn_clear": { "type": "Button", "label": "", "tooltip": "Clear", "order": 0 },
        "btn_save": { "type": "Button", "label": "", "tooltip": "Save to a file in the project's logs folder",
                      "order": 0 },
        "level": { "type": "Combo", "label": "##level", "items": "Debug\nInfo\nWarning\nError",
                   "value": 1, "width": 90, "tooltip": "Minimum level", "order": 1 },
        "component": { "type": "Combo", "label": "##component", "items": "All",
                       "value": 0, "width": 120, "tooltip": "Component", "order": 2 },
        "search": { "type": "InputText", "label": "##search", "hint": "Search",
                    "width": 200, "order": 3 },
        "spring": { "type": "Spring", "order": 4 },
        "follow": { "type": "Checkbox", "label": "Follow", "value": true,
                    "tooltip": "Scroll to the newest entry", "order": 5 }
      } },
      "table": { "type": "Table", "id": "##log_table", "columns": 4,
        "flags": "Resizable|RowBg|BordersInnerV|ScrollX|ScrollY", "headers": true,
        "height": -1, "outer_height": -1, "auto_scroll": true, "order": 1, "children": {
        "c0": { "type": "TableColumn", "label": "Time", "flags": "WidthFixed", "init_width": 110 },
        "c1": { "type": "TableColumn", "label": "Level", "flags": "WidthFixed", "init_width": 64 },
        "c2": { "type": "TableColumn", "label": "Component", "flags": "WidthFixed", "init_width": 90 },
        "c3": { "type": "TableColumn", "label": "Message", "flags": "WidthStretch" }
      } }
    } }
  }
})";

const char* level_color(log_level level) {
  switch (level) {
  case log_level::debug:
    return "#8A909A";
  case log_level::info:
    return "#C8CCD4";
  case log_level::warning:
    return "#E5C07B";
  case log_level::error:
    return "#E06C75";
  }
  return "#C8CCD4";
}

std::string format_time(std::int64_t time_ms) {
  const std::time_t secs = static_cast<std::time_t>(time_ms / 1000);
  std::tm tm_local{};
#if defined(_WIN32)
  localtime_s(&tm_local, &secs);
#else
  localtime_r(&secs, &tm_local);
#endif
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d.%03d", tm_local.tm_hour,
                tm_local.tm_min, tm_local.tm_sec,
                static_cast<int>(time_ms % 1000));
  return buf;
}

} // namespace

std::filesystem::path save_log_file(const std::filesystem::path& dir, std::string& error) {
  const auto entries = log_snapshot(log_filter{}, kLogCapacity);
  const std::time_t now = std::time(nullptr);
  std::tm local{};
#if defined(_WIN32)
  localtime_s(&local, &now);
#else
  localtime_r(&now, &local);
#endif
  char name[64];
  std::strftime(name, sizeof(name), "genie-%Y%m%d-%H%M%S.log", &local);

  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  const std::filesystem::path file = dir / name;
  std::ofstream out{file, std::ios::binary};
  for (const log_entry& e : entries)
    out << format_time(e.time_ms) << " [" << log_level_name(e.level) << "] " << e.component << ": " << e.message
        << '\n';
  out.close();
  if (!out) {
    error = "cannot write " + file.string();
    return {};
  }
  return file;
}

// ── log_window ───────────────────────────────────────────────────────────────

log_window::log_window(dynamic&& base) : form(std::move(base)) {}

log_window::~log_window() {
  if (!sync_ctx_)
    return;
  auto do_unsubscribe = [&](const context& gs) {
    if (gs.event_manager)
      gs.event_manager->unsubscribe(log_sub_);
  };
  // Not always "outside dispatch": see hierarchy_window::~hierarchy_window().
  if (wish::detail::current_context) {
    do_unsubscribe(
        static_cast<const context&>(*wish::detail::current_context));
  } else {
    auto sess = wish::context_rlock{*sync_ctx_};
    do_unsubscribe(static_cast<const context&>(*sess));
  }
}

void log_window::on_init() {
  internal_root_key_ = next_available_key("__form_log_window_");
  auto tree = wish::import_json(kLogWindowLayout);

  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    scale_ui_sizes(*elem);
  }
  window_id_ = (*tree[""])["__wish_id"_key].as<key_t>();
  window_ptr_ = tree[""];

  tree.with("vbox.toolbar.btn_clear", [&](const auto& e) {
    btn_clear_id_ = wish_id_of(e);
    (*e)["icon"_key] = wish_icon("delete");
  });
  tree.with("vbox.toolbar.btn_save", [&](const auto& e) {
    btn_save_id_ = wish_id_of(e);
    (*e)["icon"_key] = wish_icon("save");
  });
  tree.with("vbox.toolbar.level", [&](const auto& e) {
    level_id_ = wish_id_of(e);
  });
  tree.with("vbox.toolbar.component", [&](const auto& e) {
    component_id_ = wish_id_of(e);
    component_ptr_ = e;
  });
  tree.with("vbox.toolbar.search", [&](const auto& e) {
    search_id_ = wish_id_of(e);
  });
  tree.with("vbox.toolbar.follow", [&](const auto& e) {
    follow_id_ = wish_id_of(e);
  });
  tree.with("vbox.table", [&](const auto& e) { table_ptr_ = e; });

  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  filter_.min_level = log_level::info;

  auto& gs = static_cast<context&>(sess());
  if (gs.event_manager) {
    auto on_log = [this](context& gs, const event&) { refresh(gs, false); };
    log_sub_ = subscribe_locked(gs, sync_ctx_, kLogEventChannel, on_log);
  }
  refresh(gs, true);
}

// ── Log -> rows ──────────────────────────────────────────────────────────────

void log_window::rebuild_component_items() {
  auto components = log_components();
  if (components == component_items_)
    return;
  component_items_ = std::move(components);
  std::string items = "All";
  int32_t selected = 0;
  for (size_t i = 0; i < component_items_.size(); ++i) {
    items += "\n" + component_items_[i];
    if (component_items_[i] == filter_.component)
      selected = static_cast<int32_t>(i) + 1;
  }
  (*component_ptr_)["items"_key] = items;
  (*component_ptr_)["value"_key] = selected;
}

void log_window::append_row(context& gs, const dynamic_ptr& children, const log_entry& e) {
  auto& c = ctx();
  log_row shown{e.seq, {}, {}};
  auto stamp = [&](key_t klass, const std::string& path) {
    // ui_element_ptr::create() so the node has its registered C++ type.
    wish::ui_element_ptr elem = wish::ui_element_ptr::create("wish"_key, klass);
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    scale_ui_sizes(*elem);
    shown.ids.push_back(id);
    gs.ui_objects[path] = elem;
    shown.paths.push_back(path);
    return elem;
  };
  const std::string row_path = internal_root_key_ + ".vbox.table.r" + std::to_string(e.seq);
  auto row = stamp("TableRow"_key, row_path);
  auto cells = dynamic_ptr{key_t{0U}, {}};
  const std::string texts[4] = {format_time(e.time_ms), log_level_name(e.level), e.component, e.message};
  for (size_t col = 0; col < 4; ++col) {
    auto cell = stamp("Label"_key, row_path + ".c" + std::to_string(col));
    (*cell)["text"_key] = texts[col];
    (*cell)["text_color"_key] = std::string{level_color(e.level)};
    (*cell)["order"_key] = static_cast<int32_t>(col);
    (*cells)[col] = dynamic_ptr{cell};
  }
  (*row)["children"_key] = cells;
  row->refresh_children_order();
  (*children)[static_cast<size_t>(e.seq)] = dynamic_ptr{row};
  rows_.push_back(std::move(shown));
}

void log_window::remove_front_row(context& gs, const dynamic_ptr& children) {
  auto& c = ctx();
  const log_row& row = rows_.front();
  for (key_t id : row.ids)
    c.objects.erase(id.id);
  for (const auto& path : row.paths)
    gs.ui_objects.erase(path);
  children->erase(static_cast<size_t>(row.seq));
  rows_.pop_front();
}

void log_window::refresh(context& gs, bool force) {
  const std::uint64_t seq = log_sequence();
  if (!force && !dirty_filter_ && seq == shown_seq_)
    return;
  if (!window_ptr_->get_as<bool>("visible"_key, true))
    return; // catches up when shown: shown_seq_ and dirty_filter_ still say so
  auto* children_p = table_ptr_->findField<dynamic_ptr>("children"_key);
  if (!children_p || !*children_p)
    return;
  const dynamic_ptr children = *children_p;
  const bool rebuild = dirty_filter_;
  shown_seq_ = seq;
  dirty_filter_ = false;
  rebuild_component_items();

  // The rows still wanted are a run at the start of the entries: older ones
  // were dropped or cleared, newer ones follow.
  const auto entries = log_snapshot(filter_, kMaxRows);
  while (!rows_.empty() && (rebuild || entries.empty() || rows_.front().seq < entries.front().seq))
    remove_front_row(gs, children);
  for (size_t i = rows_.size(); i < entries.size(); ++i)
    append_row(gs, children, entries[i]);
  table_ptr_->refresh_children_order();
}

// ── Event routing ────────────────────────────────────────────────────────────

void log_window::on_event(key_t widget_id, key_t event_name,
                          const dynamic& payload) {
  auto sess = wish::context_wlock{*sync_ctx_};
  dispatch_scope scope{*sess};
  auto& gs = static_cast<context&>(*sess);

  if (widget_id == window_id_ && event_name == "closed"_key) {
    remove_internal_objects();
    return;
  }
  if (widget_id == btn_save_id_ && event_name == "clicked"_key) {
    const std::filesystem::path base =
        gs.project_dir.empty() ? std::filesystem::temp_directory_path() / "genie" : gs.project_dir;
    std::string error;
    const auto file = save_log_file(base / "logs", error);
    if (file.empty())
      log_error(kLogEditor, "cannot save the log: " + error);
    else
      log_info(kLogEditor, "log saved to " + file.string());
    refresh(gs, true);
  } else if (widget_id == btn_clear_id_ && event_name == "clicked"_key) {
    log_clear();
    refresh(gs, true);
  } else if (widget_id == level_id_ && event_name == "changed"_key) {
    int32_t index = payload.get_as<int32_t>("value"_key, 1);
    filter_.min_level = static_cast<log_level>(std::clamp(index, 0, 3));
    dirty_filter_ = true;
    refresh(gs, false);
  } else if (widget_id == component_id_ && event_name == "changed"_key) {
    int32_t index = payload.get_as<int32_t>("value"_key, 0);
    filter_.component =
        (index > 0 && static_cast<size_t>(index) <= component_items_.size())
            ? component_items_[static_cast<size_t>(index) - 1]
            : std::string{};
    dirty_filter_ = true;
    refresh(gs, false);
  } else if (widget_id == search_id_ && event_name == "changed"_key) {
    filter_.text = payload.get_as<std::string>("value"_key, std::string{});
    dirty_filter_ = true;
    refresh(gs, false);
  } else if (widget_id == follow_id_ && event_name == "changed"_key) {
    (*table_ptr_)["auto_scroll"_key] = payload.get_as<bool>("value"_key, true);
  }
}

// ── registration ─────────────────────────────────────────────────────────────

void register_log_window() {
  auto proto = dynamic_ptr{"LogWindow"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("LogWindow"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Scrolling engine log with level, component and text filters. See "
      "spec/09_editor/DESIGN.md."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      key_t{0U},
      dynamic::make_factory<log_window>("genie"_key, "LogWindow"_key));
}

} // namespace bdg::genie
