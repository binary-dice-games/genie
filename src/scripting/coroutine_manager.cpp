// MIT License © 2026 Binary Dice Games
/// @file coroutine_manager.cpp
/// @brief Registers and implements the per-session coroutine driver.
#include "src/scripting/coroutine_manager.hpp"

#include "src/logging/genie_log.hpp"

#include <algorithm>
#include <variant>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

// Caps how much wall-clock time one tick() call advances wait_seconds by,
// so a long stall (a debugger pause, a slow frame) doesn't fast-forward a
// coroutine's timers -- mirrors animation_manager's identical kMaxDtSeconds
// guard.
constexpr float kMaxDtSeconds = 0.25f;

} // namespace

coroutine_manager_ptr coroutine_manager::instantiate() {
  return std::make_shared<coroutine_manager>(dynamic::instantiate("genie"_key, "__GenieCoroutineManager"_key));
}

coroutine_manager::coroutine_manager(dynamic&& base) : dynamic(std::move(base)) {}

bool coroutine_manager::ready_to_resume(coroutine& co, float dt) {
  yield_instruction& instr = co.pending_instruction();
  return std::visit(
      [&](auto& i) -> bool {
        using T = std::decay_t<decltype(i)>;
        if constexpr (std::is_same_v<T, wait_frames>) {
          return ++i.elapsed_ >= i.frames;
        } else if constexpr (std::is_same_v<T, wait_seconds>) {
          i.elapsed_ += dt;
          return i.elapsed_ >= i.seconds;
        } else if constexpr (std::is_same_v<T, wait_until>) {
          return !i.predicate || i.predicate();
        } else { // wait_for_coroutine
          if (i.nested.empty() || i.nested.done())
            return true;
          if (!i.started_) {
            // First tick since the outer coroutine composed this one --
            // give it a chance to run up to its own first suspension
            // point, matching start()'s own "runs immediately" contract
            // (StartCoroutine(Other()) begins Other() the same frame).
            i.started_ = true;
            i.nested.resume_step();
          } else if (ready_to_resume(i.nested, dt)) {
            i.nested.resume_step();
          }
          return i.nested.done();
        }
      },
      instr);
}

void coroutine_manager::step_all(float dt) {
  // A resumed body (or a wait_until predicate) may start() and stop()
  // coroutines, itself included: walk a copy that keeps every entry alive.
  const std::vector<std::shared_ptr<running_entry>> entries = running_;
  running_entry* const outer = stepping_;
  for (const std::shared_ptr<running_entry>& entry : entries) {
    if (entry->co.done())
      continue; // Stopped by an earlier one in this step.
    coroutine& co = entry->co;

    // resume_step() rethrows a coroutine body's exception (see coroutine.hpp)
    // -- caught here, not swallowed, so a finished coroutine still gets
    // erased from running_ before the exception reaches tick()'s/
    // debug_step()'s caller. Without this, a throwing coroutine would leave
    // a done()==true entry stuck in running_ forever (is_running() would
    // never report it as finished, running_count() would over-count).
    std::exception_ptr thrown;
    stepping_ = entry.get();
    try {
      if (ready_to_resume(co, dt))
        co.resume_step();
    } catch (...) {
      thrown = std::current_exception();
    }
    stepping_ = outer;

    if (co.done())
      std::erase(running_, entry);

    if (thrown) {
      try {
        std::rethrow_exception(thrown);
      } catch (const std::exception& e) {
        log_error(kLogScripting, std::string("coroutine threw: ") + e.what());
      } catch (...) {
        log_error(kLogScripting, "coroutine threw a non-standard exception");
      }
      std::rethrow_exception(thrown);
    }
  }
}

coroutine_id coroutine_manager::start(coroutine co) {
  coroutine_id id = next_id_++;
  co.resume_step(); // Run synchronously up to the first suspension point.
  if (!co.done())
    running_.push_back(std::make_shared<running_entry>(running_entry{id, std::move(co)}));
  return id;
}

void coroutine_manager::stop(coroutine_id id) {
  auto it = std::find_if(running_.begin(), running_.end(), [&](const auto& e) { return e->id == id; });
  if (it == running_.end())
    return;
  const std::shared_ptr<running_entry> entry = *it;
  running_.erase(it);
  // One that stops itself is still executing: step_all() drops it afterwards.
  if (entry.get() != stepping_)
    entry->co = coroutine{};
}

bool coroutine_manager::is_running(coroutine_id id) const {
  return std::any_of(running_.begin(), running_.end(), [&](const auto& e) { return e->id == id; });
}

void coroutine_manager::reset_clock(float preroll_seconds) {
  last_tick_ = std::chrono::steady_clock::now() -
      std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<float>(preroll_seconds));
  has_last_tick_ = preroll_seconds > 0.0f;
}

void coroutine_manager::tick() {
  auto now = std::chrono::steady_clock::now();
  float dt = 0.0f;
  if (has_last_tick_)
    dt = std::chrono::duration<float>(now - last_tick_).count();
  last_tick_ = now;
  has_last_tick_ = true;
  dt = scaled_dt(game_time_, std::clamp(dt, 0.0f, kMaxDtSeconds));

  step_all(dt);
}

void coroutine_manager::debug_step(float dt_seconds) {
  step_all(dt_seconds);
}

void register_coroutine_manager() {
  auto proto = dynamic_ptr{"__GenieCoroutineManager"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Coroutine Manager"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Per-session driver of every running genie::coroutine: resumes each one whose pending "
      "yield instruction (wait_seconds/wait_frames/wait_until, or a nested coroutine) is "
      "satisfied, once per frame."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
