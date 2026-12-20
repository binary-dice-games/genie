// MIT License © 2026 Binary Dice Games
/// @file script_debugger.cpp
/// @brief genie::script_debugger over PocketPy's trace hook
///        (spec/58_script_debugger/DESIGN.md sections 3.3 and 4).
#include "src/scripting/script_debugger.hpp"
#include "src/scripting/pocketpy_debug.h"

#ifndef PK_IS_PUBLIC_INCLUDE
#define PK_IS_PUBLIC_INCLUDE
#endif
#include "pocketpy/pocketpy.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>

namespace bdg::genie {

namespace {

constexpr int kEventLine = 0;
constexpr int kEventPush = 1;
constexpr int kEventPop = 2;

/// Debugger-private Python helpers, executed into module `_genie_debug` at
/// the first stop. They use only built-ins scripts already have, so the
/// module grants nothing if a script imports it (DESIGN goal 2).
constexpr const char* kHelpersSource = R"PY(
def _short(v, n):
    try:
        r = repr(v)
    except BaseException as e:
        r = '<repr failed: ' + type(e).__name__ + '>'
    if len(r) > n:
        r = r[:n] + '...'
    return r

_SCALARS = ('NoneType', 'bool', 'int', 'float', 'str', 'bytes', 'complex')
_NAMESPACES = ('mappingproxy', 'namedict')

def _expandable(v):
    t = type(v).__name__
    if v is None or t in _SCALARS:
        return False
    if isinstance(v, (list, tuple, dict)):
        return len(v) > 0
    if t in _NAMESPACES:
        return True
    if callable(v) and not isinstance(v, type):
        return False
    return True

def _describe(v, n):
    return (_short(v, n), type(v).__name__, _expandable(v))

def _children(obj, globals_mode, limit):
    out = []
    if isinstance(obj, dict) or type(obj).__name__ in _NAMESPACES:
        for k, v in obj.items():
            if len(out) >= limit:
                break
            name = k if isinstance(k, str) else repr(k)
            if globals_mode:
                if name.startswith('__') or callable(v) or type(v).__name__ == 'module':
                    continue
            out.append((name, v))
    elif isinstance(obj, (list, tuple)):
        i = 0
        for v in obj:
            if i >= limit:
                break
            out.append(('[' + str(i) + ']', v))
            i += 1
    else:
        try:
            names = dir(obj)
        except BaseException:
            names = []
        for name in names:
            if len(out) >= limit:
                break
            if name.startswith('__'):
                continue
            try:
                v = getattr(obj, name)
            except BaseException as e:
                v = e
            if callable(v) and not isinstance(v, type):
                continue
            out.append((name, v))
    return out
)PY";

std::string last_line(std::string text) {
  while (!text.empty() && (text.back() == '\n' || text.back() == ' ')) {
    text.pop_back();
  }
  std::size_t nl = text.rfind('\n');
  return nl == std::string::npos ? text : text.substr(nl + 1);
}

/// The pending exception as text (traceback), or "" if none.
std::string format_pending() {
  std::string out;
  if (char* msg = py_formatexc()) {
    out = msg;
    py_free(msg);
  }
  return out;
}

std::string trim(std::string s) {
  auto not_space = [](unsigned char c) { return !std::isspace(c); };
  s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_space));
  s.erase(std::find_if(s.rbegin(), s.rend(), not_space).base(), s.end());
  return s;
}

/// DAP hit conditions: "N" / "== N", ">= N", "> N", "<= N", "< N", "% N".
bool hit_matches(const std::string& condition, int hits) {
  std::string c = trim(condition);
  std::string op;
  for (const char* candidate : {">=", "<=", "==", ">", "<", "%"}) {
    if (c.rfind(candidate, 0) == 0) {
      op = candidate;
      c = trim(c.substr(op.size()));
      break;
    }
  }
  char* end = nullptr;
  long n = std::strtol(c.c_str(), &end, 10);
  if (c.empty() || end == nullptr || *end != '\0') {
    return true; // unparsable: break every time, like an absent condition
  }
  if (op.empty() || op == "==") {
    return hits == n;
  }
  if (op == ">=") {
    return hits >= n;
  }
  if (op == ">") {
    return hits > n;
  }
  if (op == "<=") {
    return hits <= n;
  }
  if (op == "<") {
    return hits < n;
  }
  return n > 0 && hits % n == 0;
}

