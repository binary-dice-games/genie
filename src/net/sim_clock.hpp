// MIT License © 2026 Binary Dice Games
/**
 * @file sim_clock.hpp
 * @brief Fixed-rate step counter for predicted simulations
 *        (spec/46_network_prediction/DESIGN.md section 3.3).
 */
#pragma once

#include <algorithm>
#include <cstdint>

namespace bdg::genie {

/**
 * @brief Turns variable frame times into a whole number of fixed steps.
 *
 * Time left over is carried to the next frame. A frame never yields more than
 * `kMaxSteps` steps; the excess is dropped so a stall does not snowball.
 */
class sim_clock {
 public:
  static constexpr int kMaxSteps = 5;

  explicit sim_clock(float rate = 60.0f) { set_rate(rate); }

  /// @brief Steps per second (values <= 0 fall back to 60).
  void set_rate(float rate) { step_ = rate > 0.0f ? 1.0 / rate : 1.0 / 60.0; }

  /// @brief Seconds per step.
  float step() const { return static_cast<float>(step_); }

  /// @brief Add @p dt seconds (negative is ignored) and return the steps due.
  int advance(double dt) {
    accumulator_ += std::max(0.0, dt);
    // The tolerance absorbs rounding: 3 x 1/180 s must make one 1/60 s step.
    int steps = static_cast<int>(accumulator_ / step_ + 1e-6);
    if (steps > kMaxSteps) {
      accumulator_ = 0.0;
      return kMaxSteps;
    }
    accumulator_ = std::max(0.0, accumulator_ - steps * step_);
    return steps;
  }

  /// @brief Fraction of a step accumulated, in [0, 1) (display interpolation).
  float alpha() const { return static_cast<float>(std::min(accumulator_ / step_, 1.0)); }

  void reset() { accumulator_ = 0.0; }

 private:
  double step_ = 1.0 / 60.0;
  double accumulator_ = 0.0;
};

} // namespace bdg::genie
