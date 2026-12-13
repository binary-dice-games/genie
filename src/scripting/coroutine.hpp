// MIT License © 2026 Binary Dice Games
/**
 * @file coroutine.hpp
 * @brief genie::coroutine -- a C++20 stackless coroutine type for writing
 *        multi-frame game logic (movement, sequenced actions, ...) without a
 *        hand-rolled state machine, driven once per frame by
 *        `coroutine_manager` (spec/15_coroutines/DESIGN.md).
 */
#pragma once

#include <coroutine>
#include <cstdint>
#include <exception>
#include <functional>
#include <variant>

namespace bdg::genie {

/**
 * @brief `co_await wait_seconds(1.5f);` -- suspend the calling coroutine
 * until at least @c seconds of tick time has elapsed, then resume.
 *
 * Measured in `coroutine_manager::tick()`'s own dt (real elapsed time
 * between ticks, clamped the same way `animation_manager`/`physics_manager`
 * clamp theirs), not wall-clock time read directly -- `debug_step()`
 * advances it deterministically instead, for tests.
 */
struct wait_seconds {
  // Explicit (non-aggregate) constructor rather than relying on C++20's
  // parenthesized aggregate initialization (P0960) for `wait_seconds(1.5f)`
  // call sites -- keeps this portable across compilers/standard-library
  // versions without needing to verify P0960 support on each one (see the
  // project's MSVC-conformance caution in CLAUDE.md).
  explicit wait_seconds(float seconds) : seconds(seconds) {}

  float seconds;
  float elapsed_ = 0.0f; // Internal bookkeeping, mutated by coroutine_manager.
};

/**
 * @brief `co_await wait_frames(1);` -- suspend the calling coroutine for
 * exactly @c frames further `coroutine_manager` ticks. `wait_frames(1)` is
 * the coroutine equivalent of Unity's `yield return null`: wait for the
 * next frame.
 */
struct wait_frames {
  explicit wait_frames(int32_t frames = 1) : frames(frames) {}

  int32_t frames;
  int32_t elapsed_ = 0; // Internal bookkeeping, mutated by coroutine_manager.
};

/**
 * @brief `co_await wait_until([&]{ return door.is_open(); });` -- suspend
 * the calling coroutine until @c predicate() returns `true`, re-testing it
 * once per tick. An empty @c predicate is treated as always-true (resumes
 * on the next tick), so this also plays the role of Unity's
 * `WaitUntil`/`WaitWhile` pair (negate the condition for "wait while").
 */
struct wait_until {
  explicit wait_until(std::function<bool()> predicate = {}) : predicate(std::move(predicate)) {}

  std::function<bool()> predicate;
};

class coroutine;

/**
 * @brief The instruction recorded when a coroutine body composes another
 * coroutine directly -- `co_await move_to(obj, target);` -- rather than one
 * of the `wait_seconds`/`wait_frames`/`wait_until` primitives above.
 * `coroutine_manager` drives @c nested to completion (recursively, so
 * composition of arbitrary depth works -- see the class example on
 * `coroutine`) before resuming the awaiting coroutine, exactly as if the
 * nested coroutine's body had been inlined at the `co_await` point.
 */
struct wait_for_coroutine;

/// @brief One yield instruction: what a suspended coroutine is currently
///        waiting on, as recorded by `coroutine::promise_type::
///        await_transform()`.
using yield_instruction = std::variant<wait_frames, wait_seconds, wait_until, wait_for_coroutine>;

/**
 * @brief A cooperatively-scheduled, resumable game-logic routine.
 *
 * `coroutine` is the return type of any C++20 coroutine function written
 * against this header -- a function whose body contains `co_await`/
 * `co_return` and whose declared return type is `genie::coroutine`. Such a
 * function runs synchronously up to its first suspension point when
 * started (`coroutine_manager::start()`), then resumes exactly where it
 * left off on a later `coroutine_manager::tick()` once its pending
 * `yield_instruction` is satisfied -- entirely on the calling thread, no OS
 * thread or fiber stack involved. (A C++20 coroutine is "stackless": its
 * local variables live in a heap-allocated coroutine frame rather than a
 * call stack, so suspending costs nothing more than returning from
 * `std::coroutine_handle::resume()`.)
 *
 * This is genie's answer to Unity's `IEnumerator` coroutines: multi-frame
 * game logic -- move somewhere, then play an animation, then wait for a
 * condition -- reads as one straight-line function instead of a hand-rolled
 * per-object state machine.
 *
 * ```cpp
 * coroutine move_to(pose_component& pose, vec2 target, float speed) {
 *   while (distance(pose.position(), target) > 0.01f) {
 *     pose.step_toward(target, speed * coroutine_manager::last_dt());
 *     co_await wait_frames(1); // resume next tick, after moving one step
 *   }
 * }
 *
 * coroutine attack_sequence(object& obj, vec2 target) {
 *   auto* pose = static_cast<pose_component*>(obj.find_component("PoseComponent"_key));
 *   co_await move_to(*pose, target, 4.0f);        // nested coroutine, awaited directly
 *   auto* anim = static_cast<animated_sprite_component*>(obj.find_component("AnimatedSpriteComponent"_key));
 *   anim->as<std::string>("animation"_key) = "attack";
 *   co_await wait_seconds(0.5f);                  // let the animation play out
 * }
 * ```
 *
 * A `coroutine` is move-only: exactly one owner (the `coroutine_manager`'s
 * running-list entry, or -- while composed -- the awaiting outer
 * coroutine's `wait_for_coroutine` instruction) is responsible for driving
 * it. Destroying an owning `coroutine` before it completes destroys its
 * underlying `std::coroutine_handle` (and, transitively, any nested
 * `coroutine` it was itself awaiting) -- the same "cancel by dropping"
 * semantics `coroutine_manager::stop()` relies on.
 */
class coroutine {
 public:
  struct promise_type;
  using handle_type = std::coroutine_handle<promise_type>;