std::string base_name(const std::string& path) {
  std::size_t slash = path.find_last_of("/\\");
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

} // namespace

// ── identity_script_paths ────────────────────────────────────────────────────

nlohmann::json identity_script_paths::to_source(const std::string& asset_path) {
  return {{"name", base_name(asset_path)}, {"path", asset_path}};
}

std::optional<std::string> identity_script_paths::to_asset(
    const nlohmann::json& source) {
  if (source.is_object() && source.contains("path") && source["path"].is_string()) {
    return source["path"].get<std::string>();
  }
  return std::nullopt;
}

// ── Construction ─────────────────────────────────────────────────────────────

script_debugger::script_debugger(
    std::shared_ptr<script_vm> vm,
    sender send,
    options opts)
    : vm_(std::move(vm)),
      send_(std::move(send)),
      opts_(opts),
      paths_(std::make_shared<identity_script_paths>()) {
  if (vm_) {
    vm_->set_debug_hook(this);
  }
}

script_debugger::~script_debugger() {
  if (vm_ && vm_->get_debug_hook() == this) {
    vm_->set_debug_hook(nullptr);
  }
}

void script_debugger::bind(std::shared_ptr<script_vm> vm) {
  if (vm_ || !vm) {
    return;
  }
  vm_ = std::move(vm);
  vm_->set_debug_hook(this);
}

void script_debugger::set_paths(std::shared_ptr<script_debug_paths> paths) {
  std::lock_guard lock(mutex_);
  paths_ = paths ? std::move(paths) : std::make_shared<identity_script_paths>();
}

void script_debugger::set_idle_hook(idle_hook hook) {
  idle_ = std::move(hook);
}

void script_debugger::set_entry_label(entry_label label) {
  entry_label_ = std::move(label);
}

script_debugger::stop_info script_debugger::last_stop() const {
  std::lock_guard lock(mutex_);
  return last_stop_;
}

// ── Messages ─────────────────────────────────────────────────────────────────

nlohmann::json script_debugger::response(
    const json& request,
    bool success,
    json body,
    const std::string& message) {
  json r = {
      {"type", "response"},
      {"request_seq", request.value("seq", 0)},
      {"success", success},
      {"command", request.value("command", "")},
  };
  if (!body.is_null()) {
    r["body"] = std::move(body);
  }
  if (!message.empty()) {
    r["message"] = message;
  }
  return r;
}

void script_debugger::send(json message) {
  if (send_) {
    send_(std::move(message));
  }
}

void script_debugger::output(std::string_view category, std::string_view text) {
  send({{"type", "event"},
        {"event", "output"},
        {"body", {{"category", std::string{category}}, {"output", std::string{text}}}}});
}

// ── Requests from any thread ─────────────────────────────────────────────────

void script_debugger::post(json request) {
  if (!handle_now(request)) {
    {
      std::lock_guard lock(mutex_);
      queue_.push_back(std::move(request));
    }
    cv_.notify_all();
  }
}

bool script_debugger::handle_now(const json& request) {
  const std::string command = request.value("command", "");
  if (command == "setBreakpoints") {
    send(set_breakpoints(request));
    return true;
  }
  if (command == "setExceptionBreakpoints") {
    json filters = request.contains("arguments")
        ? request["arguments"].value("filters", json::array())
        : json::array();
    bool raised = false;
    bool uncaught = false;
    for (const json& f : filters) {
      raised |= f == "raised";
      uncaught |= f == "uncaught";
    }
    break_raised_ = raised;
    break_uncaught_ = uncaught;
    send(response(request, true));
    return true;
  }
  if (command == "pause") {
    {
      std::lock_guard lock(mutex_);
      pause_reason_ = "pause";
    }
    pause_requested_ = true;
    send(response(request, true));
    return true;
  }
  if (command == "disconnect" || command == "terminate") {
    detach();
    send(response(request, true));
    return true;
  }
  if ((command == "continue" || command == "next" || command == "stepIn" ||
       command == "stepOut") &&
      !paused_) {
    // Already running: nothing to resume.
    send(response(request, true, {{"allThreadsContinued", true}}));
    return true;
  }
  return false;
}

