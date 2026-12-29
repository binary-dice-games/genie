// MIT License © 2026 Binary Dice Games
/**
 * @file coroutine_manager.hpp
 * @brief genie::coroutine_manager -- per-session driver of every running
 *        genie::coroutine, registered as "__GenieCoroutineManager" in the
 *        "genie" bison namespace.
 */
#pragma once

#include "src/config/game_time.hpp"
#include "src/scripting/coroutine.hpp"

#include "src/bison/bison_object.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <memory>
#include <vector>

namespace bdg::genie {

class coroutine_manager;
using coroutine_manager_ptr = std::shared_ptr<coroutine_manager>;

/// @brief Opaque handle to a coroutine started via `coroutine_manager::
///        start()`, for later `stop()`/`is_running()` calls. `0` is never
///        issued, so a default-constructed `coroutine_id{}` is always
///        "no coroutine".
using coroutine_id = std::uint64_t;

/**
 * @brief Per-session singleton that advances every running `coroutine`
 * (spec/15_coroutines/DESIGN.md).
 *
 * Registered as `"__GenieCoroutineManager"` in the `"genie"` bison
 * namespace. One instance is created per session (mirrors `asset_manager`/
 * `scene_manager`/`event_manager`/.../`animation_manager`) and reachable as
 * `genie::context::coroutine_manager`.
 *
 * **Session-global, not per-scene**, like `input_manager` -- a coroutine is
 * arbitrary game logic, not inherently tied to any one scene. `tick()` is
 * called once per frame by `update_session()` (`src/imgui/genie_ui_renderer.cpp`),
 * after `input_manager::tick()` (so a coroutine reacting to this frame's
 * resolved input sees current state) and before every scene-scoped
 * manager's own `tick()` (so anything a coroutine sets this frame -- e.g. a
 * position via `pose_component::set_position()` -- is already in place for
 * this same frame's physics step) -- mirrors `input_manager`'s own
 * placement rationale exactly.
 *
 * **Cooperative, single-threaded, no OS thread/fiber involved.** Each
 * `tick()` resumes every running coroutine whose pending
 * `yield_instruction` (`coroutine.hpp`) is satisfied, synchronously, one at
 * a time, on the calling thread -- the same thread `update_session()`/
 * `render_viewport_*` already run on. A coroutine body that never yields runs to completion
 * (or loops forever) inside a single `tick()`/`resume_step()` call, exactly
 * like an ordinary function call; game code is expected to `co_await` a
 * `wait_*` instruction inside any loop meant to span multiple frames.
 *
 * **Exceptions propagate, uncaught.** A coroutine body's exception
 * surfaces from whichever `tick()`/`start()`/`debug_step()` call resumed it
 * (`coroutine::resume_step()` rethrows once the frame has finished) --
 * mirrors `physics_manager::call_trigger_method()`/`animation_manager::
 * fire_event()` not catching exceptions from bison method calls either.
 * One misbehaving coroutine can therefore abort the rest of that `tick()`
 * call's iteration; this is an accepted v1 limitation, not a guarantee that
 * every other running coroutine still advances that same frame.
 */
class coroutine_manager : public bison::dynamic {
 public:
  /// @brief Construct a new instance (no RMI methods to register on the
  ///        prototype).
  static coroutine_manager_ptr instantiate();

  /// @brief Construct from a bison base object.
  explicit coroutine_manager(bison::dynamic&& base);

  /**
   * @brief Start @p co running: resume it synchronously, right now, up to
   *        its first suspension point (or completion) -- matching Unity's
   *        `StartCoroutine()`, which likewise runs its argument up to the
   *        first `yield return` before returning -- then, if still
   *        running, track it so future `tick()`/`debug_step()` calls
   *        resume it further.
   *        Started from inside another coroutine, it is first resumed in
   *        the tick after this one.
   * @param co  The coroutine to start (e.g. the result of calling a
   *            `coroutine`-returning function). Ownership moves in.
   * @return An id that can be passed to `stop()`/`is_running()`. The id
   *         remains valid, but `is_running()` returns `false`, once the
   *         coroutine finishes or is stopped.
   * @throws Whatever exception @p co's body throws before its first
   *         suspension point, rethrown here.
   */
  coroutine_id start(coroutine co);

  /// @brief Stop and destroy @p id's coroutine immediately, wherever it
  ///        was suspended (including inside any coroutine it was itself
  ///        `co_await`-ing). A no-op if @p id is unknown or already
  ///        finished. A coroutine that stops itself runs on to its next
  ///        suspension point and is destroyed there.
  void stop(coroutine_id id);

  /// @brief Whether @p id refers to a coroutine that is still running (not
  ///        finished, not stopped).
  bool is_running(coroutine_id id) const;

  /// @brief Number of currently running (not finished/stopped) coroutines.
  ///        Test/introspection hook.
  std::size_t running_count() const {
    return running_.size();
  }

  /**
   * @brief Restarts this manager's frame clock: the next tick() measures its
   *        time step from now minus @p preroll_seconds instead of from the
   *        previous tick(), so time spent paused (editor play mode, spec/
   *        21_editor_ux/DESIGN.md section 11) is not simulated in one jump.
   *        Call from the render thread, like tick().
   */
  void reset_clock(float preroll_seconds = 0.0f);
  /// @brief The session's game time scale (spec/44_game_ui section 9.5):
  ///        frame deltas are multiplied by it. Null = real time.
  void set_game_time(game_time_ptr time) { game_time_ = std::move(time); }

  /**
   * @brief Advance every running coroutine by however much wall-clock time
   *        has elapsed since this manager was last ticked (see the class
   *        doc comment for ordering/threading).
   */
  void tick();

  /// @brief Test-only: advance every running coroutine by exactly
  ///        @p dt_seconds, immediately, bypassing the wall-clock
  ///        accumulator `tick()` otherwise uses -- mirrors
  ///        `animation_manager::debug_step()`/`physics_manager::
  ///        debug_step()`.
  void debug_step(float dt_seconds);

 private:
  game_time_ptr game_time_; ///< set_game_time()
  struct running_entry {
    coroutine_id id = 0;
    coroutine co;
  };

  std::vector<std::shared_ptr<running_entry>> running_;
  running_entry* stepping_ = nullptr; ///< The one step_all() is resuming.
  coroutine_id next_id_ = 1;

  std::chrono::steady_clock::time_point last_tick_;
  bool has_last_tick_ = false;

  void step_all(float dt);

  /// @brief Whether @p co's currently pending `yield_instruction` is
  ///        satisfied and it is ready for its next `resume_step()` this
  ///        tick -- advancing any `wait_seconds`/`wait_frames` bookkeeping
  ///        in the process, and recursively driving (at most one step of)
  ///        any nested `wait_for_coroutine` so composed coroutines make
  ///        progress even while the outer one stays suspended waiting on
  ///        them.
  static bool ready_to_resume(coroutine& co, float dt);
};

/**
 * @brief Register `"__GenieCoroutineManager"` in the `"genie"` bison
 *        namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_coroutine_manager();

} // namespace bdg::genie
