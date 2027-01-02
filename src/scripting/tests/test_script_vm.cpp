// MIT License © 2026 Binary Dice Games
// Tests for genie::script_vm and the PocketPy sandbox
// (spec/23_scripting/DESIGN.md section 5, PLAN steps 1-2).
#include "src/scripting/pocketpy_hooks.h"
#include "src/scripting/script_vm.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using bdg::genie::script_limits;
using bdg::genie::script_result;
using bdg::genie::script_vm;

namespace {

std::shared_ptr<script_vm> make_vm(script_limits limits = {}) {
  return script_vm::create(limits);
}

bool contains(const std::string& haystack, const std::string& needle) {
  return haystack.find(needle) != std::string::npos;
}

} // namespace

// ── Step 1: basic VM ─────────────────────────────────────────────────────────

TEST(ScriptVm, ExecAndEvalReturnValues) {
  auto vm = make_vm();
  ASSERT_TRUE(vm->exec("x = 6 * 7", "<test>").ok);
  std::string out;
  ASSERT_TRUE(vm->eval_str("x", out).ok);
  EXPECT_EQ(out, "42");
}

TEST(ScriptVm, TwoVmsAreIsolated) {
  auto a = make_vm();
  auto b = make_vm();
  ASSERT_NE(a->index(), b->index());
  ASSERT_TRUE(a->exec("secret = 1", "<a>").ok);
  script_result r = b->exec("print(secret)", "<b>");
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(contains(r.error, "NameError"));
}

TEST(ScriptVm, PrintGoesToTheSink) {
  auto vm = make_vm();
  std::vector<std::string> lines;
  vm->set_print_sink([&](std::string_view l) { lines.emplace_back(l); });
  ASSERT_TRUE(vm->exec("print('hello', 1)\nprint('world')", "<test>").ok);
  ASSERT_EQ(lines.size(), 2u);
  EXPECT_EQ(lines[0], "hello 1");
  EXPECT_EQ(lines[1], "world");
}

TEST(ScriptVm, SyntaxErrorIsReportedWithLine) {
  auto vm = make_vm();
  script_result r = vm->compile_check("def f(:\n  pass\n", "door.py");
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(contains(r.error, "SyntaxError"));
  EXPECT_TRUE(contains(r.error, "door.py"));
  EXPECT_TRUE(vm->compile_check("def f():\n  return 1\n", "ok.py").ok);
}

TEST(ScriptVm, SlotsAreReusedAfterDestruction) {
  std::vector<std::shared_ptr<script_vm>> vms;
  for (int i = 0; i < 3; ++i)
    vms.push_back(make_vm());
  int first = vms[0]->index();
  vms.erase(vms.begin());
  auto again = make_vm();
  EXPECT_EQ(again->index(), first);
  // A reused slot is pristine.
  EXPECT_FALSE(again->exec("print(secret_from_before)", "<t>").ok);
}

// ── Step 2: sandbox (DESIGN 5.2 / 5.3) ───────────────────────────────────────

TEST(Sandbox, DangerousBuiltinsAreAbsent) {
  auto vm = make_vm();
  for (const char* name :
       {"open",
        "exec",
        "eval",
        "compile",
        "input",
        "globals",
        "locals",
        "exit",
        "help"}) {
    script_result r = vm->exec(std::string(name) + "", "<t>");
    EXPECT_FALSE(r.ok) << name << " should not exist";
    EXPECT_TRUE(contains(r.error, "NameError")) << name;
  }
}

TEST(Sandbox, DeniedModulesAreEmptyOrMissing) {
  auto vm = make_vm();
  // Not built at all with PK_ENABLE_OS=0.
  for (const char* name : {"os", "io", "socket", "subprocess", "ctypes"}) {
    script_result r = vm->exec(std::string("import ") + name, "<t>");
    EXPECT_FALSE(r.ok) << name;
    EXPECT_TRUE(contains(r.error, "ImportError")) << name;
  }
  // Registered by PocketPy but scrubbed: they import as empty modules.
  for (const char* name :
       {"stdc",
        "sys",
        "pkpy",
        "gc",
        "time",
        "pickle",
        "importlib",
        "inspect",
        "dis",
        "traceback",
        "datetime"}) {
    std::string out;
    std::string src =
        std::string("import ") + name + "\n_n = len(dir(" + name + "))";
    ASSERT_TRUE(vm->exec(src, "<t>").ok) << name;
    ASSERT_TRUE(vm->eval_str("_n", out).ok);
    EXPECT_EQ(out, "0") << name << " should be empty";
  }
}