nlohmann::json script_debugger::set_breakpoints(const json& request) {
  const json args = request.value("arguments", json::object());
  json source = args.value("source", json::object());
  std::optional<std::string> asset;
  {
    std::lock_guard lock(mutex_);
    asset = paths_->to_asset(source);
  }
  std::vector<breakpoint> list;
  json result = json::array();
  json requested = args.value("breakpoints", json::array());
  if (requested.empty() && args.contains("lines")) {
    for (const json& line : args["lines"]) {
      requested.push_back({{"line", line}});
    }
  }
  {
    std::lock_guard lock(mutex_);
    for (const json& b : requested) {
      breakpoint bp;
      bp.id = b.contains("id") && b["id"].is_number_integer() ? b["id"].get<int>()
                                                              : next_breakpoint_id_++;
      bp.line = b.value("line", 0);
      bp.condition = b.value("condition", "");
      bp.hit_condition = b.value("hitCondition", "");
      bp.log_message = b.value("logMessage", "");
      json r = {{"id", bp.id}, {"verified", asset.has_value()}, {"line", bp.line}};
      if (asset) {
        r["source"] = source;
      } else {
        r["message"] = "not a script of this project";
      }
      result.push_back(r);
      list.push_back(std::move(bp));
    }
    if (asset) {
      if (list.empty()) {
        pending_breakpoints_.erase(*asset);
      } else {
        pending_breakpoints_[*asset] = std::move(list);
      }
    }
  }
  ++breakpoint_generation_;
  return response(request, true, {{"breakpoints", result}});
}

void script_debugger::stop_on_next_line(std::string reason) {
  {
    std::lock_guard lock(mutex_);
    pause_reason_ = std::move(reason);
  }
  pause_requested_ = true;
}

void script_debugger::detach() {
  {
    std::lock_guard lock(mutex_);
    pending_breakpoints_.clear();
    queue_.clear();
  }
  ++breakpoint_generation_;
  break_raised_ = false;
  break_uncaught_ = false;
  pause_requested_ = false;
  detach_requested_ = true;
  cv_.notify_all();
}

void script_debugger::drain() {
  if (!vm_) {
    return; // requests wait for bind()
  }
  std::deque<json> pending;
  {
    std::lock_guard lock(mutex_);
    pending.swap(queue_);
  }
  for (const json& request : pending) {
    handle_queued(request, false);
  }
}

// ── VM thread: requests that need the VM ─────────────────────────────────────

