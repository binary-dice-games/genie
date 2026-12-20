// MIT License © 2026 Binary Dice Games
// Tests for genie::script_debugger over a bare script VM
// (spec/58_script_debugger/DESIGN.md sections 4 and 8). A "game" thread runs
// the scripts; the test thread plays the DAP client.
#include "src/scripting/script_debugger.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <future>
#include <mutex>
#include <string>
#include <thread>

using bdg::genie::script_debugger;
using bdg::genie::script_result;
using bdg::genie::script_vm;
using json = nlohmann::json;

namespace {

/// Plays the DAP client: posts requests, waits for responses and events.
class client {
 public:
  void deliver(json message) {
    std::lock_guard lock(m_);
    inbox_.push_back(std::move(message));
    cv_.notify_all();
  }

  void attach(script_debugger* debugger) {
    debugger_ = debugger;
  }

  /// Post a request and wait for its response.
  json request(const std::string& command, json args = json::object()) {
    int seq = next_seq_++;
    debugger_->post({{"seq", seq}, {"type", "request"}, {"command", command},
                     {"arguments", std::move(args)}});
    return wait([&](const json& m) {
      return m.value("type", "") == "response" && m.value("request_seq", 0) == seq;
    });
  }

  json wait_response(int seq) {
    return wait([&](const json& m) {
      return m.value("type", "") == "response" && m.value("request_seq", 0) == seq;
    });
  }

  json wait_event(const std::string& event) {
    return wait([&](const json& m) {
      return m.value("type", "") == "event" && m.value("event", "") == event;
    });
  }

  /// Every output event text received so far, concatenated.
  std::string output() {
    std::lock_guard lock(m_);
    std::string out;
    for (const auto* list : {&seen_, &inbox_}) {
      for (const json& m : *list) {
        if (m.value("event", "") == "output") {
          out += m["body"].value("output", "");
        }
      }
    }
    return out;
  }

 private:
  template <class Pred>
  json wait(Pred pred) {
    std::unique_lock lock(m_);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (true) {
      for (auto it = inbox_.begin(); it != inbox_.end(); ++it) {
        if (pred(*it)) {
          json found = *it;
          seen_.push_back(found);
          inbox_.erase(it);
          return found;
        }
      }
      if (cv_.wait_until(lock, deadline) == std::cv_status::timeout) {
        ADD_FAILURE() << "timed out waiting for a DAP message";
        return json::object();
      }
    }
  }

  std::mutex m_;
  std::condition_variable cv_;
  std::deque<json> inbox_;
  std::deque<json> seen_;
  int next_seq_ = 1;
  script_debugger* debugger_ = nullptr;
};

/// A VM, its debugger and a client.
struct fixture {
  std::shared_ptr<script_vm> vm = script_vm::create();
  client dap;
  std::unique_ptr<script_debugger> debugger;

  explicit fixture(script_debugger::options opts = {}) {
    debugger = std::make_unique<script_debugger>(
        vm, [this](json m) { dap.deliver(std::move(m)); }, opts);
    dap.attach(debugger.get());
  }

  /// Run @p source as file @p file on a game thread.
  std::future<script_result> run(std::string source, std::string file = "test.py",
                                 std::string module = "test") {
    return std::async(std::launch::async, [this, source, file, module] {
      vm->begin_frame();
      return vm->exec(source, file, module);
    });
  }

  void set_breakpoints(const std::string& file, json breakpoints) {
    json r = dap.request("setBreakpoints",
                         {{"source", {{"path", file}}}, {"breakpoints", breakpoints}});
    ASSERT_TRUE(r.value("success", false));
  }

  json stack() {
    return dap.request("stackTrace", {{"threadId", 1}})["body"]["stackFrames"];
  }

  /// name -> value of the frame's Locals (or Globals) scope.
  std::map<std::string, std::string> scope(int frame_id, const std::string& name) {
    json scopes = dap.request("scopes", {{"frameId", frame_id}})["body"]["scopes"];
    std::map<std::string, std::string> out;
    for (const json& s : scopes) {
      if (s["name"] == name) {
        json vars = dap.request("variables", {{"variablesReference", s["variablesReference"]}})
                        ["body"]["variables"];
        for (const json& v : vars) {
          out[v["name"]] = v["value"];
        }
      }
    }
    return out;
  }

