// MIT License © 2026 Binary Dice Games
/// @file script_vm.cpp
/// @brief genie::script_vm implementation over PocketPy
///        (spec/23_scripting/DESIGN.md sections 5 and 10).
#include "src/scripting/script_vm.hpp"
#include "src/scripting/pocketpy_hooks.h"
#include "src/scripting/pocketpy_sandbox.h"
#if GENIE_ENABLE_SCRIPT_DEBUGGER
#include "src/scripting/pocketpy_debug.h"
#endif

// The public py_TValue definition (needed by py_assign); never defined in
// PocketPy's own C sources, which use the internal one.
#ifndef PK_IS_PUBLIC_INCLUDE
#define PK_IS_PUBLIC_INCLUDE
#endif
#include "pocketpy/pocketpy.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>

namespace bdg::genie {

namespace {

constexpr int kMaxVms = 16;

std::recursive_mutex& vm_mutex() {
  static std::recursive_mutex m;
  return m;
}

/// VM slots handed out by create(); index 0 is PocketPy's default VM,
/// never used for scripts.
std::array<script_vm*, kMaxVms> g_vms{};
std::array<std::atomic<std::int64_t>, kMaxVms> g_deadline_ns{};
std::array<std::atomic<bool>, kMaxVms> g_timed_out{};
bool g_initialized = false;

std::int64_t steady_ns() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// ── Sandbox allowlists (DESIGN 5.2)
// ───────────────────────────────────────────

const char* const kAllowedModules[] = {
    "array2d",
    "base64",
    "easing",
    "enum",
    "json",
    "math",
    "random",
    "unicodedata",
    "vmath",
    // Embedded pure-Python libraries (loaded on first import).
    "bisect",
    "cmath",
    "collections",
    "dataclasses",
    "functools",
    "heapq",
    "operator",
    "typing",
    "long_v1",
    // genie's own modules, created by the scripting runtime.
    "genie",
    "_genie",
};

/// Embedded pure-Python libraries that are *not* allowed; pre-registered as
/// empty modules so `import` cannot load them.
const char* const kDeniedLazyModules[] = {"datetime"};

const char* const kAllowedBuiltins[] = {
    // Types.
    "object",
    "type",
    "int",
    "float",
    "bool",
    "str",
    "list",
    "tuple",
    "dict",
    "set",
    "bytes",
    "slice",
    "range",
    "complex",
    "property",
    "staticmethod",
    "classmethod",
    "super",
    // Exceptions.
    "BaseException",
    "Exception",
    "StopIteration",
    "SyntaxError",
    "RecursionError",
    "OSError",
    "PermissionError",
    "NotImplementedError",
    "TypeError",
    "IndexError",
    "ValueError",
    "RuntimeError",
    "TimeoutError",
    "ZeroDivisionError",
    "NameError",
    "UnboundLocalError",
    "AttributeError",
    "ImportError",
    "AssertionError",
    "KeyError",
    "KeyboardInterrupt",
    "SystemExit",
    // Pure functions.
    "abs",
    "all",
    "any",
    "bin",
    "callable",
    "chr",
    "dir",
    "divmod",
    "enumerate",
    "filter",
    "getattr",
    "hasattr",
    "setattr",
    "delattr",
    "hash",
    "hex",
    "isinstance",
    "issubclass",
    "iter",
    "len",
    "map",
    "max",
    "min",
    "next",
    "ord",
    "print",
    "repr",
    "reversed",
    "round",
    "sorted",
    "sum",
    "zip",
    // Constants and internals the Python-level built-ins rely on.
    "NotImplemented",
    "__minmax_reduce",
    "__name__",
    "__package__",
    // `import` itself: goes through the same hooked importer as the
    // statement (and `dir()` uses it), so it reaches nothing new.
    "__import__",
};

template <std::size_t N>
std::vector<std::string> to_vector(const char* const (&items)[N]) {
  return std::vector<std::string>(std::begin(items), std::end(items));
}

py_GlobalRef module_ref(std::string_view module) {
  std::string name{module};
  if (py_GlobalRef existing = py_getmodule(name.c_str())) {
    return existing;
  }
  return py_newmodule(name.c_str());
}

} // namespace

// ── PocketPy callbacks ───────────────────────────────────────────────────────

struct script_vm_hooks {
  static script_vm* current() {
    return static_cast<script_vm*>(py_getvmctx());
  }