void script_debugger::handle_queued(const json& request, bool stopped) {
  const std::string command = request.value("command", "");
  const json args = request.value("arguments", json::object());

  if (command == "evaluate" && !stopped) {
    // Running: evaluate in __main__, outside any frame.
    script_vm::entry e(*vm_);
    evaluating_ = true;
    genie_pk_dbg_state* state = genie_pk_dbg_save();
    std::string error;
    json reply;
    if (ensure_helpers() &&
        eval_in(nullptr, args.value("expression", ""), args.value("context", "") == "repl", error)) {
      int index = keep(py_retval());
      json d = describe(index, "", false);
      reply = response(request, true, {{"result", d["value"]}, {"type", d["type"]},
                                       {"variablesReference", d["variablesReference"]}});
    } else {
      reply = response(request, false, json::object(), error);
    }
    clear_stop_state();
    genie_pk_dbg_restore(state);
    evaluating_ = false;
    send(reply);
    return;
  }
  if (command == "continue" || command == "next" || command == "stepIn" ||
      command == "stepOut") {
    if (!stopped) {
      send(response(request, true, {{"allThreadsContinued", true}}));
      return;
    }
    step_ = command == "continue" ? step_mode::none
        : command == "next"       ? step_mode::over
        : command == "stepIn"     ? step_mode::in
                                  : step_mode::out;
    step_depth_ = frames_.size();
    resume_ = true;
    send(response(request, true, {{"allThreadsContinued", true}}));
    return;
  }
  if (!stopped) {
    send(response(request, false, json::object(), "not stopped"));
    return;
  }

  if (command == "stackTrace") {
    int start = args.value("startFrame", 0);
    int levels = args.value("levels", 0);
    json frames = json::array();
    for (int i = start; i < static_cast<int>(stack_.size()); ++i) {
      if (levels > 0 && i - start >= levels) {
        break;
      }
      const stack_frame& f = stack_[static_cast<std::size_t>(i)];
      json j = {{"id", i + 1}, {"name", f.name}, {"line", f.line}, {"column", f.label ? 0 : 1}};
      if (f.label) {
        j["presentationHint"] = "label";
      } else {
        if (!f.file.empty() && f.file.front() != '<') {
          std::lock_guard lock(mutex_);
          j["source"] = paths_->to_source(f.file);
        }
        if (f.frame == nullptr) {
          j["presentationHint"] = "subtle"; // unwound by an exception
        }
      }
      frames.push_back(std::move(j));
    }
    send(response(request, true, {{"stackFrames", frames}, {"totalFrames", stack_.size()}}));
    return;
  }
  if (command == "scopes") {
    int id = args.value("frameId", 0);
    json scopes = json::array();
    if (id >= 1 && id <= static_cast<int>(stack_.size())) {
      py_Frame* frame = stack_[static_cast<std::size_t>(id - 1)].frame;
      if (frame != nullptr) {
        if (!genie_pk_dbg_frame_is_module(frame)) {
          py_Ref locals = py_pushtmp();
          py_Frame_newlocals(frame, locals);
          int ref = new_var(keep(locals), false);
          py_pop();
          scopes.push_back({{"name", "Locals"}, {"presentationHint", "locals"},
                            {"variablesReference", ref}, {"expensive", false}});
        }
        py_Ref globals = py_pushtmp();
        py_Frame_newglobals(frame, globals);
        int ref = new_var(keep(globals), true);
        py_pop();
        scopes.push_back({{"name", "Globals"}, {"variablesReference", ref}, {"expensive", false}});
      }
    }
    send(response(request, true, {{"scopes", scopes}}));
    return;
  }
  if (command == "variables") {
    int ref = args.value("variablesReference", 0);
    if (ref < 1 || ref > static_cast<int>(vars_.size())) {
      send(response(request, false, json::object(), "unknown variablesReference"));
      return;
    }
    json vars = variables_of(vars_[static_cast<std::size_t>(ref - 1)]);
    send(response(request, true, {{"variables", vars}}));
    return;
  }
  if (command == "evaluate") {
    int id = args.value("frameId", 0);
    py_Frame* frame = nullptr;
    if (id >= 1 && id <= static_cast<int>(stack_.size())) {
      frame = stack_[static_cast<std::size_t>(id - 1)].frame;
    }
    std::string error;
    if (ensure_helpers() &&
        eval_in(frame, args.value("expression", ""), args.value("context", "") == "repl", error)) {
      int index = keep(py_retval());
      json d = describe(index, "", false);
      send(response(request, true, {{"result", d["value"]}, {"type", d["type"]},
                                    {"variablesReference", d["variablesReference"]}}));
    } else {
      send(response(request, false, json::object(), error));
    }
    return;
  }
  if (command == "source") {
    int reference = args.value("sourceReference", 0);
    if (reference == 0 && args.contains("source")) {
      reference = args["source"].value("sourceReference", 0);
    }
    std::optional<std::string> text;
    {
      std::lock_guard lock(mutex_);
      text = paths_->source_text(reference);
    }
    if (text) {
      send(response(request, true, {{"content", *text}, {"mimeType", "text/x-python"}}));
    } else {
      send(response(request, false, json::object(), "source not available"));
    }
    return;
  }
  if (command == "exceptionInfo") {
    if (exception_info_.is_null()) {
      send(response(request, false, json::object(), "not stopped on an exception"));
    } else {
      send(response(request, true, exception_info_));
    }
    return;
  }
  send(response(request, false, json::object(), "unsupported request '" + command + "'"));
}

// ── VM thread: tracing ───────────────────────────────────────────────────────