  std::string eval(const std::string& expr, int frame_id = 1,
                   const std::string& context = "watch") {
    json r = dap.request("evaluate", {{"expression", expr}, {"frameId", frame_id},
                                      {"context", context}});
    return r.value("success", false) ? r["body"].value("result", "")
                                     : "error: " + r.value("message", "");
  }
};

const char* kFunctionScript =
    "def f(a):\n"          // 1
    "    b = a * 2\n"      // 2
    "    return b\n"       // 3
    "x = 10\n"             // 4
    "y = f(21)\n"          // 5
    "z = y + x\n";         // 6

} // namespace

// ── Breakpoints, call stack, variables, watches ──────────────────────────────

TEST(ScriptDebugger, BreakpointStopsWithCallStackAndLocals) {
  fixture fx;
  fx.set_breakpoints("test.py", {{{"line", 3}}});
  auto done = fx.run(kFunctionScript);

  json stopped = fx.dap.wait_event("stopped");
  EXPECT_EQ(stopped["body"]["reason"], "breakpoint");
  EXPECT_EQ(stopped["body"]["threadId"], 1);
  EXPECT_EQ(fx.debugger->last_stop().line, 3);

  json frames = fx.stack();
  ASSERT_EQ(frames.size(), 2u);
  EXPECT_EQ(frames[0]["name"], "f");
  EXPECT_EQ(frames[0]["line"], 3);
  EXPECT_EQ(frames[0]["source"]["path"], "test.py");
  EXPECT_EQ(frames[1]["name"], "<module>");
  EXPECT_EQ(frames[1]["line"], 5);

  auto locals = fx.scope(1, "Locals");
  EXPECT_EQ(locals["a"], "21");
  EXPECT_EQ(locals["b"], "42");
  auto globals = fx.scope(2, "Globals");
  EXPECT_EQ(globals["x"], "10");
  EXPECT_EQ(globals.count("f"), 0u) << "functions are hidden from Globals";

  EXPECT_EQ(fx.eval("a + b"), "63");
  EXPECT_EQ(fx.eval("x * 2", 2), "20");
  EXPECT_EQ(fx.eval("[a, b]"), "[21, 42]");
  EXPECT_NE(fx.eval("nope").find("NameError"), std::string::npos);

  fx.dap.request("continue", {{"threadId", 1}});
  EXPECT_TRUE(done.get().ok);
  EXPECT_FALSE(fx.debugger->paused());
}

TEST(ScriptDebugger, ExpandsContainersAndObjects) {
  fixture fx;
  fx.set_breakpoints("test.py", {{{"line", 6}}});
  auto done = fx.run(
      "class P:\n"
      "    def __init__(self):\n"
      "        self.hp = 3\n"
      "p = P()\n"
      "d = {'k': [1, 2]}\n"
      "q = 0\n");
  fx.dap.wait_event("stopped");
  json scopes = fx.dap.request("scopes", {{"frameId", 1}})["body"]["scopes"];
  ASSERT_EQ(scopes.size(), 1u) << "module frame: Globals only";
  json vars = fx.dap.request("variables", {{"variablesReference", scopes[0]["variablesReference"]}})
                  ["body"]["variables"];
  int p_ref = 0;
  int d_ref = 0;
  for (const json& v : vars) {
    if (v["name"] == "p") p_ref = v["variablesReference"];
    if (v["name"] == "d") d_ref = v["variablesReference"];
  }
  ASSERT_GT(p_ref, 0);
  ASSERT_GT(d_ref, 0);
  json p = fx.dap.request("variables", {{"variablesReference", p_ref}})["body"]["variables"];
  ASSERT_EQ(p.size(), 1u);
  EXPECT_EQ(p[0]["name"], "hp");
  EXPECT_EQ(p[0]["value"], "3");
  json d = fx.dap.request("variables", {{"variablesReference", d_ref}})["body"]["variables"];
  ASSERT_EQ(d.size(), 1u);
  EXPECT_EQ(d[0]["name"], "k");
  json k = fx.dap.request("variables", {{"variablesReference", d[0]["variablesReference"]}})
               ["body"]["variables"];
  ASSERT_EQ(k.size(), 2u);
  EXPECT_EQ(k[1]["name"], "[1]");
  EXPECT_EQ(k[1]["value"], "2");
  fx.dap.request("continue");
  EXPECT_TRUE(done.get().ok);
}

