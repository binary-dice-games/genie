// MIT License © 2026 Binary Dice Games
/**
 * @file build_window.cpp
 * @brief Implements genie::build_window.
 */
#include "src/imgui/ui_scale.hpp"
#include "src/editor/build_window.hpp"
#include "src/packaging/vfs.hpp"

#include "src/editor/editor_manager.hpp"
#include "src/editor/editor_ui_util.hpp"
#include "src/events/event_manager.hpp"
#include "src/logging/genie_log.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/package_manager.hpp"

#include "src/rmi/shared/ids.hpp"

#include <ui/ui_importer.hpp>

#include <algorithm>
#include <map>
#include <sstream>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr const char* kBuildLayout = R"json({
  "type": "Window", "title": "Build", "modal": true, "width": 720, "height": 420,
  "flags": "NoResize|NoCollapse",
  "children": { "vbox": { "type": "VerticalLayout", "spacing": 6, "children": {
    "stage": { "type": "Label", "text": "Starting the build..." },
    "bar":   { "type": "ProgressBar", "value": 0.0, "label": "", "width": -1 },
    "result": { "type": "Label", "text": "", "wrap": true, "visible": false },
    "table": {
      "type": "Table", "id": "##build_log", "columns": 1,
      "flags": "RowBg|Borders|ScrollX|ScrollY", "headers": false,
      "height": -1, "outer_height": -1, "auto_scroll": true,
      "children": {
        "col_line": { "type": "TableColumn", "label": "Log", "flags": "WidthStretch", "column_id": 0 }
      }
    },
    "button": { "type": "Button", "label": "Cancel", "shortcut": "Esc" }
  } } }
})json";

constexpr const char* kPromptLayout = R"json({
  "type": "Window", "title": "Unsaved Changes", "modal": true, "width": 460, "height": 130,
  "flags": "NoResize|NoCollapse", "closable": true,
  "children": { "vbox": { "type": "VerticalLayout", "spacing": 8, "children": {
    "text": { "type": "Label", "wrap": true,
              "text": "The scene has unsaved changes. The build packs the files on disk, so it will not include them unless you save first." },
    "buttons": { "type": "HorizontalLayout", "spacing": 8, "children": {
      "save":   { "type": "Button", "label": "Save and Build", "order": 0, "shortcut": "Enter" },
      "nosave": { "type": "Button", "label": "Build Without Saving", "order": 1 },
      "cancel": { "type": "Button", "label": "Cancel", "order": 2, "shortcut": "Esc" } } }
  } } }
})json";

} // namespace

build_window::build_window(dynamic&& base) : form(std::move(base)) {}

build_window::~build_window() {
  if (!sync_ctx_)
    return;
  auto unsubscribe = [&](const context& gs) {
    if (gs.event_manager) {
      gs.event_manager->unsubscribe(progress_sub_);
      gs.event_manager->unsubscribe(finished_sub_);
    }
  };
  // May run with the session lock already held (disconnect cleanup).
  if (wish::detail::current_context) {
    unsubscribe(static_cast<const context&>(*wish::detail::current_context));
  } else {
    auto sess_lock = wish::context_rlock{*sync_ctx_};
    unsubscribe(static_cast<const context&>(*sess_lock));
  }
}

void build_window::on_init() {
  auto& gs = static_cast<context&>(sess());
  if (!gs.event_manager)
    return;
  auto handler = [this](bool finished) {
    return [this, finished](const event& e) {
      if (!e.params)
        return;
      auto sess_lock = wish::context_wlock{*sync_ctx_};
      dispatch_scope scope{*sess_lock};
      // The events come from outside RMI dispatch: ask an idle loop to draw.
      sess_lock->dirty.store(wish::kDirtySettleFrames, std::memory_order_release);
      if (finished)
        on_finished(*e.params);
      else
        on_progress(*e.params);
    };
  };
  progress_sub_ = gs.event_manager->subscribe("package_build_progress"_key, handler(false));
  finished_sub_ = gs.event_manager->subscribe("package_build_finished"_key, handler(true));
}

// ── Starting ─────────────────────────────────────────────────────────────────

bool build_window::can_build(context& gs, std::string* why) {
  auto fail = [&](const char* reason) {
    if (why)
      *why = reason;
    return false;
  };
#ifdef __EMSCRIPTEN__
  return fail("the browser editor cannot build packages");
#endif
  if (!gs.package_manager)
    return fail("no package manager");
  if (gs.package_manager->packaged())
    return fail("this is a built project");
  if (gs.package_manager->current_build().state == package_build_state::running)
    return fail("a build is running");
  if (gs.editor_manager && gs.editor_manager->current_play_state(gs) != editor_manager::play_state::editing)
    return fail("stop play mode first");
  return true;
}