void script_debugger::sync_breakpoints() {
  std::uint64_t generation = breakpoint_generation_.load();
  if (generation == seen_generation_) {
    return;
  }
  std::lock_guard lock(mutex_);
  seen_generation_ = breakpoint_generation_.load();
  breakpoints_ = pending_breakpoints_;
  cached_file_ = nullptr;
  cached_breakpoints_ = nullptr;
}

void script_debugger::resync_frames(py_Frame* top) {
  frames_.clear();
  for (py_Frame* f = top; f != nullptr; f = genie_pk_dbg_frame_back(f)) {
    frames_.push_back({f, -1});
  }
  std::reverse(frames_.begin(), frames_.end());
}

void script_debugger::on_trace(py_Frame* frame, int event) {
  if (evaluating_ || detach_requested_) {
    return;
  }
  if (event == kEventPush) {
    py_Frame* back = genie_pk_dbg_frame_back(frame);
    bool consistent = frames_.empty() ? back == nullptr : frames_.back().frame == back;
    if (consistent) {
      frames_.push_back({frame, -1});
    } else {
      resync_frames(frame);
    }
    return;
  }
  if (event == kEventPop) {
    if (frames_.empty() || frames_.back().frame != frame) {
      resync_frames(frame);
    }
    bool outermost = genie_pk_dbg_frame_back(frame) == nullptr;
    if (genie_pk_dbg_exc_pending()) {
      auto type = static_cast<py_Type>(genie_pk_dbg_exc_type());
      // StopIteration ends generators; TimeoutError is the watchdog
      // (DESIGN 4.6): neither is a script error worth stopping for.
      bool reportable = !py_issubclass(type, tp_StopIteration) &&
          !py_issubclass(type, tp_TimeoutError);
      const void* id = genie_pk_dbg_exc_identity();
      bool raised = reportable && break_raised_ && id != last_raised_;
      bool uncaught = reportable && break_uncaught_ && outermost && id != last_uncaught_;
      if (raised) {
        last_raised_ = id;
      }
      if (uncaught) {
        last_uncaught_ = id;
      }
      if (raised || uncaught) {
        stop(frame, "exception", {{"description", uncaught ? "Uncaught exception" : "Exception raised"}});
      }
    }
    // Stepping off the end of the outermost frame continues into the next
    // VM entry (DESIGN 4.5).
    if (outermost && (step_ == step_mode::over || step_ == step_mode::out)) {
      step_ = step_mode::in;
    }
    frames_.pop_back();
    return;
  }
  if (event != kEventLine) {
    return;
  }
  int line = 0;
  const char* file = py_Frame_sourceloc(frame, &line);
  if (frames_.empty() || frames_.back().frame != frame) {
    resync_frames(frame);
  }
  frame_entry& top = frames_.back();
  if (top.line == line) {
    return; // back on the same line after a call returned
  }
  top.line = line;

  std::string reason;
  json extra = json::object();
  if (pause_requested_.exchange(false)) {
    std::lock_guard lock(mutex_);
    reason = pause_reason_;
  } else if (step_ != step_mode::none) {
    std::size_t depth = frames_.size();
    if (step_ == step_mode::in || (step_ == step_mode::over && depth <= step_depth_) ||
        (step_ == step_mode::out && depth < step_depth_)) {
      reason = "step";
    }
  }
  sync_breakpoints();
  if (file != cached_file_) {
    cached_file_ = file;
    auto it = breakpoints_.find(file);
    cached_breakpoints_ = it == breakpoints_.end() ? nullptr : &it->second;
  }
  if (cached_breakpoints_ != nullptr) {
    std::vector<int> hit_ids;
    if (check_breakpoint(frame, file, line, hit_ids)) {
      reason = "breakpoint";
      extra["hitBreakpointIds"] = hit_ids;
    }
  }
  if (!reason.empty()) {
    stop(frame, reason, extra);
  }
}