TEST(Sandbox, RawMemoryAccessIsUnreachable) {
  auto vm = make_vm();
  // stdc's read/write helpers are gone from the module...
  EXPECT_FALSE(vm->exec("import stdc\nstdc.malloc(8)", "<t>").ok);
  // ...and its types cannot be reached by walking the type table.
  script_result r = vm->exec("object.__subclasses__()", "<t>");
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(contains(r.error, "AttributeError"));
  EXPECT_FALSE(vm->exec("type.__subclasses__(object)", "<t>").ok);
}

TEST(Sandbox, WatchdogCannotBeTurnedOff) {
  auto vm = make_vm();
  EXPECT_FALSE(vm->exec("import pkpy\npkpy.watchdog_end()", "<t>").ok);
}

TEST(Sandbox, AllowedLibrariesWork) {
  auto vm = make_vm();
  script_result r = vm->exec(
      "import math, random, json, collections, functools, heapq, bisect, typing, dataclasses, enum, easing\n"
      "from vmath import vec2\n"
      "assert math.sqrt(16) == 4\n"
      "assert json.loads(json.dumps({'a': [1, 2]}))['a'][1] == 2\n"
      "assert (vec2(1, 2) + vec2(3, 4)).x == 4\n"
      "d = collections.deque([1, 2])\n"
      "assert sorted([3, 1, 2]) == [1, 2, 3]\n"
      "assert len(dir(math)) > 0\n",
      "<t>");
  EXPECT_TRUE(r.ok) << r.error;
}

TEST(Sandbox, ImportsResolveOnlyThroughTheResolver) {
  std::map<std::string, std::string> sources = {
      {"scripts.__init__", ""},
      {"scripts.util", "def twice(x):\n  return 2 * x\n"},
  };
  auto vm = script_vm::create(
      {}, [&](const std::string& p) -> std::optional<std::string> {
        auto it = sources.find(p);
        if (it == sources.end())
          return std::nullopt;
        return it->second;
      });
  script_result r = vm->exec(
      "import scripts.util\nassert scripts.util.twice(21) == 42", "<t>");
  EXPECT_TRUE(r.ok) << r.error;
  r = vm->exec("import scripts.missing", "<t>");
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(contains(r.error, "ImportError"));
  // Path-like names never reach the resolver as paths.
  EXPECT_FALSE(vm->exec("__import__('../etc/passwd')", "<t>").ok);
}

TEST(Sandbox, InfiniteLoopTimesOut) {
  script_limits limits;
  limits.stuck_ms = 20;
  auto vm = make_vm(limits);
  vm->begin_frame();
  script_result r = vm->exec("while True:\n  pass\n", "<t>");
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(r.timed_out);
  EXPECT_TRUE(contains(r.error, "TimeoutError"));
}

TEST(Sandbox, CatchingTimeoutErrorDoesNotKeepRunning) {
  script_limits limits;
  limits.stuck_ms = 20;
  auto vm = make_vm(limits);
  vm->begin_frame();
  script_result r = vm->exec(
      "n = 0\n"
      "while True:\n"
      "  try:\n"
      "    while True: pass\n"
      "  except BaseException:\n"
      "    n += 1\n",
      "<t>");
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(r.timed_out);
}

// The handler must not be entered again and again while the budget is over.
TEST(Sandbox, ATimeoutInATryWithAnotherExceptEndsTheScript) {
  script_limits limits;
  limits.stuck_ms = 20;
  auto vm = make_vm(limits);
  vm->begin_frame();
  script_result r = vm->exec(
      "def f():\n"
      "  try:\n"
      "    while True: pass\n"
      "  except RuntimeError:\n"
      "    print('no')\n"
      "    return\n"
      "f()\n",
      "<t>");
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(r.timed_out);
}

