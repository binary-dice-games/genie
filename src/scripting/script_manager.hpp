// MIT License © 2026 Binary Dice Games
/**
 * @file script_manager.hpp
 * @brief genie::script_manager -- per-session driver of game scripts,
 *        registered as "__GenieScriptManager" in the "genie" bison namespace
 *        (spec/23_scripting/DESIGN.md section 8).
 */
#pragma once

#include "src/config/game_time.hpp"
#include "src/scripting/script_runtime.hpp"

#include "src/bison/bison_object.hpp"

#include <chrono>
#include <memory>

namespace bdg::genie {

class script_manager;
using script_manager_ptr = std::shared_ptr<script_manager>;

/**
 * @brief Session singleton that runs every `ScriptComponent` slot's script.
 *
 * Reachable as `genie::context::script_manager`. Ticked by
 * `update_session()` only while the simulation runs (play mode): `tick()`
 * right after input (on_start/on_tick), `late_tick()` after every scene
 * manager (on_late_tick, messages, deferred destroy/load). `clear()` runs
 * when the editor returns to edit mode.
 *
 * The VM is created lazily, the first time a scene contains a
 * `ScriptComponent`, so sessions without scripts use no VM slot
 * (DESIGN 10).
 *
 * Bison methods (callable over RMI and the MCP server):
 * `status`, `reload`, `send_message`, `call_script`, `get_script_state`,
 * `param_schema`. Calls that would run script code are queued to the next
 * tick, so they never enter the VM from an RMI thread.
 */
class script_manager : public bison::dynamic {
 public:
  /// @brief Create a manager over @p services with @p limits.
  static script_manager_ptr instantiate(
      script_services services,
      script_limits limits = script_limits::from_config());

  /// @brief bison factory/prototype constructor; prefer instantiate().
  explicit script_manager(bison::dynamic&& base);

  /// @brief Supply services after construction (bison factory path).
  void configure(script_services services, script_limits limits);

  /// @brief on_start/on_tick, using wall-clock dt (clamped).
  void tick();
  /// @brief on_late_tick, messages and deferred operations.
  void late_tick();
  /// @brief Deterministic test step: tick(dt) then late_tick(dt).
  void debug_step(float dt_seconds);
  /// @brief tick() with an explicit dt.
  void tick(float dt_seconds);
  /// @brief late_tick() with an explicit dt.
  void late_tick(float dt_seconds);
  /// @brief Destroy every script instance (editor Stop).
  void clear();
  /// @brief Restart the frame clock (play-mode pause/step, like the other
  /// managers).
  void reset_clock(float preroll_seconds = 0.0f);
  /// @brief The session's game time scale (spec/44_game_ui section 9.5):
  ///        frame deltas are multiplied by it. Null = real time.
  void set_game_time(game_time_ptr time) { game_time_ = std::move(time); }

#if GENIE_ENABLE_SCRIPT_DEBUGGER
  /// @brief True once after the script debugger held the VM paused during
  ///        a tick (spec/58_script_debugger section 4.2): the caller restarts
  ///        the other managers' clocks so the pause is not simulated.
  bool take_debugger_pause();
#endif
  /// @brief Wall-clock dt of the last tick() before time scaling.
  float last_unscaled_dt() const {
    return last_unscaled_dt_;
  }

  ~script_manager() override;

  /// @brief The live runtime (never null after configure()).
  script_runtime* runtime() {
    return runtime_.get();
  }

 private:
  game_time_ptr game_time_; ///< set_game_time()
  std::unique_ptr<script_runtime> runtime_;
  std::chrono::steady_clock::time_point last_tick_{};
  bool clock_started_ = false;
  float preroll_ = -1.0f;
  float last_dt_ = 0.0f;
  float last_unscaled_dt_ = 0.0f;
#if GENIE_ENABLE_SCRIPT_DEBUGGER
  void note_debugger_pause();
  int debug_thread_id_ = 0; ///< script_debug_service session
  bool debugger_paused_ = false;
#endif
};

/// @brief Register `script_manager` as `"__GenieScriptManager"`.
void register_script_manager();

} // namespace bdg::genie
