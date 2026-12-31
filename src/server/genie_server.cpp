// MIT License © 2026 Binary Dice Games
/// @file genie_server.cpp
/// @brief Implementation of genie::server.
#include "src/server/genie_server.hpp"

#include "src/render/deferred_renderer.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/server/package_manager.hpp"
#include "src/server/performance_manager.hpp"

#ifndef GENIE_PLAYER_ONLY
#include "src/editor/editor_icons.hpp"
#endif // GENIE_PLAYER_ONLY
#include "src/extensions/extension_host.hpp"

#include "src/logging/genie_log.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/editor_manager.hpp"
#include "src/editor/info_commands.hpp"
#include "src/editor/log_window.hpp"
#include "src/editor/performance_window.hpp"
#endif // GENIE_PLAYER_ONLY
#include "src/perf/perf_monitor.hpp"
#include "src/config/config.hpp"
#include "src/persistence/save_directory.hpp"
#include "src/persistence/save_manager.hpp"
#include "src/server/genie_registry.hpp"

#include <memory>
#include <cctype>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

server::~server() {
  stop_event_pump();
}

void server::start(
    bison::rmi::auth_module_ptr auth_module,
    bison::dynamic listen_params) {
  register_engine_classes();
  init_extensions(); // before any session is accepted
  // Render rate cap (config "render.fps", default 60).
  set_max_fps(effective_fps_cap(config::get_as<int32_t>("render.fps", 60)));
  {
    std::lock_guard<std::mutex> lk{pump_mtx_};
    pump_stop_ = false;
  }
#ifndef GENIE_PLAYER_ONLY
  if (pump_enabled_)
    pump_thread_ = std::thread([this] {
      std::unique_lock<std::mutex> lk{pump_mtx_};
      while (!pump_cv_.wait_for(
          lk, kEditorPumpInterval, [this] { return pump_stop_; })) {
        lk.unlock();
        pump_editor_events();
        lk.lock();
      }
    });
#endif // GENIE_PLAYER_ONLY
  try {
    wish::server::start(std::move(auth_module), std::move(listen_params));
  } catch (...) {
    stop_event_pump();
    close_extensions();
    throw;
  }
}

void server::init_extensions() {
  if (!open_extensions_.empty())
    return;
  const extension_app_info info{project_ ? &*project_ : nullptr, editor_mode_};
  for (const auto& ext : extension_registry::installed()) {
    try {
      ext->on_app_init(info);
    } catch (const std::exception& e) {
      close_extensions();
      throw std::runtime_error("extension '" + std::string{ext->name()} + "' on_app_init: " + e.what());
    }
    open_extensions_.push_back(ext);
  }
}

void server::close_extensions() {
  for (const auto& ext : open_extensions_)
    extension_registry::guarded(*ext, "on_app_close", [&] { ext->on_app_close(); });
  open_extensions_.clear();
}

void server::stop() {
#ifndef GENIE_PLAYER_ONLY
  mcp_.reset(); // before the sessions its handlers lock go away
#endif // GENIE_PLAYER_ONLY
  stop_event_pump();
  wish::server::stop();
  close_extensions(); // after the sessions ended
}

#ifndef GENIE_PLAYER_ONLY
wish::sync_context_ptr server::mcp_session() {
  std::vector<wish::sync_context_ptr> sessions;
  {
    auto lp = session_contexts().rlock();
    for (const auto& [id, holder] : *lp)
      sessions.push_back(holder);
  }
  for (const auto& sync_ctx : sessions) {
    auto sess = wish::context_wlock{*sync_ctx};
    auto& gs = static_cast<context&>(*sess);
    if (gs.editor_manager && gs.editor_manager->ui_attached())
      return sync_ctx;
  }
  return sessions.empty() ? nullptr : sessions.front();
}

void server::start_mcp(mcp::mcp_config config) {
  if (mcp_)
    return;
  auto svc = std::make_unique<mcp::mcp_service>([this] { return mcp_session(); }, std::move(config));
  svc->start();
  mcp_ = std::move(svc);
}
#endif // GENIE_PLAYER_ONLY

void server::enable_trace_capture(std::filesystem::path dir) {
  trace_dir_ = std::move(dir);
  enable_profiling(trace_dir_);
}