TEST(Sandbox, TheFramesBudgetIsSharedButStopsNothing) {
  script_limits limits;
  limits.callback_ms = 20;
  limits.frame_ms = 30;
  limits.stuck_ms = 60000;
  auto vm = make_vm(limits);
  vm->begin_frame();
  {
    script_vm::entry e(*vm);
    EXPECT_GT(vm->callback_remaining_ms(), 0.0);
    EXPECT_LE(vm->callback_remaining_ms(), 20.0);
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    EXPECT_EQ(vm->callback_remaining_ms(), 0.0);
    EXPECT_TRUE(vm->exec("x = 1", "<t>").ok) << "over the callback's budget";
  }
  EXPECT_GE(vm->frame_used_ms(), 40.0);
  EXPECT_LT(vm->frame_budget_remaining_ms(), 0.0);
  {
    script_vm::entry e(*vm);
    EXPECT_EQ(vm->callback_remaining_ms(), 0.0) << "nothing is left of the frame";
  }
  const script_result r = vm->exec("n = 0\nfor i in range(1000):\n  n += i\n", "<t>");
  EXPECT_TRUE(r.ok) << r.error;
  vm->begin_frame();
  EXPECT_EQ(vm->frame_used_ms(), 0.0);
}

// A browser takes longer to tell the time than to run a bytecode.
TEST(Sandbox, TheWatchdogRarelyReadsTheRealClock) {
  genie_pk_clock_reset();
  const int64_t first = genie_pk_sampled_ns();
  std::this_thread::sleep_for(std::chrono::milliseconds(2));
  EXPECT_EQ(genie_pk_sampled_ns(), first) << "kept for some calls";
  int64_t later = first;
  for (int i = 0; i < 256 && later == first; ++i)
    later = genie_pk_sampled_ns();
  EXPECT_GE(later - first, 2000000) << "but not for long";
  genie_pk_clock_reset();
  EXPECT_LT(genie_pk_clock(), static_cast<clock_t>(CLOCKS_PER_SEC / 10)) << "a reset starts at the time of now";
}

// What others took must not shorten the time of who runs last.
TEST(Sandbox, EachEntryHasTheWholeLimit) {
  script_limits limits;
  limits.callback_ms = 1;
  limits.frame_ms = 1;
  limits.stuck_ms = 200;
  auto vm = make_vm(limits);
  vm->begin_frame();
  EXPECT_TRUE(vm->exec("while True: pass", "<t>").timed_out);
  const auto start = std::chrono::steady_clock::now();
  EXPECT_TRUE(vm->exec("while True: pass", "<t>").timed_out);
  EXPECT_GE(std::chrono::steady_clock::now() - start, std::chrono::milliseconds(190));
}

TEST(Sandbox, ABudgetSetAboveTheLimitRaisesIt) {
  script_limits limits;
  limits.stuck_ms = 100;
  EXPECT_EQ(limits.stop_ms(), 100);
  limits.callback_ms = 5000;
  EXPECT_EQ(limits.stop_ms(), 5000);
}

TEST(Sandbox, ATimeoutErrorOfTheScriptItselfIsNoTimeout) {
  auto vm = make_vm();
  const script_result r = vm->exec("raise TimeoutError('no answer')", "<t>");
  EXPECT_FALSE(r.ok);
  EXPECT_FALSE(r.timed_out);
}

TEST(Sandbox, RecursionStops) {
  script_limits limits;
  limits.callback_ms = 5000; // RecursionError, not a timeout, even on a busy machine
  limits.frame_ms = 10000;
  auto vm = make_vm(limits);
  vm->begin_frame();
  script_result r = vm->exec("def f():\n  return f()\nf()", "<t>");
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(contains(r.error, "RecursionError"));
}

TEST(Sandbox, HeapCapStopsScripts) {
  script_limits limits;
  limits.heap_bytes = 8ll << 20;
  limits.callback_ms = 2000;
  limits.frame_ms = 5000;
  auto vm = make_vm(limits);
  vm->begin_frame();
  // Inside a function, so the list is garbage once the call is aborted.
  script_result r = vm->exec(
      "def grow():\n  x = []\n  while True:\n    x.append('a' * 1000)\ngrow()\n",
      "<t>");
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(vm->heap_cap_hit()) << r.error;
  EXPECT_TRUE(contains(r.error, "MemoryError")) << r.error;
  vm->reset_heap_flag();
  EXPECT_FALSE(vm->heap_cap_hit());
  vm->begin_frame();
  EXPECT_TRUE(vm->exec("y = 1", "<t>").ok);
}

// ── Garbage collection ───────────────────────────────────────────────────────