TEST(ScriptDebugger, BreakpointsInOtherFilesAndRemovedOnesDoNotStop) {
  fixture fx;
  fx.set_breakpoints("other.py", {{{"line", 2}}});
  fx.set_breakpoints("test.py", {{{"line", 2}}});
  fx.set_breakpoints("test.py", json::array()); // cleared again
  EXPECT_TRUE(fx.run(kFunctionScript).get().ok);
}

// ── Stepping ─────────────────────────────────────────────────────────────────

TEST(ScriptDebugger, StepOverInAndOut) {
  fixture fx;
  fx.set_breakpoints("test.py", {{{"line", 4}}});
  auto done = fx.run(kFunctionScript);
  fx.dap.wait_event("stopped");

  fx.dap.request("next", {{"threadId", 1}});
  EXPECT_EQ(fx.dap.wait_event("stopped")["body"]["reason"], "step");
  EXPECT_EQ(fx.stack()[0]["line"], 5);

  fx.dap.request("stepIn", {{"threadId", 1}});
  fx.dap.wait_event("stopped");
  json frames = fx.stack();
  EXPECT_EQ(frames[0]["name"], "f");
  EXPECT_EQ(frames[0]["line"], 2);

  fx.dap.request("stepOut", {{"threadId", 1}});
  fx.dap.wait_event("stopped");
  frames = fx.stack();
  ASSERT_EQ(frames.size(), 1u);
  EXPECT_EQ(frames[0]["line"], 6);

  fx.dap.request("continue");
  EXPECT_TRUE(done.get().ok);
}

TEST(ScriptDebugger, StepOverDoesNotEnterCalls) {
  fixture fx;
  fx.set_breakpoints("test.py", {{{"line", 5}}});
  auto done = fx.run(kFunctionScript);
  fx.dap.wait_event("stopped");
  fx.dap.request("next");
  fx.dap.wait_event("stopped");
  json frames = fx.stack();
  ASSERT_EQ(frames.size(), 1u);
  EXPECT_EQ(frames[0]["line"], 6);
  fx.dap.request("continue");
  EXPECT_TRUE(done.get().ok);
}

TEST(ScriptDebugger, SteppingOffTheEndContinuesIntoTheNextEntry) {
  fixture fx;
  fx.set_breakpoints("a.py", {{{"line", 2}}});
  auto first = fx.run("x = 1\ny = 2\n", "a.py", "a");
  fx.dap.wait_event("stopped");
  fx.dap.request("next");
  EXPECT_TRUE(first.get().ok);

  auto second = fx.run("z = 3\nw = 4\n", "b.py", "b");
  json stopped = fx.dap.wait_event("stopped");
  EXPECT_EQ(stopped["body"]["reason"], "step");
  json frames = fx.stack();
  EXPECT_EQ(frames[0]["source"]["path"], "b.py");
  EXPECT_EQ(frames[0]["line"], 1);
  fx.dap.request("continue");
  EXPECT_TRUE(second.get().ok);
}

TEST(ScriptDebugger, ReturningToTheCallLineDoesNotStopTwice) {
  fixture fx;
  fx.set_breakpoints("test.py", {{{"line", 5}}});
  auto done = fx.run(kFunctionScript);
  fx.dap.wait_event("stopped");
  fx.dap.request("continue");
  EXPECT_TRUE(done.get().ok); // a second stop on line 5 would hang here
}

// ── Conditions, hit counts, logpoints ────────────────────────────────────────