  /// `import x.y` → script asset `x.y` via the resolver; anything else
  /// (`.pyc`, packages, paths with odd characters) is not found.
  static char* importfile(const char* path, int* data_size) {
    script_vm* vm = current();
    if (vm == nullptr || !vm->resolver_) {
      return nullptr;
    }
    std::string p{path};
    constexpr std::string_view suffix = ".py";
    if (p.size() <= suffix.size() ||
        p.compare(p.size() - suffix.size(), suffix.size(), suffix) != 0) {
      return nullptr; // .pyc or other
    }
    p.resize(p.size() - suffix.size());
    std::replace(p.begin(), p.end(), '/', '.');
    std::replace(p.begin(), p.end(), '\\', '.');
    // `pkg/__init__.py` reaches the resolver as "pkg.__init__": it decides
    // whether `pkg` is a package of script assets.
    if (!script_vm::valid_module_name(p)) {
      return nullptr;
    }
    std::optional<std::string> source = vm->resolver_(p);
    if (!source || source->size() > vm->limits_.max_source_bytes) {
      return nullptr;
    }
    constexpr std::string_view init = ".__init__";
    if (p.size() > init.size() && p.ends_with(init))
      p.resize(p.size() - init.size());
    vm->unfinished_imports_.insert(p);
    auto* buffer = static_cast<char*>(py_malloc(source->size() + 1));
    std::copy(source->begin(), source->end(), buffer);
    buffer[source->size()] = '\0';
    if (data_size != nullptr) {
      *data_size = static_cast<int>(source->size());
    }
    return buffer;
  }

  static void print(const char* data) {
    script_vm* vm = current();
    if (vm == nullptr) {
      return;
    }
    vm->print_buffer_ += data;
    std::size_t nl;
    while ((nl = vm->print_buffer_.find('\n')) != std::string::npos) {
      std::string line = vm->print_buffer_.substr(0, nl);
      vm->print_buffer_.erase(0, nl + 1);
      if (vm->print_) {
        vm->print_(line);
      }
    }
    if (vm->print_buffer_.size() > 4096) {
      if (vm->print_) {
        vm->print_(vm->print_buffer_);
      }
      vm->print_buffer_.clear();
    }
  }

  static void flush() {}
  static int getchr() {
    return -1;
  }