namespace {
/// Fills `live` with checkable data and leaves garbage of every kind behind.
constexpr const char* kLitter = R"(
class Node:
    def __init__(self, i):
        self.i = i
        self.me = self
def make(n):
    return [(i, 'item' + str(i), [i, i + 1], {'k': i}, Node(i)) for i in range(n)]
def check(items):
    for i in range(len(items)):
        a, b, c, d, e = items[i]
        assert a == i and b == 'item' + str(i) and c == [i, i + 1]
        assert d['k'] == i and e.i == i and e.me is e
live = make(3000)
def litter():
    make(8000)
)";

script_limits gc_limits() {
  script_limits limits;
  limits.callback_ms = 20000;
  limits.frame_ms = 60000;
  return limits;
}
} // namespace

TEST(GarbageCollection, IsSpreadOverSeveralSteps) {
  auto vm = make_vm(gc_limits());
  vm->begin_frame();
  ASSERT_TRUE(vm->exec(kLitter, "<t>").ok);
  vm->collect_garbage();
  const auto live = vm->heap_bytes();
  EXPECT_FALSE(vm->step_garbage_collection()) << "nothing to do yet";
  ASSERT_TRUE(vm->exec("litter()", "<t>").ok);
  ASSERT_GT(vm->heap_bytes(), live + script_vm::kMinGcGrowth);
  // With no time at all, a step still makes a little progress.
  // PocketPy may have started a collection inside litter(); then the garbage
  // that was in use at that moment takes a second one.
  int steps = 0;
  for (int idle = 0; idle < 2; ++steps) {
    ASSERT_LT(steps, 100000);
    idle = vm->step_garbage_collection(0.0) ? 0 : idle + 1;
  }
  EXPECT_GT(steps, 10);
  EXPECT_LT(vm->heap_bytes(), live + live / 4);
  const script_result r = vm->exec("check(live)", "<t>");
  EXPECT_TRUE(r.ok) << r.error;
}

TEST(GarbageCollection, ObjectsCreatedDuringACollectionSurvive) {
  auto vm = make_vm(gc_limits());
  vm->begin_frame();
  ASSERT_TRUE(vm->exec(kLitter, "<t>").ok);
  vm->collect_garbage();
  const auto live = vm->heap_bytes();
  ASSERT_TRUE(vm->exec("litter()\nkept = []", "<t>").ok);
  for (int i = 0; i < 400; ++i) {
    vm->step_garbage_collection(0.0);
    const script_result r = vm->exec("kept.append(make(5))\nmake(20)\nlive[len(kept)] = make(3000)[len(kept)] "
                                     "if len(kept) % 50 == 0 else live[len(kept)]",
        "<t>");
    ASSERT_TRUE(r.ok) << r.error;
  }
  script_result r = vm->exec("check(live)\nfor k in kept:\n    check(k)", "<t>");
  EXPECT_TRUE(r.ok) << r.error;
  // A whole collection may interrupt one that is under way.
  ASSERT_TRUE(vm->exec("litter()", "<t>").ok);
  vm->step_garbage_collection(0.0);
  vm->step_garbage_collection(0.0);
  vm->collect_garbage();
  EXPECT_FALSE(vm->step_garbage_collection(0.0));
  r = vm->exec("check(live)\nfor k in kept:\n    check(k)", "<t>");
  EXPECT_TRUE(r.ok) << r.error;
  EXPECT_LT(vm->heap_bytes(), live * 3);
}

TEST(GarbageCollection, AVmMayBeDestroyedDuringACollection) {
  int index = 0;
  {
    auto vm = make_vm(gc_limits());
    index = vm->index();
    vm->begin_frame();
    ASSERT_TRUE(vm->exec(kLitter, "<t>").ok);
    vm->collect_garbage();
    ASSERT_TRUE(vm->exec("litter()", "<t>").ok);
    ASSERT_TRUE(vm->step_garbage_collection(0.0));
    ASSERT_TRUE(vm->step_garbage_collection(0.0));
  }
  auto vm = make_vm(gc_limits());
  EXPECT_EQ(vm->index(), index);
  vm->begin_frame();
  const script_result r = vm->exec(std::string(kLitter) + "litter()\ncheck(live)", "<t>");
  EXPECT_TRUE(r.ok) << r.error;
}