TEST(ScriptDebugger, ConditionsHitCountsAndLogpoints) {
  fixture fx;
  const char* loop =
      "total = 0\n"            // 1
      "for i in range(10):\n"  // 2
      "    total += i\n"       // 3
      "    j = i\n";           // 4
  fx.set_breakpoints("test.py", {{{"line", 3}, {"condition", "i == 7"}},
                                 {{"line", 4}, {"logMessage", "i={i} total={total}"}}});
  auto done = fx.run(loop);
  fx.dap.wait_event("stopped");
  EXPECT_EQ(fx.eval("i"), "7");
  // Clear the condition, stop on the 2nd hit from now.
  fx.set_breakpoints("test.py", {{{"line", 3}, {"hitCondition", "2"}}});
  fx.dap.request("continue");
  fx.dap.wait_event("stopped");
  EXPECT_EQ(fx.eval("i"), "9");
  fx.dap.request("continue");
  EXPECT_TRUE(done.get().ok);
  std::string out = fx.dap.output();
  EXPECT_NE(out.find("i=0 total=0"), std::string::npos) << out;
  EXPECT_NE(out.find("i=6 total=21"), std::string::npos) << out;
}

// ── Exceptions ───────────────────────────────────────────────────────────────

TEST(ScriptDebugger, UncaughtExceptionStopsWithLiveFrame) {
  fixture fx;
  auto done = fx.run(
      "def boom(n):\n"
      "    raise ValueError('bad ' + str(n))\n"
      "def outer():\n"
      "    m = 5\n"
      "    boom(m)\n"
      "outer()\n");
  json stopped = fx.dap.wait_event("stopped");
  EXPECT_EQ(stopped["body"]["reason"], "exception");
  json info = fx.dap.request("exceptionInfo", {{"threadId", 1}});
  ASSERT_TRUE(info.value("success", false));
  EXPECT_EQ(info["body"]["exceptionId"], "ValueError");
  EXPECT_EQ(info["body"]["breakMode"], "unhandled");
  json frames = fx.stack();
  ASSERT_GE(frames.size(), 3u);
  EXPECT_EQ(frames[0]["name"], "boom");
  EXPECT_EQ(frames[0]["presentationHint"], "subtle"); // already unwound
  EXPECT_EQ(frames.back()["name"], "<module>");
  fx.dap.request("continue");
  script_result r = done.get();
  EXPECT_FALSE(r.ok);
  EXPECT_NE(r.error.find("ValueError"), std::string::npos)
      << "the exception still propagates after the stop";
}

TEST(ScriptDebugger, RaisedFilterStopsOnCaughtExceptions) {
  const char* caught =
      "def boom():\n"
      "    v = 1\n"
      "    raise KeyError('k')\n"
      "try:\n"
      "    boom()\n"
      "except KeyError:\n"
      "    ok = True\n";
  {
    fixture fx; // default filters: uncaught only
    EXPECT_TRUE(fx.run(caught).get().ok);
  }
  fixture fx;
  json r = fx.dap.request("setExceptionBreakpoints", {{"filters", {"raised"}}});
  ASSERT_TRUE(r.value("success", false));
  auto done = fx.run(caught);
  json stopped = fx.dap.wait_event("stopped");
  EXPECT_EQ(stopped["body"]["reason"], "exception");
  json frames = fx.stack();
  EXPECT_EQ(frames[0]["name"], "boom");
  EXPECT_EQ(fx.eval("v"), "1") << "the raising frame is still live";
  fx.dap.request("continue");
  EXPECT_TRUE(done.get().ok);
}

// ── Limits and the sandbox ───────────────────────────────────────────────────

TEST(ScriptDebugger, PausingLongerThanTheBudgetDoesNotTimeOut) {
  fixture fx; // default callback budget: 20 ms
  fx.set_breakpoints("test.py", {{{"line", 2}}});
  auto done = fx.run("a = 1\nb = 2\nc = 3\n");
  fx.dap.wait_event("stopped");
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  fx.dap.request("continue");
  script_result r = done.get();
  EXPECT_TRUE(r.ok) << r.error;
  EXPECT_GE(fx.vm->take_paused_ns(), 100'000'000);
  EXPECT_GT(fx.vm->frame_budget_remaining_ms(), 0.0);
}