bool build_window::request_build(context& gs, request r, bool unsaved, save_fn save) {
  std::string why;
  if (!can_build(gs, &why)) {
    log_warning(kLogEditor, "cannot build: " + why);
    return false;
  }
  if (!window_root_.empty() || !prompt_root_.empty())
    return false; // one at a time
  pending_ = r;
  save_ = std::move(save);
  if (unsaved) {
    open_prompt();
    return true;
  }
  start(gs);
  return true;
}

void build_window::start(context& gs) {
  try {
    gs.package_manager->build(pending_.clean, pending_.run);
  } catch (const std::exception& e) {
    log_error(kLogEditor, std::string("cannot build: ") + e.what());
    return;
  }
  open_window();
  append_line(pending_.clean ? "Clean build" : "Build");
}

// ── Modals ───────────────────────────────────────────────────────────────────

std::string build_window::open_modal(const std::string& prefix, const std::string& json,
                                     std::map<std::string, key_t>& ids) {
  const std::string root = next_available_key(prefix);
  auto tree = wish::import_json(json);
  auto& c = ctx();
  for (auto& [path, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    scale_ui_sizes(*elem);
    ids[path] = id;
  }
  auto root_elem = tree[""];
  sess().ui_objects.merge(std::move(tree), root);
  (*root_elem)["__path__"_key] = root;
  auto& s = sess();
  s.top_level_objects[key_t{root}] = root_elem;
  s.top_level_handlers[key_t{root}] = this;
  return root;
}

void build_window::open_window() {
  std::map<std::string, key_t> ids;
  window_root_ = open_modal("__genie_build_window_", kBuildLayout, ids);
  window_ids_.clear();
  for (auto& [path, id] : ids)
    window_ids_.push_back(id);
  button_id_ = ids["vbox.button"];
  rows_.clear();
  next_child_key_ = 0;
  failed_ = false;
}

void build_window::open_prompt() {
  std::map<std::string, key_t> ids;
  prompt_root_ = open_modal("__genie_build_prompt_", kPromptLayout, ids);
  prompt_ids_.clear();
  for (auto& [path, id] : ids)
    prompt_ids_.push_back(id);
  prompt_save_id_ = ids["vbox.buttons.save"];
  prompt_nosave_id_ = ids["vbox.buttons.nosave"];
  prompt_cancel_id_ = ids["vbox.buttons.cancel"];
}

wish::ui_element_ptr build_window::element(const std::string& root, const std::string& path) const {
  if (root.empty())
    return {};
  auto& s = const_cast<build_window*>(this)->sess();
  auto it = s.ui_objects.find(path.empty() ? root : root + "." + path);
  return it != s.ui_objects.end() ? it->second : wish::ui_element_ptr{};
}

std::vector<std::string> build_window::log_lines() const {
  std::vector<std::string> out;
  for (const auto& r : rows_)
    out.push_back(r.text);
  return out;
}

void build_window::append_line(const std::string& text) {
  auto table = element(window_root_, "vbox.table");
  if (!table)
    return;
  auto* children_p = table->findField<dynamic_ptr>("children"_key);
  if (!children_p || !*children_p)
    return;
  auto& children = *children_p;
  auto& c = ctx();
  auto with_id = [&c](const wish::ui_element_ptr& el) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, el);
    el["__wish_id"_key] = id;
    return id;
  };
  auto cell = wish::ui_element_ptr::create("wish"_key, "Label"_key);
  cell["text"_key] = text;
  if (text.rfind("error", 0) == 0 || text.find(": error") != std::string::npos)
    cell["text_color"_key] = std::string{"#E06C75"};
  else if (text.rfind("warning", 0) == 0)
    cell["text_color"_key] = std::string{"#D8A657"};
  auto row = wish::ui_element_ptr::create("wish"_key, "TableRow"_key);
  log_row entry;
  entry.text = text;
  entry.object_ids = {with_id(row), with_id(cell)};
  auto row_children = dynamic_ptr{key_t{0U}, {}};
  (*row_children)[size_t{0}] = dynamic_ptr{cell};
  (*row)["children"_key] = row_children;
  row->refresh_children_order();
  entry.child_key = next_child_key_++;
  (*children)[entry.child_key] = dynamic_ptr{row};
  rows_.push_back(std::move(entry));
  if (rows_.size() > kMaxRows) {
    for (auto id : rows_.front().object_ids)
      c.objects.erase(id.id);
    children->erase(rows_.front().child_key);
    rows_.pop_front();
  }
}

// ── Build events ─────────────────────────────────────────────────────────────