std::string server::start_trace_capture(const std::string& label) {
  std::lock_guard<std::mutex> lk{capture_mtx_};
  if (is_capture_active_now())
    return capture_path_.string();
  // The label becomes part of a file name.
  std::string safe;
  for (const char ch : label.substr(0, 40))
    safe += std::isalnum(static_cast<unsigned char>(ch)) || ch == '-' || ch == '_' ? ch : '_';
  if (!start_capture_now(safe))
    throw std::runtime_error("cannot write a trace in " + trace_dir_.string());
  // bison reports only success; the file is the newest trace with this label.
  std::error_code ec;
  std::filesystem::file_time_type newest{};
  capture_path_.clear();
  const std::string suffix = (safe.empty() ? std::string{} : "-" + safe) + ".perfetto-trace";
  for (const auto& e : std::filesystem::directory_iterator(trace_dir_, ec)) {
    const std::string name = e.path().filename().string();
    if (name.rfind("trace-", 0) != 0 || name.size() < suffix.size() ||
        name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0)
      continue;
    const auto time = e.last_write_time(ec);
    if (capture_path_.empty() || time > newest ||
        (time == newest && name > capture_path_.filename().string())) {
      newest = time;
      capture_path_ = e.path();
    }
  }
  return capture_path_.string();
}

std::string server::stop_trace_capture() {
  std::lock_guard<std::mutex> lk{capture_mtx_};
  if (!is_capture_active_now())
    return {};
  stop_capture_now();
  return capture_path_.string();
}

void server::stop_event_pump() {
  {
    std::lock_guard<std::mutex> lk{pump_mtx_};
    pump_stop_ = true;
  }
  pump_cv_.notify_all();
  if (pump_thread_.joinable())
    pump_thread_.join();
}

void server::pump_editor_events() {
#ifndef GENIE_PLAYER_ONLY
  // Snapshot the session list first so no server-level lock is held while
  // dispatching (a subscriber may run arbitrary session code).
  std::vector<wish::sync_context_ptr> sessions;
  {
    auto lp = session_contexts().rlock();
    sessions.reserve(lp->size());
    for (const auto& [id, holder] : *lp)
      sessions.push_back(holder);
  }
  // The log is process-wide, not per session: tell every session's Log
  // panel when it advanced (rate-limited, see kLogRefreshInterval).
  const auto now = std::chrono::steady_clock::now();
  const std::uint64_t log_seq = log_sequence();
  const bool log_changed = log_seq != last_log_seq_sent_ &&
                           now - last_log_event_ >= kLogRefreshInterval;
  if (log_changed) {
    last_log_seq_sent_ = log_seq;
    last_log_event_ = now;
  }
  // The performance panels: only after new frames, at most 4 times a second.
  const std::uint64_t perf_seq = perf::monitor::instance().last_sequence();
  const bool perf_changed = perf_seq != last_perf_seq_sent_ &&
                            now - last_perf_event_ >= kPerfRefreshInterval;
  if (perf_changed) {
    last_perf_seq_sent_ = perf_seq;
    last_perf_event_ = now;
  }
  if (close_poll_ && close_poll_()) {
    bool asked = false;
    for (const auto& sync_ctx : sessions) {
      auto sess = wish::context_wlock{*sync_ctx};
      auto& gs = static_cast<context&>(*sess);
      if (!gs.on_close_requested)
        continue;
      gs.on_close_requested(gs);
      gs.dirty.store(wish::kDirtySettleFrames, std::memory_order_release);
      asked = true;
    }
    if (!asked && quit_handler_)
      quit_handler_();
  }
  for (const auto& sync_ctx : sessions) {
    event_manager_ptr em;
    {
      auto sess = wish::context_wlock{*sync_ctx};
      em = static_cast<context&>(*sess).event_manager;
    }
    if (!em)
      continue;
    if (log_changed)
      em->send(log_window::kLogEventChannel, key_t{0U}, nullptr);
    if (perf_changed)
      em->send(performance_window::kPerfEventChannel, key_t{0U}, nullptr);
    em->dispatch({"on_editor_scene_changed"_key,
                  "on_editor_select_object"_key,
                  editor_manager::kHistoryChannel,
                  editor_manager::kViewChannel,
                  log_window::kLogEventChannel,
                  performance_window::kPerfEventChannel,
                  // Sent by the package build thread.
                  "package_build_progress"_key,
                  "package_build_finished"_key,
                  // Sent by the thumbnail generator on the render thread.
                  "on_asset_thumbnails_ready"_key,
                  // Also sent by the MCP tools' commands.
                  set_asset_info_command::kInfoChannel});
  }
#endif // GENIE_PLAYER_ONLY
}

void server::request_render() {
  std::vector<wish::sync_context_ptr> sessions;
  {
    auto lp = session_contexts().rlock();
    for (const auto& [id, holder] : *lp)
      sessions.push_back(holder);
  }
  for (const auto& sync_ctx : sessions)
    wish::context_wlock {
      *sync_ctx
    } -> dirty.store(wish::kDirtySettleFrames, std::memory_order_release);
}

std::unique_ptr<bison::rmi::context> server::on_create_context(
    bison::key_t session_id) {
  return std::make_unique<genie::context>(session_id);
}

void server::set_project(project p, std::filesystem::path processor) {
  std::error_code ec;
  std::filesystem::create_directories(p.resources_dir, ec);
  set_assets_dir(p.sources(), std::move(processor));
  project_ = std::move(p);
}