bool script_debugger::check_breakpoint(
    py_Frame* frame,
    const std::string& file,
    int line,
    std::vector<int>& hit_ids) {
  bool any = false;
  for (const breakpoint& bp : *cached_breakpoints_) {
    any |= bp.line == line;
  }
  if (!any) {
    return false;
  }
  // Conditions and log messages run script code: keep the callback's
  // budget and interpreter state out of it.
  vm_->suspend_limits();
  evaluating_ = true;
  genie_pk_dbg_state* state = genie_pk_dbg_save();
  bool helpers = ensure_helpers();
  for (breakpoint& bp : *cached_breakpoints_) {
    if (bp.line != line) {
      continue;
    }
    if (!bp.condition.empty() && helpers) {
      std::string error;
      bool truthy = truthy_in(frame, bp.condition, error);
      if (!error.empty()) {
        output("console", "breakpoint condition error at " + file + ":" +
                              std::to_string(line) + ": " + error + "\n");
        truthy = true;
      }
      if (!truthy) {
        continue;
      }
    }
    ++bp.hits;
    if (!bp.hit_condition.empty() && !hit_matches(bp.hit_condition, bp.hits)) {
      continue;
    }
    if (!bp.log_message.empty()) {
      output("console", (helpers ? format_log(frame, bp.log_message) : bp.log_message) + "\n");
      continue;
    }
    hit_ids.push_back(bp.id);
  }
  clear_stop_state();
  genie_pk_dbg_restore(state);
  evaluating_ = false;
  vm_->resume_limits();
  return !hit_ids.empty();
}

// ── VM thread: stopping ──────────────────────────────────────────────────────

namespace {

struct unwound_frame {
  std::string file;
  int line;
  std::string name;
};

void collect_unwound(const char* file, int line, const char* name, void* ctx) {
  static_cast<std::vector<unwound_frame>*>(ctx)->push_back(
      {file, line, name != nullptr ? name : "<module>"});
}

} // namespace

void script_debugger::stop(py_Frame* frame, const std::string& reason, json extra) {
  step_ = step_mode::none;
  exception_info_ = nullptr;
  stack_.clear();

  // Exception details first: saving the state below parks the exception.
  if (reason == "exception") {
    auto type = static_cast<py_Type>(genie_pk_dbg_exc_type());
    std::string text = format_pending();
    std::string type_name = py_tpname(type);
    exception_info_ = {
        {"exceptionId", type_name},
        {"description", last_line(text)},
        {"breakMode", extra.value("description", "") == "Uncaught exception" ? "unhandled" : "always"},
        {"details", {{"typeName", type_name}, {"message", last_line(text)}, {"stackTrace", text}}},
    };
    extra["text"] = last_line(text);
    std::vector<unwound_frame> unwound;
    genie_pk_dbg_exc_frames(nullptr, &collect_unwound, &unwound);
    int current_line = 0;
    const char* current_file = py_Frame_sourceloc(frame, &current_line);
    if (!unwound.empty() && unwound.back().file == current_file &&
        unwound.back().line == current_line) {
      unwound.pop_back(); // the live frame itself
    }
    for (const unwound_frame& u : unwound) {
      stack_.push_back({nullptr, u.name, u.file, u.line, false});
    }
  }
  for (py_Frame* f = frame; f != nullptr; f = genie_pk_dbg_frame_back(f)) {
    int line = 0;
    const char* file = py_Frame_sourceloc(f, &line);
    stack_.push_back({f, genie_pk_dbg_frame_name(f), file, line, false});
  }
  if (entry_label_) {
    std::string label = entry_label_();
    if (!label.empty()) {
      stack_.push_back({nullptr, label, "", 0, true});
    }
  }

  evaluating_ = true;
  vm_->suspend_limits();
  genie_pk_dbg_state* state = genie_pk_dbg_save();
  {
    std::lock_guard lock(mutex_);
    int line = 0;
    last_stop_ = {py_Frame_sourceloc(frame, &line), 0, reason};
    last_stop_.line = line;
  }
  paused_ = true;
  json body = {{"reason", reason}, {"threadId", opts_.thread_id}, {"allThreadsStopped", true}};
  for (auto& [key, value] : extra.items()) {
    body[key] = value;
  }
  send({{"type", "event"}, {"event", "stopped"}, {"body", body}});

  pause_loop();

  clear_stop_state();
  stack_.clear();
  exception_info_ = nullptr;
  genie_pk_dbg_restore(state);
  vm_->resume_limits();
  paused_ = false;
  evaluating_ = false;
  if (detach_requested_) {
    step_ = step_mode::none;
  }
}