// PocketPy left part of each traceback entry uninitialized, and the mark followed it as a pointer.
TEST(GarbageCollection, KeptExceptionsSurvive) {
  auto vm = make_vm(gc_limits());
  vm->begin_frame();
  // Leave freed memory full of non-zero bytes, in blocks of about a traceback's size.
  ASSERT_TRUE(vm->exec("def dirty():\n"
                       "    x = ['x' * (200 + i % 200) for i in range(4000)]\n"
                       "dirty()\n",
                    "<t>")
                  .ok);
  vm->collect_garbage();
  ASSERT_TRUE(vm->exec("kept = []\n"
                       "def fail(i):\n"
                       "    raise ValueError(i)\n"
                       "for i in range(200):\n"
                       "    try:\n"
                       "        fail(i)\n"
                       "    except ValueError as e:\n"
                       "        kept.append(e)\n",
                    "<t>")
                  .ok);
  vm->collect_garbage();
  const script_result r = vm->exec("assert [e.args[0] for e in kept] == list(range(200))", "<t>");
  EXPECT_TRUE(r.ok) << r.error;
}

TEST(GarbageCollection, NearTheHeapCapEverythingIsFreedAtOnce) {
  script_limits limits = gc_limits();
  limits.heap_bytes = 24ll << 20;
  auto vm = make_vm(limits);
  vm->begin_frame();
  ASSERT_TRUE(vm->exec(kLitter, "<t>").ok);
  vm->collect_garbage();
  const auto live = vm->heap_bytes();
  // Few objects, so that PocketPy does not collect by itself.
  ASSERT_TRUE(vm->exec("def big():\n    x = ['a' * 100000 for i in range(150)]\nbig()", "<t>").ok);
  ASSERT_GT(vm->heap_bytes(), limits.heap_bytes / 2);
  EXPECT_TRUE(vm->step_garbage_collection(0.0));
  EXPECT_FALSE(vm->step_garbage_collection(0.0));
  EXPECT_LT(vm->heap_bytes(), live + live / 4);
}

TEST(Sandbox, SurfaceMatchesSnapshot) {
  // Any PocketPy upgrade that adds a built-in or a module fails here until
  // it is reviewed and allowlisted (DESIGN 5.2).
  auto vm = make_vm();
  const std::vector<std::string> builtins = {
      "AssertionError",
      "AttributeError",
      "BaseException",
      "Exception",
      "ImportError",
      "IndexError",
      "KeyError",
      "KeyboardInterrupt",
      "NameError",
      "NotImplemented",
      "NotImplementedError",
      "OSError",
      "PermissionError",
      "RecursionError",
      "RuntimeError",
      "StopIteration",
      "SyntaxError",
      "SystemExit",
      "TimeoutError",
      "TypeError",
      "UnboundLocalError",
      "ValueError",
      "ZeroDivisionError",
      "__import__",
      "__minmax_reduce",
      "__name__",
      "__package__",
      "abs",
      "all",
      "any",
      "bin",
      "bool",
      "bytes",
      "callable",
      "chr",
      "classmethod",
      "complex",
      "delattr",
      "dict",
      "dir",
      "divmod",
      "enumerate",
      "filter",
      "float",
      "getattr",
      "hasattr",
      "hash",
      "hex",
      "int",
      "isinstance",
      "issubclass",
      "iter",
      "len",
      "list",
      "map",
      "max",
      "min",
      "next",
      "object",
      "ord",
      "print",
      "property",
      "range",
      "repr",
      "reversed",
      "round",
      "set",
      "setattr",
      "slice",
      "sorted",
      "staticmethod",
      "str",
      "sum",
      "super",
      "tuple",
      "type",
      "zip"};
  EXPECT_EQ(vm->builtin_names(), builtins);
  const std::vector<std::string> modules = {
      "__main__",
      "array2d",
      "base64",
      "builtins",
      "datetime (empty)",
      "dis (empty)",
      "easing",
      "enum",
      "gc (empty)",
      "importlib (empty)",
      "inspect (empty)",
      "json",
      "math",
      "pickle (empty)",
      "picoterm (empty)",
      "pkpy (empty)",
      "random",
      "stdc (empty)",
      "sys (empty)",
      "time (empty)",
      "traceback (empty)",
      "unicodedata",
      "vmath"};
  EXPECT_EQ(vm->module_names(), modules);
}

// ── Failed modules ───────────────────────────────────────────────────────────