void server::on_session_created(wish::context& s) {
  // A project's sessions work on its baked tree in place (set_project());
  // before attach_managers(), which hands resource_dir to every manager.
  // A packaged project keeps the session's own fresh, writable sandbox and
  // reads content from mounted packages (spec/36 section 4.1).
  if (project_ && !project_->packaged)
    s.adopt_persistent_resource_dir(project_->resources_dir);
  static_cast<context&>(s).on_quit_requested = quit_handler_;
  static_cast<context&>(s).on_open_url = url_handler_;
  if (project_) {
    static_cast<context&>(s).project_dir = project_->root;
    static_cast<context&>(s).project_resolution = project_->resolution();
  }
  if (!trace_dir_.empty())
    static_cast<context&>(s).capture = {
        [this](const std::string& label) { return start_trace_capture(label); },
        [this] { return stop_trace_capture(); }};
  if (frame_source_)
    static_cast<context&>(s).injected_input = frame_source_->injected_input();
  if (frame_source_)
    static_cast<context&>(s).screen_capture = {
        [source = frame_source_] {
          auto promise = std::make_shared<std::promise<frame_capture>>();
          auto future = promise->get_future();
          source->request_frame_capture([promise](const frame_capture& f) { promise->set_value(f); });
          return future;
        },
        [this] { request_render(); }};
  // bison::rmi::server::client_worker has already inserted this session into
  // session_contexts() before firing on_session_created -- look up its own
  // sync_context_ptr the same way wish::server::on_create_object() does, so
  // asset_manager can lock session state from its background decode threads.
  wish::sync_context_ptr sync_ctx;
  {
    auto lp = session_contexts().rlock();
    auto it = lp->find(s.session_id.id);
    if (it != lp->end())
      sync_ctx = it->second;
  }
  // Save games and player settings (spec/43_persistence section 5.2): the
  // project's .genie/ in the editor, the per-user data directory in a game
  // run. Before attach_managers(), which reads the settings.
  const project* proj = project_ ? &*project_ : nullptr;
  static_cast<context&>(s).save_dir = save_directory_for(proj, editor_mode_, s.resource_dir);
  static_cast<context&>(s).attach_managers(sync_ctx);
#ifndef GENIE_PLAYER_ONLY
  // The editor's session is in edit mode before any scene can load: frames
  // drawn while its shell is still to come must not run game logic on the
  // scene to be edited (spec/21_editor_ux/DESIGN.md section 11).
  if (auto& gs = static_cast<context&>(s); editor_mode_ && gs.editor_manager)
    gs.editor_manager->enter_edit_mode(gs);
#endif // GENIE_PLAYER_ONLY
  if (auto& sm = static_cast<context&>(s).save_manager) {
    if (proj && editor_mode_ &&
        genie::config::get_as<std::string>("persistence.dir", std::string{})
            .empty())
      sm->set_ignore_root(proj->root);
  }
  if (auto& am = static_cast<context&>(s).asset_manager; am && !assets_.empty()) {
    am->set_source_dir(assets_);
    am->set_processor_path(processor_path_);
    am->set_import_on_open(import_on_open_);
  }
  if (auto& pm = static_cast<context&>(s).package_manager; pm && project_) {
#ifndef GENIE_PLAYER_ONLY
    pm->set_processor(processor_path_);
#endif // GENIE_PLAYER_ONLY
    try {
      pm->configure(*project_);
    } catch (const std::exception& e) {
      log_error(kLogAssets, std::string("packages: ") + e.what());
    }
  }
#ifndef GENIE_PLAYER_ONLY
  // The editor's icon set (spec/21_editor_ux/DESIGN.md section 9.2).
  install_editor_icons(s.resource_dir);
#endif // GENIE_PLAYER_ONLY
  auto& gs = static_cast<context&>(s);
  gs.extensions->session_created(gs);
}

void server::on_session_destroyed(wish::context& s) {
  if (auto& gs = static_cast<context&>(s); gs.extensions)
    gs.extensions->session_destroyed(gs);
  // Explicit: asset_manager's strong session pointer keeps the context (and
  // so this object's destructor) from running on disconnect.
  if (auto& perf = static_cast<context&>(s).performance_manager)
    perf->stop();
#ifndef GENIE_PLAYER_ONLY
  for (const auto& [key, handler] : s.top_level_handlers)
    if (auto* panel = dynamic_cast<performance_window*>(handler))
      panel->set_collecting(false);
#endif // GENIE_PLAYER_ONLY
  wish::server::on_session_destroyed(s);
}

bison::dynamic_ptr server::on_create_object(
    bison::rmi::context& ctx,
    bison::key_t ns,
    bison::key_t klass) {
  if (auto mgr = static_cast<context&>(ctx).find_manager(klass))
    return mgr;
  return wish::server::on_create_object(ctx, ns, klass);
}

} // namespace bdg::genie