  /// Re-arms the watchdog on every new source line once the deadline (or
  /// heap cap) has passed, so catching `TimeoutError` cannot keep a script
  /// running (DESIGN 5.5).
  ///
  /// With a script debugger attached, every event then goes to its hook
  /// (spec/58_script_debugger/DESIGN.md section 3.4).
  static void trace(py_Frame* frame, enum py_TraceEvent event) {
    int index = py_currentvm();
    if (index <= 0 || index >= kMaxVms) {
      return;
    }
    if (event == TRACE_EVENT_LINE) {
      std::int64_t deadline =
          g_deadline_ns[index].load(std::memory_order_relaxed);
      bool expired = deadline != 0 && steady_ns() > deadline;
      if (expired || genie_pk_alloc_cap_hit(index)) {
        g_timed_out[index].store(true, std::memory_order_relaxed);
        genie_pk_force_timeout();
      }
    }
    script_vm* vm = g_vms[index];
    if (vm == nullptr)
      return;
    if (event == TRACE_EVENT_POP && !vm->unfinished_imports_.empty() && !py_checkexc()) {
      if (const char* module = genie_pk_module_of_code(frame))
        vm->unfinished_imports_.erase(module);
    }
#if GENIE_ENABLE_SCRIPT_DEBUGGER
    if (vm->debug_hook_)
      vm->debug_hook_->on_trace(frame, static_cast<int>(event));
#endif
  }
};

// ── script_vm ────────────────────────────────────────────────────────────────

const std::vector<std::string>& script_vm::allowed_modules() {
  static const std::vector<std::string> names = to_vector(kAllowedModules);
  return names;
}

bool script_vm::valid_module_name(std::string_view path) {
  if (path.empty() || path.size() > 63) {
    return false;
  }
  for (char c : path) {
    bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '_' || c == '.';
    if (!ok) {
      return false;
    }
  }
  return path.front() != '.' && path.back() != '.';
}

script_vm::script_vm(int index, const script_limits& limits)
    : index_(index), limits_(limits) {}

std::shared_ptr<script_vm> script_vm::create(
    const script_limits& limits,
    import_resolver resolver) {
  std::lock_guard lock(vm_mutex());
  if (!g_initialized) {
    py_initialize();
    g_initialized = true;
  }
  int index = -1;
  for (int i = 1; i < kMaxVms; ++i) {
    if (g_vms[i] == nullptr) {
      index = i;
      break;
    }
  }
  if (index < 0) {
    throw script_error(
        "no free script VM slot (at most 15 scripted sessions per process)");
  }
  std::shared_ptr<script_vm> vm{new script_vm(index, limits)};
  vm->resolver_ = std::move(resolver);
  g_vms[index] = vm.get();
  vm->initialize();
  return vm;
}

void script_vm::initialize() {
  int previous = py_currentvm();
  genie_pk_alloc_set_vm(index_);
  genie_pk_alloc_set_cap(index_, 0);
  py_switchvm(index_);
  py_resetvm(); // a slot may have been used before: start pristine

  py_Callbacks* cb = py_callbacks();
  cb->importfile = &script_vm_hooks::importfile;
  cb->lazyimport = nullptr;
  cb->print = &script_vm_hooks::print;
  cb->flush = &script_vm_hooks::flush;
  cb->getchr = &script_vm_hooks::getchr;
  cb->displayhook = nullptr;
  py_setvmctx(this);

#if GENIE_ENABLE_SCRIPT_DEBUGGER
  // The debugger evaluates watches with the built-in eval/exec, which the
  // scrub removes from scripts' reach; registers are invisible to Python.
  if (py_ItemRef eval_fn = py_getbuiltin(py_name("eval"))) {
    py_assign(py_getreg(GENIE_PK_REG_DEBUG_EVAL), eval_fn);
  }
  if (py_ItemRef exec_fn = py_getbuiltin(py_name("exec"))) {
    py_assign(py_getreg(GENIE_PK_REG_DEBUG_EXEC), exec_fn);
  }
#endif
  genie_pk_scrub(
      kAllowedModules,
      static_cast<int>(std::size(kAllowedModules)),
      kAllowedBuiltins,
      static_cast<int>(std::size(kAllowedBuiltins)),
      kDeniedLazyModules,
      static_cast<int>(std::size(kDeniedLazyModules)));
  py_sys_settrace(&script_vm_hooks::trace, true);
  py_gc_collect();
  genie_pk_alloc_set_cap(index_, limits_.heap_bytes);

  py_switchvm(previous);
  genie_pk_alloc_set_vm(previous);
}

script_vm* script_vm::current() {
  const int index = py_currentvm();
  return index > 0 && index < kMaxVms ? g_vms[index] : nullptr;
}

script_vm::~script_vm() {
  std::lock_guard lock(vm_mutex());
  int previous = py_currentvm();
  genie_pk_alloc_set_vm(index_);
  genie_pk_alloc_set_cap(index_, 0);
  py_switchvm(index_);
  py_setvmctx(nullptr);
  py_resetvm(); // releases every script object of this session
  py_switchvm(previous == index_ ? 0 : previous);
  genie_pk_alloc_set_vm(previous == index_ ? 0 : previous);
  g_deadline_ns[index_] = 0;
  g_vms[index_] = nullptr;
}

void script_vm::set_print_sink(print_sink sink) {
  std::lock_guard lock(vm_mutex());
  print_ = std::move(sink);
}

script_result script_vm::exec(
    std::string_view source,
    std::string_view filename,
    std::string_view module,
    budget b) {
  if (source.size() > limits_.max_source_bytes) {
    return {
        false,
        false,
        "script source exceeds " + std::to_string(limits_.max_source_bytes) +
            " bytes"};
  }
  if (module != "__main__" && !script_vm::valid_module_name(module)) {
    return {false, false, "invalid module name '" + std::string{module} + "'"};
  }
  entry e(*this, b);
  std::string src{source};
  std::string file{filename};
  py_GlobalRef mod = module_ref(module);
  if (!py_exec(src.c_str(), file.c_str(), EXEC_MODE, mod)) {
    return e.take_error();
  }
  return {};
}

script_result script_vm::reload(
    std::string_view source,
    std::string_view filename,
    std::string_view module) {
  if (source.size() > limits_.max_source_bytes) {
    return {false, false, "script source exceeds " + std::to_string(limits_.max_source_bytes) + " bytes"};
  }
  entry e(*this, budget::load);
  std::string src{source};
  std::string file{filename};
  std::string name{module};
  const bool existed = py_getmodule(name.c_str()) != nullptr;
  py_GlobalRef mod = module_ref(module);
  // The old content waits in a scratch module, where the garbage collector
  // sees it, until the new one ran.
  const auto copy = [](py_Name name, py_Ref value, void* to) {
    py_setdict(static_cast<py_Ref>(to), name, value);
    return true;
  };
  py_GlobalRef old = module_ref("_genie_reload");
  py_cleardict(old);
  py_applydict(mod, copy, old);
  py_cleardict(mod);
  for (const char* kept : {"__name__", "__package__"}) {
    if (py_ItemRef value = py_getdict(old, py_name(kept)))
      py_setdict(mod, py_name(kept), value);
  }
  script_result result;
  if (!py_exec(src.c_str(), file.c_str(), EXEC_MODE, mod)) {
    result = e.take_error();
    if (existed) {
      py_cleardict(mod);
      py_applydict(old, copy, mod);
    } else {
      genie_pk_forget_module(name.c_str());
    }
  }
  py_cleardict(old);
  return result;
}

bool script_vm::has_module(std::string_view module) {
  entry e(*this);
  return py_getmodule(std::string{module}.c_str()) != nullptr;
}

script_result script_vm::eval_str(
    std::string_view expr,
    std::string& out,
    std::string_view module) {
  entry e(*this);
  std::string src{expr};
  py_GlobalRef mod = module_ref(module);
  if (!py_eval(src.c_str(), mod)) {
    return e.take_error();
  }
  if (!py_str(py_retval())) {
    return e.take_error();
  }
  out = py_tostr(py_retval());
  return {};
}

script_result script_vm::compile_check(
    std::string_view source,
    std::string_view filename) {
  if (source.size() > limits_.max_source_bytes) {
    return {
        false,
        false,
        "script source exceeds " + std::to_string(limits_.max_source_bytes) +
            " bytes"};
  }
  entry e(*this);
  std::string src{source};
  std::string file{filename};
  if (!py_compile(src.c_str(), file.c_str(), EXEC_MODE, false)) {
    return e.take_error();
  }
  return {};
}

std::int64_t script_vm::heap_bytes() const {
  return genie_pk_alloc_bytes(index_);
}

std::int64_t script_vm::heap_footprint() const {
  return genie_pk_alloc_footprint(index_);
}

bool script_vm::heap_cap_hit() const {
  return genie_pk_alloc_cap_hit(index_) != 0;
}

void script_vm::reset_heap_flag() {
  collect_garbage();
  genie_pk_alloc_set_cap(index_, limits_.heap_bytes);
}

int script_vm::collect_garbage() {
  std::lock_guard lock(vm_mutex());
  int previous = py_currentvm();
  py_switchvm(index_);
  genie_pk_alloc_set_vm(index_);
  int freed = py_gc_collect();
  py_switchvm(previous);
  genie_pk_alloc_set_vm(previous);
  heap_after_gc_ = heap_bytes();
  gc_started_ = false;
  return freed;
}

bool script_vm::step_garbage_collection(double budget_ms) {
  using clock_type = std::chrono::steady_clock;
  // Objects looked at between two looks at the clock: some 20 to 50 us.
  constexpr int kBlocks = 512;
  std::lock_guard lock(vm_mutex());
  const int previous = py_currentvm();
  py_switchvm(index_);
  genie_pk_alloc_set_vm(index_);
  const int kind = genie_pk_gc_pending();
  bool pending = kind != 0;
  // PocketPy starts collections too, inside a script whose temporaries then
  // survive. Such a collection says nothing about how much is really alive.
  if (kind == 2)
    gc_started_ = false;
  const std::int64_t growth = heap_bytes() - heap_after_gc_;
  if (pending) {
    // Garbage counts towards the cap, so near it freeing cannot wait.
    const bool urgent = limits_.heap_bytes > 0 && heap_bytes() > limits_.heap_bytes / 2;
    const auto start = clock_type::now();
    do {
      pending = genie_pk_gc_step(kBlocks) != 0;
    } while (pending &&
        (urgent || std::chrono::duration<double, std::milli>(clock_type::now() - start).count() < budget_ms));
  } else if (!gc_started_ && growth >= std::max(kMinGcGrowth, heap_after_gc_ / 2)) {
    genie_pk_gc_start();
    gc_started_ = pending = true;
  }
  // Allocations sweep as well and may have finished it since the last call.
  if (!pending && (gc_started_ || heap_bytes() < heap_after_gc_)) {
    heap_after_gc_ = heap_bytes();
    gc_started_ = false;
  }
  py_switchvm(previous);
  genie_pk_alloc_set_vm(previous);
  return pending;
}

void script_vm::begin_frame() {
  frame_used_ms_ = 0.0;
}

double script_vm::frame_budget_remaining_ms() const {
  return static_cast<double>(limits_.frame_ms) * limits_.overrun - frame_used_ms_;
}

double script_vm::callback_remaining_ms() const {
  const std::int64_t deadline = g_deadline_ns[index_].load();
  if (deadline == 0)
    return 0.0;
  return std::max(0.0, static_cast<double>(deadline - overrun_ns_ - steady_ns()) / 1e6);
}

std::vector<std::string> script_vm::builtin_names() {
  entry e(*this);
  std::vector<std::string> names;
  py_applydict(
      py_getmodule("builtins"),
      [](py_Name name, py_Ref, void* ctx) {
        static_cast<std::vector<std::string>*>(ctx)->emplace_back(
            py_name2str(name));
        return true;
      },
      &names);
  std::sort(names.begin(), names.end());
  return names;
}

std::vector<std::string> script_vm::module_names() {
  entry e(*this);
  std::vector<std::string> paths;
  genie_pk_for_each_module(
      [](const char* path, void* ctx) {
        static_cast<std::vector<std::string>*>(ctx)->emplace_back(path);
      },
      &paths);
  std::vector<std::string> out;
  for (const std::string& path : paths) {
    int count = 0;
    py_applydict(
        py_getmodule(path.c_str()),
        [](py_Name, py_Ref, void* ctx) {
          ++*static_cast<int*>(ctx);
          return true;
        },
        &count);
    out.push_back(count == 0 ? path + " (empty)" : path);
  }
  std::sort(out.begin(), out.end());
  return out;
}

// ── Debugger support (spec/58_script_debugger) ──────────────────────────────

#if GENIE_ENABLE_SCRIPT_DEBUGGER

void script_vm::set_debug_hook(debug_hook* hook) {
  std::lock_guard lock(vm_mutex());
  debug_hook_ = hook;
}

void script_vm::suspend_limits() {
  std::int64_t now = steady_ns();
  std::int64_t deadline = g_deadline_ns[index_].load();
  paused_remaining_ns_ = deadline != 0 ? std::max<std::int64_t>(0, deadline - now) : 0;
  paused_at_ns_ = now;
  g_deadline_ns[index_] = 0;
  py_watchdog_end();
}

void script_vm::resume_limits() {
  std::int64_t now = steady_ns();
  std::int64_t paused = now - paused_at_ns_;
  paused_total_ns_ += paused;
  entry_start_ns_ += paused; // the frame budget ignores the pause
  g_timed_out[index_] = false;
  if (depth_ > 0 && paused_remaining_ns_ > 0) {
    g_deadline_ns[index_] = now + paused_remaining_ns_;
    genie_pk_clock_reset();
    py_watchdog_begin(std::max<py_i64>(
        1, static_cast<py_i64>(std::ceil(paused_remaining_ns_ / 1e6))));
  }
}

void script_vm::begin_debug_budget(int ms) {
  g_timed_out[index_] = false;
  g_deadline_ns[index_] = steady_ns() + static_cast<std::int64_t>(ms) * 1000000;
  genie_pk_clock_reset();
  py_watchdog_begin(std::max(1, ms));
}

bool script_vm::end_debug_budget() {
  py_watchdog_end();
  g_deadline_ns[index_] = 0;
  return g_timed_out[index_].exchange(false);
}

std::int64_t script_vm::take_paused_ns() {
  std::int64_t total = paused_total_ns_;
  paused_total_ns_ = 0;
  return total;
}

#endif

// ── limits_pause ─────────────────────────────────────────────────────────────

script_vm::limits_pause::limits_pause(script_vm& vm) : vm_(vm), started_ns_(steady_ns()) {
  const std::int64_t deadline = g_deadline_ns[vm_.index_].load();
  if (vm_.depth_ == 0 || deadline <= started_ns_)
    return; // no limit runs, or it is already over: let it end the script
  remaining_ns_ = deadline - started_ns_;
  g_deadline_ns[vm_.index_] = 0;
  py_watchdog_end();
}

script_vm::limits_pause::~limits_pause() {
  if (remaining_ns_ == 0)
    return;
  const std::int64_t now = steady_ns();
  vm_.entry_start_ns_ += now - started_ns_; // the frame budget ignores it
  g_deadline_ns[vm_.index_] = now + remaining_ns_;
  genie_pk_clock_reset();
  py_watchdog_begin(std::max<py_i64>(1, static_cast<py_i64>(std::ceil(remaining_ns_ / 1e6))));
}

// ── entry ────────────────────────────────────────────────────────────────────

script_vm::entry::entry(script_vm& vm, budget b) : vm_(vm), budget_(b) {
  vm_mutex().lock();
  previous_vm_ = py_currentvm();
  if (previous_vm_ != vm_.index_) {
    py_switchvm(vm_.index_);
  }
  genie_pk_alloc_set_vm(vm_.index_);
  outermost_ = vm_.depth_++ == 0;
  if (outermost_) {
    const script_limits& limits = vm_.limits_;
    // What the script is told it has, and when it is stopped.
    double told_ms = limits.load_ms;
    double budget_ms = told_ms * limits.overrun;
    if (budget_ != budget::load) {
      told_ms = std::min<double>(limits.callback_ms, std::max(0.0, limits.frame_ms - vm_.frame_used_ms_));
      budget_ms = std::min<double>(
          static_cast<double>(limits.callback_ms) * limits.overrun, std::max(0.0, vm_.frame_budget_remaining_ms()));
    }
    vm_.overrun_ns_ = static_cast<std::int64_t>((budget_ms - told_ms) * 1e6);
    vm_.entry_start_ns_ = steady_ns();
    genie_pk_clock_reset();
    g_timed_out[vm_.index_] = false;
    g_deadline_ns[vm_.index_] =
        vm_.entry_start_ns_ + static_cast<std::int64_t>(budget_ms * 1e6);
    py_watchdog_begin(
        std::max<py_i64>(1, static_cast<py_i64>(std::ceil(budget_ms))));
  }
}

script_vm::entry::~entry() {
  if (outermost_) {
    py_watchdog_end();
    g_deadline_ns[vm_.index_] = 0;
    // No code runs any more, so these imports failed: the next one has to run
    // the file again and report its error, not find a half-filled module.
    for (const std::string& name : vm_.unfinished_imports_)
      genie_pk_forget_module(name.c_str());
    vm_.unfinished_imports_.clear();
    if (budget_ != budget::load)
      vm_.frame_used_ms_ +=
          static_cast<double>(steady_ns() - vm_.entry_start_ns_) / 1e6;
  }
  --vm_.depth_;
  if (previous_vm_ != vm_.index_) {
    py_switchvm(previous_vm_);
  }
  genie_pk_alloc_set_vm(previous_vm_);
  vm_mutex().unlock();
}

script_result script_vm::entry::take_error() {
  script_result r;
  r.ok = false;
  r.timed_out = g_timed_out[vm_.index_].load() || py_matchexc(tp_TimeoutError);
  if (char* msg = py_formatexc()) {
    r.error = msg;
    py_free(msg);
  }
  py_clearexc(nullptr);
  if (vm_.heap_cap_hit()) {
    r.error = "MemoryError: script heap limit exceeded (" +
        std::to_string(vm_.limits_.heap_bytes) + " bytes)\n" + r.error;
  } else if (r.timed_out && r.error.find("TimeoutError") == std::string::npos) {
    r.error = "TimeoutError: script exceeded its CPU budget\n" + r.error;
  }
  return r;
}

} // namespace bdg::genie