void build_window::on_progress(const dynamic& payload) {
  if (window_root_.empty())
    return;
  const std::string stage = payload.get_as<std::string>("stage"_key, std::string{});
  const std::string detail = payload.get_as<std::string>("detail"_key, std::string{});
  if (auto label = element(window_root_, "vbox.stage"))
    label["text"_key] = stage.empty() ? std::string{"Building..."} : "Building: " + stage;
  if (auto bar = element(window_root_, "vbox.bar")) {
    const float value = std::clamp(payload.get_as<float>("progress"_key, 0.0f), 0.0f, 1.0f);
    bar["value"_key] = std::max(value, bar->get_as<float>("value"_key, 0.0f));
    bar["label"_key] = detail;
  }
  std::istringstream lines(payload.get_as<std::string>("lines"_key, std::string{}));
  for (std::string line; std::getline(lines, line);)
    if (!line.empty())
      append_line(line);
}

void build_window::on_finished(const dynamic& payload) {
  if (window_root_.empty())
    return;
  const std::string state = payload.get_as<std::string>("state"_key, std::string{});
  std::ostringstream summary;
  summary << "Build " << state << ": " << payload.get_as<int32_t>("packages_written"_key, 0)
          << " package(s) written, " << payload.get_as<int32_t>("packages_skipped"_key, 0) << " up to date; "
          << payload.get_as<int32_t>("files_compressed"_key, 0) << " file(s) compressed, "
          << payload.get_as<int32_t>("files_reused"_key, 0) << " reused";
  char seconds[32];
  std::snprintf(seconds, sizeof seconds, " (%.1f s)", payload.get_as<float>("seconds"_key, 0.0f));
  summary << seconds;
  append_line(summary.str());
  if (state == "failed") {
    failed_ = true;
    if (auto result = element(window_root_, "vbox.result")) {
      result["text"_key] = "Build failed: " + payload.get_as<std::string>("error"_key, std::string{});
      result["text_color"_key] = std::string{"#E06C75"};
      result["visible"_key] = true;
    }
    if (auto label = element(window_root_, "vbox.stage"))
      label["text"_key] = std::string{"Build failed"};
    if (auto button = element(window_root_, "vbox.button"))
      button["label"_key] = std::string{"Close"};
    return;
  }
  log_info(kLogEditor, summary.str());
  request_close_at(window_root_);
}

// ── UI events ────────────────────────────────────────────────────────────────

void build_window::on_event(key_t widget_id, key_t event_name, const dynamic&) {
  auto sess_lock = wish::context_wlock{*sync_ctx_};
  dispatch_scope scope{*sess_lock};
  auto& gs = static_cast<context&>(*sess_lock);

  auto is_root = [&](const std::string& root) {
    auto e = element(root, "");
    return e && e->get_as<key_t>("__wish_id"_key, key_t{0U}) == widget_id;
  };
  if (event_name == "closed"_key) {
    // The modal really closed: only now drop its objects.
    if (is_root(window_root_)) {
      for (auto id : window_ids_)
        ctx().objects.erase(id.id);
      for (auto& r : rows_)
        for (auto id : r.object_ids)
          ctx().objects.erase(id.id);
      rows_.clear();
      window_ids_.clear();
      remove_objects_at(window_root_);
      window_root_.clear();
    } else if (is_root(prompt_root_)) {
      for (auto id : prompt_ids_)
        ctx().objects.erase(id.id);
      prompt_ids_.clear();
      remove_objects_at(prompt_root_);
      prompt_root_.clear();
    }
    return;
  }
  if (event_name != "clicked"_key && event_name != "pressed"_key)
    return;
  if (widget_id == button_id_ && !window_root_.empty()) {
    if (failed_ || gs.package_manager->current_build().state != package_build_state::running) {
      request_close_at(window_root_);
    } else {
      gs.package_manager->cancel_build();
      if (auto label = element(window_root_, "vbox.stage"))
        label["text"_key] = std::string{"Cancelling..."};
    }
    return;
  }
  if (prompt_root_.empty())
    return;
  if (widget_id == prompt_cancel_id_) {
    request_close_at(prompt_root_);
  } else if (widget_id == prompt_save_id_ || widget_id == prompt_nosave_id_) {
    request_close_at(prompt_root_);
    if (widget_id == prompt_save_id_ && save_ && !save_(gs)) {
      log_warning(kLogEditor, "build cancelled: the scene could not be saved");
      return;
    }
    start(gs);
  }
}

// ── Registration ─────────────────────────────────────────────────────────────

void register_build_window() {
  auto proto = dynamic_ptr{"BuildWindow"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("BuildWindow"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "The editor's modal package Build window: progress, log, Cancel. See "
      "spec/36_asset_packages/DESIGN.md section 6.6."));
  dynamic::addClass(
      "genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<build_window>("genie"_key, "BuildWindow"_key));
}

} // namespace bdg::genie