  coroutine() = default;
  explicit coroutine(handle_type handle) : handle_(handle) {}

  coroutine(coroutine&& other) noexcept : handle_(other.handle_) {
    other.handle_ = nullptr;
  }
  coroutine& operator=(coroutine&& other) noexcept {
    if (this != &other) {
      if (handle_)
        handle_.destroy();
      handle_ = other.handle_;
      other.handle_ = nullptr;
    }
    return *this;
  }

  coroutine(const coroutine&) = delete;
  coroutine& operator=(const coroutine&) = delete;

  ~coroutine() {
    if (handle_)
      handle_.destroy();
  }

  /// @brief True once the underlying coroutine function has run to
  ///        `co_return` (or thrown), or this `coroutine` is empty (never
  ///        holds a frame to drive).
  bool done() const {
    return !handle_ || handle_.done();
  }

  /// @brief True for a default-constructed or moved-from coroutine -- holds
  ///        no underlying coroutine frame.
  bool empty() const {
    return handle_ == nullptr;
  }

 private:
  friend class coroutine_manager;

  handle_type handle_;

  /**
   * @brief Resume execution from wherever it last suspended, running
   * synchronously up to the next suspension point or `co_return`. Only
   * `coroutine_manager` calls this -- application code starts and stops
   * coroutines through `coroutine_manager`, never by resuming a handle
   * directly.
   * @throws Whatever exception the coroutine body threw, rethrown here
   *         once the frame has finished (see `promise_type::
   *         unhandled_exception()`).
   */
  void resume_step();

  /// @brief The `yield_instruction` this coroutine is currently suspended
  ///        on. Only meaningful when `!done()`.
  yield_instruction& pending_instruction();
};

/// @see wait_for_coroutine's forward-declared doc comment above.
struct wait_for_coroutine {
  coroutine nested;
  bool started_ = false; // Internal bookkeeping, mutated by coroutine_manager.
};

/**
 * @brief `coroutine`'s promise type -- the C++20 coroutine machinery hook
 * that wires `co_await`/`co_return` in a `coroutine`-returning function
 * body to this header's suspension model.
 */
struct coroutine::promise_type {
  yield_instruction pending{wait_frames{1}};
  std::exception_ptr exception;

  coroutine get_return_object() {
    return coroutine{handle_type::from_promise(*this)};
  }

  // Never run any of the body until the first explicit resume_step() call
  // (from coroutine_manager::start()) -- constructing/returning a
  // `coroutine` must not itself execute game logic.
  std::suspend_always initial_suspend() noexcept {
    return {};
  }

  // Leave the frame suspended (not destroyed) at co_return/an unhandled
  // exception, so coroutine::done() can still be queried afterward. The
  // frame is destroyed deterministically by coroutine's own destructor, not
  // implicitly here.
  std::suspend_always final_suspend() noexcept {
    return {};
  }

  void return_void() noexcept {}
  void unhandled_exception() {
    exception = std::current_exception();
  }

  // co_await wait_seconds{...} / wait_frames{...} / wait_until{...}:
  // record the instruction and always suspend -- coroutine_manager decides
  // when the condition is satisfied and calls resume_step() again.
  std::suspend_always await_transform(wait_seconds w) {
    pending = w;
    return {};
  }
  std::suspend_always await_transform(wait_frames w) {
    pending = w;
    return {};
  }
  std::suspend_always await_transform(wait_until w) {
    pending = std::move(w);
    return {};
  }

  // co_await some_other_coroutine_function(...): compose -- suspend this
  // coroutine until the nested one runs to completion.
  std::suspend_always await_transform(coroutine sub) {
    pending = wait_for_coroutine{std::move(sub)};
    return {};
  }
};

inline void coroutine::resume_step() {
  if (!handle_ || handle_.done())
    return;
  handle_.resume();
  if (handle_.done() && handle_.promise().exception)
    std::rethrow_exception(handle_.promise().exception);
}

inline yield_instruction& coroutine::pending_instruction() {
  return handle_.promise().pending;
}

} // namespace bdg::genie