void script_debugger::pause_loop() {
  resume_ = false;
  while (!resume_) {
    std::optional<json> request;
    {
      std::unique_lock lock(mutex_);
      cv_.wait_for(lock, std::chrono::milliseconds(opts_.idle_wait_ms), [&] {
        return !queue_.empty() || detach_requested_.load();
      });
      if (detach_requested_) {
        return;
      }
      if (!queue_.empty()) {
        request = std::move(queue_.front());
        queue_.pop_front();
      }
    }
    if (request) {
      handle_queued(*request, true);
    } else if (idle_) {
      idle_();
    }
  }
}

void script_debugger::clear_stop_state() {
  vars_.clear();
  py_Ref list = py_getreg(GENIE_PK_REG_DEBUG_VARS);
  if (py_islist(list)) {
    py_list_clear(list);
  }
}

// ── Python helpers ───────────────────────────────────────────────────────────

bool script_debugger::ensure_helpers() {
  py_Ref list = py_getreg(GENIE_PK_REG_DEBUG_VARS);
  if (!py_islist(list)) {
    py_newlist(list);
  }
  py_Ref helpers = py_getreg(GENIE_PK_REG_DEBUG_HELPERS);
  if (py_istype(helpers, tp_module)) {
    return true;
  }
  py_GlobalRef mod = py_getmodule("_genie_debug");
  if (mod == nullptr) {
    mod = py_newmodule("_genie_debug");
    vm_->begin_debug_budget(1000);
    bool ok = py_exec(kHelpersSource, "<genie-debug>", EXEC_MODE, mod);
    vm_->end_debug_budget();
    if (!ok) {
      py_clearexc(nullptr);
      return false;
    }
  }
  py_assign(helpers, mod);
  return true;
}

int script_debugger::keep(void* value) {
  py_Ref list = py_getreg(GENIE_PK_REG_DEBUG_VARS);
  if (!py_islist(list)) {
    py_newlist(list);
  }
  py_list_append(list, static_cast<py_Ref>(value));
  return py_list_len(list) - 1;
}

int script_debugger::new_var(int value_index, bool globals) {
  vars_.push_back({value_index, globals});
  return static_cast<int>(vars_.size());
}

bool script_debugger::eval_in(
    py_Frame* frame,
    const std::string& expr,
    bool allow_exec,
    std::string& error) {
  if (expr.empty()) {
    error = "empty expression";
    return false;
  }
  py_StackRef p0 = py_peek(0);
  py_Ref args = py_pushtmp();
  py_newstr(args, expr.c_str());
  py_Ref globals = py_pushtmp();
  py_Frame_newglobals(frame, globals);
  py_Ref locals = py_pushtmp();
  if (frame != nullptr && !genie_pk_dbg_frame_is_module(frame)) {
    py_Frame_newlocals(frame, locals);
  } else {
    py_newnone(locals);
  }
  vm_->begin_debug_budget(opts_.eval_ms);
  bool ok = py_call(py_getreg(GENIE_PK_REG_DEBUG_EVAL), 3, args);
  if (!ok && allow_exec && py_matchexc(tp_SyntaxError)) {
    // A statement in the debug console: run it (its result is None).
    py_clearexc(nullptr);
    ok = py_call(py_getreg(GENIE_PK_REG_DEBUG_EXEC), 3, args);
  }
  bool timed_out = vm_->end_debug_budget();
  if (!ok) {
    timed_out = timed_out || py_matchexc(tp_TimeoutError);
    error = timed_out ? "evaluation timed out" : last_line(format_pending());
    py_clearexc(p0);
    return false;
  }
  py_assign(py_pushtmp(), py_retval());
  py_assign(py_retval(), py_peek(-1));
  py_clearexc(p0); // nothing pending: just resets the stack top
  return true;
}

bool script_debugger::truthy_in(py_Frame* frame, const std::string& expr, std::string& error) {
  if (!eval_in(frame, expr, false, error)) {
    return false;
  }
  py_StackRef p0 = py_peek(0);
  py_Ref value = py_pushtmp();
  py_assign(value, py_retval());
  int truthy = py_bool(value);
  if (truthy < 0) {
    error = last_line(format_pending());
    py_clearexc(p0);
    return false;
  }
  py_clearexc(p0);
  return truthy != 0;
}

