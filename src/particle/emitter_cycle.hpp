// MIT License © 2026 Binary Dice Games
/**
 * @file emitter_cycle.hpp
 * @brief genie::emitter_cycle -- when an emitter bursts, emits and is done
 *        (spec/73_particle_shapes/DESIGN.md section 6). Knows no particles.
 */
#pragma once

#include <algorithm>
#include <cmath>

namespace bdg::genie {

/**
 * @brief The cycle of one emitter: a burst at its start, then its spawn rate
 *        for its duration, then the next one or the end.
 */
class emitter_cycle {
 public:
  /// @brief What one time step asks for.
  struct step {
    int bursts = 0; ///< Cycles that started.
    float emit_seconds = 0.0f; ///< How long the spawn rate applied.
    bool ended = false; ///< A one-shot is over.
  };

  bool running() const {
    return running_;
  }

  /// @brief Begins a cycle; the next `advance()` bursts.
  void start() {
    running_ = true;
    burst_due_ = true;
    time_ = 0.0f;
  }
  void stop() {
    running_ = false;
    burst_due_ = false;
  }

  /**
   * @param duration  Seconds a cycle lasts; 0 has no end with @p loop, and
   *        is over after its burst without.
   */
  step advance(float dt, float duration, bool loop) {
    step out;
    if (!running_)
      return out;
    out.bursts = burst_due_ ? 1 : 0;
    burst_due_ = false;
    duration = duration > 0.0f ? duration : 0.0f;
    if (loop) {
      out.emit_seconds = dt;
      if (duration > 0.0f) {
        time_ += dt;
        const float cycles = std::floor(time_ / duration);
        time_ = std::max(0.0f, time_ - cycles * duration);
        out.bursts += static_cast<int>(std::min(cycles, kMaxBursts));
      }
      return out;
    }
    out.emit_seconds = std::clamp(duration - time_, 0.0f, dt);
    time_ += dt;
    if (time_ >= duration) {
      out.ended = true;
      running_ = false;
    }
    return out;
  }

 private:
  /// Of one step: a tiny duration must not stall it.
  static constexpr float kMaxBursts = 100.0f;

  float time_ = 0.0f;
  bool running_ = false;
  bool burst_due_ = false;
};

} // namespace bdg::genie