TEST(ScriptDebugger, RunawayWatchTimesOutAndTheScriptContinues) {
  script_debugger::options opts;
  opts.eval_ms = 30;
  fixture fx(opts);
  fx.set_breakpoints("test.py", {{{"line", 4}}});
  auto done = fx.run(
      "def spin():\n"
      "    while True:\n"
      "        pass\n"
      "x = 1\n");
  fx.dap.wait_event("stopped");
  EXPECT_NE(fx.eval("spin()").find("timed out"), std::string::npos);
  EXPECT_EQ(fx.eval("1 + 1"), "2") << "the next evaluation still works";
  fx.dap.request("continue");
  script_result r = done.get();
  EXPECT_TRUE(r.ok) << r.error;
}

TEST(ScriptDebugger, EvaluationStaysInTheSandbox) {
  fixture fx;
  fx.set_breakpoints("test.py", {{{"line", 2}}});
  auto done = fx.run("a = 1\nb = 2\n");
  fx.dap.wait_event("stopped");
  EXPECT_NE(fx.eval("eval('1')").find("NameError"), std::string::npos);
  EXPECT_NE(fx.eval("exec").find("NameError"), std::string::npos);
  EXPECT_NE(fx.eval("__import__('os').listdir").find("ImportError"), std::string::npos);
  fx.dap.request("continue");
  EXPECT_TRUE(done.get().ok);
  // Scripts still cannot reach eval after a debug session (detach first:
  // the NameError would otherwise stop as an uncaught exception).
  fx.dap.request("disconnect");
  EXPECT_FALSE(fx.vm->exec("eval('1')", "<t>").ok);
}

TEST(ScriptDebugger, ReplStatementsChangeGlobals) {
  fixture fx;
  fx.set_breakpoints("test.py", {{{"line", 2}}});
  auto done = fx.run("a = 1\nb = a + 1\n");
  fx.dap.wait_event("stopped");
  EXPECT_EQ(fx.eval("a = 41", 1, "repl"), "None");
  fx.dap.request("continue");
  EXPECT_TRUE(done.get().ok);
  std::string out;
  ASSERT_TRUE(fx.vm->eval_str("b", out, "test").ok);
  EXPECT_EQ(out, "42");
}

// ── Pause, detach and running-state requests ─────────────────────────────────

TEST(ScriptDebugger, StopOnEntryAndEngineLabel) {
  fixture fx;
  fx.debugger->set_entry_label([] { return std::string("on_tick - Player"); });
  fx.debugger->stop_on_next_line();
  auto done = fx.run(kFunctionScript);
  json stopped = fx.dap.wait_event("stopped");
  EXPECT_EQ(stopped["body"]["reason"], "entry");
  json frames = fx.stack();
  ASSERT_EQ(frames.size(), 2u);
  EXPECT_EQ(frames[0]["line"], 1);
  EXPECT_EQ(frames[1]["name"], "on_tick - Player");
  EXPECT_EQ(frames[1]["presentationHint"], "label");
  fx.dap.request("continue");
  EXPECT_TRUE(done.get().ok);
}

TEST(ScriptDebugger, DetachResumesAndDisablesEverything) {
  fixture fx;
  fx.set_breakpoints("test.py", {{{"line", 2}}, {{"line", 3}}});
  auto done = fx.run(kFunctionScript);
  fx.dap.wait_event("stopped");
  json r = fx.dap.request("disconnect");
  EXPECT_TRUE(r.value("success", false));
  EXPECT_TRUE(done.get().ok);
  EXPECT_TRUE(fx.run(kFunctionScript).get().ok);
}

TEST(ScriptDebugger, StoppedOnlyRequestsFailWhileRunning) {
  fixture fx;
  // Running: queued requests are answered by drain().
  fx.debugger->post({{"seq", 100}, {"type", "request"}, {"command", "stackTrace"}});
  fx.debugger->post({{"seq", 101}, {"type", "request"}, {"command", "evaluate"},
                     {"arguments", {{"expression", "6 * 7"}}}});
  fx.debugger->drain();
  EXPECT_FALSE(fx.dap.wait_response(100).value("success", true));
  json value = fx.dap.wait_response(101);
  EXPECT_TRUE(value.value("success", false));
  EXPECT_EQ(value["body"].value("result", ""), "42");
  EXPECT_TRUE(fx.dap.request("continue").value("success", false));
}