std::string script_debugger::format_log(py_Frame* frame, const std::string& message) {
  std::string out;
  std::size_t pos = 0;
  while (pos < message.size()) {
    std::size_t open = message.find('{', pos);
    if (open == std::string::npos) {
      out += message.substr(pos);
      break;
    }
    out += message.substr(pos, open - pos);
    std::size_t close = message.find('}', open);
    if (close == std::string::npos) {
      out += message.substr(open);
      break;
    }
    std::string error;
    std::string expr = message.substr(open + 1, close - open - 1);
    if (eval_in(frame, expr, false, error)) {
      py_StackRef p0 = py_peek(0);
      py_Ref value = py_pushtmp();
      py_assign(value, py_retval());
      if (py_str(value)) {
        out += py_tostr(py_retval());
      } else {
        out += "<error>";
      }
      py_clearexc(p0);
    } else {
      out += "<" + error + ">";
    }
    pos = close + 1;
  }
  return out;
}

nlohmann::json script_debugger::describe(int value_index, const std::string& name, bool) {
  json out = {{"name", name}, {"value", "<unavailable>"}, {"type", ""}, {"variablesReference", 0}};
  py_Ref list = py_getreg(GENIE_PK_REG_DEBUG_VARS);
  py_Ref fn = py_getdict(py_getreg(GENIE_PK_REG_DEBUG_HELPERS), py_name("_describe"));
  if (fn == nullptr) {
    return out;
  }
  py_StackRef p0 = py_peek(0);
  py_Ref args = py_pushtmp();
  py_assign(args, py_list_getitem(list, value_index));
  py_newint(py_pushtmp(), static_cast<py_i64>(opts_.max_value_chars));
  vm_->begin_debug_budget(opts_.eval_ms);
  bool ok = py_call(fn, 2, args);
  bool timed_out = vm_->end_debug_budget();
  if (!ok) {
    out["value"] = timed_out ? "<timed out>" : "<error: " + last_line(format_pending()) + ">";
    py_clearexc(p0);
    return out;
  }
  py_Ref result = py_pushtmp();
  py_assign(result, py_retval());
  out["value"] = py_tostr(py_tuple_getitem(result, 0));
  out["type"] = py_tostr(py_tuple_getitem(result, 1));
  if (py_tobool(py_tuple_getitem(result, 2))) {
    out["variablesReference"] = new_var(value_index, false);
  }
  py_clearexc(p0);
  return out;
}

nlohmann::json script_debugger::variables_of(const var_node& node) {
  json out = json::array();
  py_Ref list = py_getreg(GENIE_PK_REG_DEBUG_VARS);
  py_Ref fn = py_getdict(py_getreg(GENIE_PK_REG_DEBUG_HELPERS), py_name("_children"));
  if (fn == nullptr || !ensure_helpers()) {
    return out;
  }
  py_StackRef p0 = py_peek(0);
  py_Ref args = py_pushtmp();
  py_assign(args, py_list_getitem(list, node.value_index));
  py_newbool(py_pushtmp(), node.globals);
  py_newint(py_pushtmp(), static_cast<py_i64>(opts_.max_children));
  vm_->begin_debug_budget(opts_.eval_ms);
  bool ok = py_call(fn, 3, args);
  bool timed_out = vm_->end_debug_budget();
  if (!ok) {
    out.push_back({{"name", "<error>"},
                   {"value", timed_out ? "timed out" : last_line(format_pending())},
                   {"variablesReference", 0}});
    py_clearexc(p0);
    return out;
  }
  py_Ref children = py_pushtmp();
  py_assign(children, py_retval());
  int n = py_list_len(children);
  for (int i = 0; i < n; ++i) {
    py_Ref pair = py_list_getitem(children, i);
    std::string name = py_tostr(py_tuple_getitem(pair, 0));
    int index = keep(py_tuple_getitem(pair, 1));
    out.push_back(describe(index, name, node.globals));
  }
  py_clearexc(p0);
  return out;
}

} // namespace bdg::genie
