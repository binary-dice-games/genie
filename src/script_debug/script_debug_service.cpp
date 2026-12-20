// MIT License © 2026 Binary Dice Games
/// @file script_debug_service.cpp
/// @brief The script debugger's DAP endpoint (spec/58_script_debugger
///        sections 3.2, 4.1 and 4.4).
#include "src/script_debug/script_debug_service.hpp"

#include "src/config/config.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scripting/script_vm.hpp"

#include <algorithm>
#include <thread>

namespace bdg::genie {

namespace {

constexpr std::string_view kLog = "script_debug";

} // namespace

// ── script_debug_service ─────────────────────────────────────────────────────

script_debug_service& script_debug_service::instance() {
  static script_debug_service service;
  return service;
}

script_debug_service::script_debug_service() {
  transport_.set_handlers(
      [this](json m) { on_message(std::move(m)); },
      [this](bool connected) { on_connection(connected); });
}

bool script_debug_service::listen(const std::string& bind_address, int port) {
  if (bind_address != "127.0.0.1" && bind_address != "localhost") {
    log_warning(kLog, "script debugger listening on " + bind_address +
                          ": anyone who can reach it can run code in the scripts' sandbox");
  }
  if (!transport_.listen(bind_address == "localhost" ? "127.0.0.1" : bind_address, port)) {
    log_error(kLog, "script debugger: " + transport_.error());
    return false;
  }
  log_info(kLog, "script debugger listening on " + bind_address + ":" +
                     std::to_string(transport_.port()));
  return true;
}

void script_debug_service::stop() {
  detach_all();
  transport_.stop();
  configured_cv_.notify_all();
}

void script_debug_service::disconnect_client() {
  wait_for_client_ = false; // ends a --script_debug_wait loop too
  detach_all();
  transport_.drop_client();
  configured_cv_.notify_all();
}

void script_debug_service::set_idle_hook(std::function<void()> hook) {
  std::lock_guard lock(mutex_);
  idle_ = std::move(hook);
  for (auto& [id, s] : sessions_) {
    if (s.current) {
      s.current->set_idle_hook(idle_);
    }
  }
}

void script_debug_service::set_quit_hook(std::function<void()> hook) {
  std::lock_guard lock(mutex_);
  quit_ = std::move(hook);
}

nlohmann::json script_debug_service::status() {
  std::lock_guard lock(mutex_);
  json sessions = json::array();
  for (auto& [id, s] : sessions_) {
    json j = {{"thread_id", id}, {"name", s.info.name}, {"paused", false}};
    if (s.bound && s.bound->paused()) {
      auto stop = s.bound->last_stop();
      j["paused"] = true;
      j["file"] = stop.file;
      j["line"] = stop.line;
      j["reason"] = stop.reason;
    }
    sessions.push_back(j);
  }
  return {{"listening", transport_.listening()},
          {"port", transport_.port()},
          {"attached", attached_},
          {"sessions", sessions}};
}

bool script_debug_service::any_paused() {
  std::lock_guard lock(mutex_);
  for (auto& [id, s] : sessions_) {
    if (s.bound && s.bound->paused()) {
      return true;
    }
  }
  return false;
}

// ── Sessions ─────────────────────────────────────────────────────────────────

int script_debug_service::register_session(session_info info) {
  std::lock_guard lock(mutex_);
  int id = next_thread_id_++;
  session& s = sessions_[id];
  s.thread_id = id;
  s.info = std::move(info);
  if (s.info.name.empty()) {
    s.info.name = "scripts (session " + std::to_string(id) + ")";
  }
  if (s.info.paths) {
    s.info.paths->set_client_root(client_root_);
  }
  if (attached_) {
    s.current = make_debugger(s);
  }
  if (transport_.connected()) {
    transport_.send({{"type", "event"}, {"event", "thread"},
                     {"body", {{"reason", "started"}, {"threadId", id}}}});
  }
  return id;
}

void script_debug_service::unregister_session(int thread_id) {
  std::shared_ptr<script_debugger> current;
  std::shared_ptr<script_debugger> bound;
  {
    std::lock_guard lock(mutex_);
    auto it = sessions_.find(thread_id);
    if (it == sessions_.end()) {
      return;
    }
    current = std::move(it->second.current);
    bound = std::move(it->second.bound);
    sessions_.erase(it);
  }
  if (current) {
    current->detach();
  }
  if (transport_.connected()) {
    transport_.send({{"type", "event"}, {"event", "thread"},
                     {"body", {{"reason", "exited"}, {"threadId", thread_id}}}});
  }
}

void script_debug_service::on_vm_ready(int thread_id, const std::shared_ptr<script_vm>& vm) {
  std::shared_ptr<script_debugger> drop;
  std::shared_ptr<script_debugger> active;
  {
    std::lock_guard lock(mutex_);
    auto it = sessions_.find(thread_id);
    if (it == sessions_.end()) {
      return;
    }
    session& s = it->second;
    if (s.bound != s.current) {
      drop = std::move(s.bound);
      s.bound = s.current;
    }
    active = s.bound;
  }
  drop.reset(); // unhooks the detached debugger from the VM
  if (active && vm) {
    active->bind(vm);
  }
  // --script_debug_wait: hold the first script until the client is set up.
  if (wait_for_client_) {
    std::function<void()> idle;
    {
      std::lock_guard lock(mutex_);
      idle = idle_;
    }
    log_info(kLog, "waiting for a script debugger client on port " + std::to_string(port()));
    while (transport_.listening() && wait_for_client_) {
      {
        std::unique_lock lock(mutex_);
        if (configured_cv_.wait_for(lock, std::chrono::milliseconds(16),
                                    [&] { return configured_; })) {
          break;
        }
      }
      if (idle) {
        idle();
      }
    }
    wait_for_client_ = false;
    std::lock_guard lock(mutex_);
    auto it = sessions_.find(thread_id);
    if (it != sessions_.end() && it->second.current && it->second.current != active) {
      // Attached while we waited: bind the new debugger now.
      active = it->second.current;
      it->second.bound = active;
    }
  }
  if (active) {
    if (vm) {
      active->bind(vm);
    }
    active->drain();
  }
}

void script_debug_service::output(int thread_id, std::string_view category, std::string_view text) {
  std::shared_ptr<script_debugger> dbg;
  {
    std::lock_guard lock(mutex_);
    auto it = sessions_.find(thread_id);
    if (it != sessions_.end()) {
      dbg = it->second.current;
    }
  }
  if (dbg) {
    dbg->output(category, text);
  }
}

std::shared_ptr<script_debugger> script_debug_service::make_debugger(session& s) {
  script_debugger::options opts;
  opts.thread_id = s.thread_id;
  opts.eval_ms = config::get_as<int>("script_debug.eval_ms", opts.eval_ms);
  opts.max_value_chars = static_cast<std::size_t>(
      config::get_as<int>("script_debug.max_value_chars", static_cast<int>(opts.max_value_chars)));
  auto dbg = std::make_shared<script_debugger>(
      nullptr,
      [this](json m) {
        // Responses to requests the service replayed itself are dropped.
        if (m.value("type", "") == "response" && m.value("request_seq", 0) < 0) {
          return;
        }
        send(std::move(m));
      },
      opts);
  if (s.info.paths) {
    dbg->set_paths(s.info.paths);
  }
  if (s.info.entry_label) {
    dbg->set_entry_label(s.info.entry_label);
  }
  if (idle_) {
    dbg->set_idle_hook(idle_);
  }
  for (const auto& [key, request] : breakpoint_requests_) {
    json copy = request;
    copy["seq"] = internal_seq_--;
    dbg->post(std::move(copy));
  }
  if (!exception_request_.is_null()) {
    json copy = exception_request_;
    copy["seq"] = internal_seq_--;
    dbg->post(std::move(copy));
  }
  if (stop_on_entry_) {
    dbg->stop_on_next_line("entry");
  }
  return dbg;
}

// ── Messages ─────────────────────────────────────────────────────────────────

void script_debug_service::send(json message) {
  transport_.send(std::move(message));
}

nlohmann::json script_debug_service::response(
    const json& request,
    bool success,
    json body,
    const std::string& message) {
  json r = {{"type", "response"},
            {"request_seq", request.value("seq", 0)},
            {"success", success},
            {"command", request.value("command", "")},
            {"body", std::move(body)}};
  if (!message.empty()) {
    r["message"] = message;
  }
  return r;
}

nlohmann::json script_debug_service::capabilities() const {
  return {
      {"supportsConfigurationDoneRequest", true},
      {"supportsConditionalBreakpoints", true},
      {"supportsHitConditionalBreakpoints", true},
      {"supportsLogPoints", true},
      {"supportsEvaluateForHovers", true},
      {"supportsExceptionInfoRequest", true},
      {"supportsTerminateRequest", true},
      {"supportsSetVariable", false},
      {"exceptionBreakpointFilters",
       json::array({{{"filter", "uncaught"}, {"label", "Uncaught Exceptions"}, {"default", true}},
                    {{"filter", "raised"}, {"label", "Raised Exceptions"}, {"default", false}}})},
  };
}

void script_debug_service::on_connection(bool connected) {
  if (connected) {
    log_info(kLog, "script debugger client connected");
    return;
  }
  log_info(kLog, "script debugger client disconnected");
  detach_all();
}

void script_debug_service::detach_all() {
  std::vector<std::shared_ptr<script_debugger>> detached;
  {
    std::lock_guard lock(mutex_);
    for (auto& [id, s] : sessions_) {
      if (s.current) {
        detached.push_back(std::move(s.current));
      }
    }
    attached_ = false;
    configured_ = false;
    stop_on_entry_ = false;
    launched_ = false;
    breakpoint_requests_.clear();
    exception_request_ = nullptr;
  }
  configured_cv_.notify_all();
  for (auto& dbg : detached) {
    dbg->detach(); // resumes a paused session; dropped at its next tick
  }
}

std::shared_ptr<script_debugger> script_debug_service::route(const json& request) {
  std::lock_guard lock(mutex_);
  const json args = request.value("arguments", json::object());
  if (args.contains("threadId") && args["threadId"].is_number_integer()) {
    auto it = sessions_.find(args["threadId"].get<int>());
    if (it != sessions_.end()) {
      return it->second.current;
    }
  }
  // Frame and variable ids belong to the stopped session (only one can be
  // stopped: they share the render thread).
  for (auto& [id, s] : sessions_) {
    if (s.current && s.current->paused()) {
      return s.current;
    }
  }
  for (auto& [id, s] : sessions_) {
    if (s.current) {
      return s.current;
    }
  }
  return nullptr;
}

void script_debug_service::on_message(json message) {
  if (message.value("type", "") != "request") {
    return;
  }
  handle_service_request(message);
}

void script_debug_service::handle_service_request(const json& request) {
  const std::string command = request.value("command", "");
  const json args = request.value("arguments", json::object());

  if (command == "initialize") {
    send(response(request, true, capabilities()));
    send({{"type", "event"}, {"event", "initialized"}});
    return;
  }
  if (command == "attach" || command == "launch") {
    {
      std::lock_guard lock(mutex_);
      attached_ = true;
      launched_ = command == "launch";
      stop_on_entry_ = args.value("stopOnEntry", false);
      client_root_ = args.value("projectRoot", std::string{});
      for (auto& [id, s] : sessions_) {
        if (s.info.paths) {
          s.info.paths->set_client_root(client_root_);
        }
        if (!s.current) {
          s.current = make_debugger(s);
        }
      }
    }
    send(response(request, true));
    return;
  }
  if (command == "configurationDone") {
    {
      std::lock_guard lock(mutex_);
      configured_ = true;
    }
    configured_cv_.notify_all();
    send(response(request, true));
    return;
  }
  if (command == "threads") {
    json threads = json::array();
    {
      std::lock_guard lock(mutex_);
      for (auto& [id, s] : sessions_) {
        threads.push_back({{"id", id}, {"name", s.info.name}});
      }
    }
    send(response(request, true, {{"threads", threads}}));
    return;
  }
  if (command == "setBreakpoints" || command == "setExceptionBreakpoints") {
    // Kept here for sessions registered later; every debugger gets a copy,
    // with ids the service assigns so hitBreakpointIds match the reply.
    json forwarded = request;
    std::vector<std::shared_ptr<script_debugger>> targets;
    std::shared_ptr<script_debug_paths> paths;
    {
      std::lock_guard lock(mutex_);
      if (command == "setBreakpoints") {
        json& list = forwarded["arguments"]["breakpoints"];
        if (!list.is_array()) {
          list = json::array();
        }
        for (json& b : list) {
          b["id"] = next_breakpoint_id_++;
        }
        json source = args.value("source", json::object());
        std::string key = source.value("path", "") + "#" +
            std::to_string(source.value("sourceReference", 0));
        breakpoint_requests_[key] = forwarded;
      } else {
        exception_request_ = forwarded;
      }
      for (auto& [id, s] : sessions_) {
        if (s.current) {
          targets.push_back(s.current);
          if (!paths && s.info.paths) {
            paths = s.info.paths;
          }
        }
      }
    }
    if (command == "setExceptionBreakpoints") {
      for (auto& t : targets) {
        json copy = forwarded;
        copy["seq"] = internal_seq_--;
        t->post(std::move(copy));
      }
      send(response(request, true));
      return;
    }
    json source = args.value("source", json::object());
    std::optional<std::string> asset = paths ? paths->to_asset(source)
        : identity_script_paths{}.to_asset(source);
    json result = json::array();
    for (const json& b : forwarded["arguments"]["breakpoints"]) {
      json r = {{"id", b["id"]}, {"verified", asset.has_value()}, {"line", b.value("line", 0)}};
      if (asset) {
        r["source"] = source;
      } else {
        r["message"] = "not a script of this project";
      }
      result.push_back(r);
    }
    for (auto& t : targets) {
      json copy = forwarded;
      copy["seq"] = internal_seq_--;
      t->post(std::move(copy));
    }
    send(response(request, true, {{"breakpoints", result}}));
    return;
  }
  if (command == "disconnect" || command == "terminate") {
    bool quit = command == "terminate" || args.value("terminateDebuggee", false);
    std::function<void()> quit_fn;
    {
      std::lock_guard lock(mutex_);
      quit = quit && (launched_ || command == "terminate");
      quit_fn = quit_;
    }
    detach_all();
    send(response(request, true));
    if (quit && quit_fn) {
      send({{"type", "event"}, {"event", "terminated"}});
      quit_fn();
    }
    return;
  }
  if (auto dbg = route(request)) {
    dbg->post(request);
    return;
  }
  send(response(request, false, json::object(), "no scripted session to debug"));
}

} // namespace bdg::genie