TEST(ScriptVmModules, AFailedImportRunsAgainAndTheOthersStay) {
  std::map<std::string, std::string> files;
  for (const char* name : {"m", "f", "t", "c", "h", "p", "w", "g"})
    files[name] = "raise ValueError('boom')\n";
  auto vm = script_vm::create({}, [&](const std::string& name) -> std::optional<std::string> {
    auto it = files.find(name);
    return it == files.end() ? std::nullopt : std::optional{it->second};
  });
  const std::vector<std::string> built_in = vm->module_names();
  for (int round = 0; round < 2; ++round) {
    for (const auto& [name, source] : files) {
      const auto r = vm->exec("import " + name, "t.py");
      EXPECT_FALSE(r.ok) << name;
      EXPECT_NE(r.error.find("boom"), std::string::npos) << name << ": " << r.error;
      EXPECT_FALSE(vm->has_module(name));
    }
  }
  for (auto& [name, source] : files) {
    source = "name = __name__\n";
    ASSERT_TRUE(vm->exec("import " + name, "t.py").ok) << name;
  }
  vm->collect_garbage();
  for (const auto& [name, source] : files) {
    std::string out;
    ASSERT_TRUE(vm->eval_str(name + ".name", out).ok) << name;
    EXPECT_EQ(out, name);
  }
  const std::vector<std::string> now = vm->module_names();
  for (const std::string& name : built_in)
    EXPECT_NE(std::find(now.begin(), now.end(), name), now.end()) << name;
}

TEST(ScriptVmModules, AModuleThatFailsKeepsTheClassesItMadeUsable) {
  auto vm = script_vm::create({}, [](const std::string&) -> std::optional<std::string> {
    return "import math\nvalue = 3\nclass Kept:\n    def get(self):\n        return value\n"
           "math.kept = Kept\nraise ValueError()\n";
  });
  EXPECT_FALSE(vm->exec("import broken", "t.py").ok);
  vm->collect_garbage();
  ASSERT_TRUE(vm->exec("import math", "t.py").ok);
  std::string out;
  const auto r = vm->eval_str("math.kept().get()", out);
  ASSERT_TRUE(r.ok) << r.error;
  EXPECT_EQ(out, "3");
}

// ── Loading and slow engine work ─────────────────────────────────────────────

TEST(LoadBudget, LoadingIsNotTakenFromTheFrame) {
  script_limits limits;
  limits.callback_ms = 1;
  limits.stuck_ms = 20000;
  auto vm = make_vm(limits);
  vm->begin_frame();
  const char* slow = "n = 0\nfor i in range(300000):\n  n += i\n";
  EXPECT_TRUE(vm->exec(slow, "<t>", "__main__", script_vm::budget::load).ok);
  EXPECT_EQ(vm->frame_used_ms(), 0.0);
  EXPECT_TRUE(vm->exec(slow, "<t>", "__main__").ok);
  EXPECT_GT(vm->frame_used_ms(), 0.0);
}

TEST(LoadBudget, AnEndlessLoopWhileLoadingStillEnds) {
  script_limits limits;
  limits.stuck_ms = 50;
  auto vm = make_vm(limits);
  EXPECT_TRUE(vm->exec("while True: pass", "<t>", "__main__", script_vm::budget::load).timed_out);
}


TEST(LimitsPause, EngineWorkCountsNeitherForTheCallbackNorForTheFrame) {
  script_limits limits;
  limits.callback_ms = 100;
  limits.stuck_ms = 100;
  limits.frame_ms = 10000;
  auto vm = make_vm(limits);
  vm->begin_frame();
  {
    script_vm::entry e(*vm);
    {
      script_vm::limits_pause pause(*vm);
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
    EXPECT_GT(vm->callback_remaining_ms(), 0.0) << "the callback still has its budget";
    EXPECT_TRUE(vm->exec("x = 1", "<t>").ok);
    // And the limit is still one: it runs out.
    EXPECT_TRUE(vm->exec("while True: pass", "<t>").timed_out);
  }
  EXPECT_GE(vm->frame_used_ms(), 90.0);
  EXPECT_LT(vm->frame_used_ms(), 300.0);
}

TEST(LimitsPause, OutsideAnEntryNothingHappens) {
  auto vm = make_vm();
  { script_vm::limits_pause pause(*vm); }
  EXPECT_TRUE(vm->exec("x = 1", "<t>").ok);
}
