// MIT License © 2026 Binary Dice Games
/**
 * @file browser_output.hpp
 * @brief Sends the mix to the speakers in the browser build, without the
 *        page's main thread (spec/10_audio/DESIGN.md, "Browser build").
 */
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <thread>

namespace bdg::genie {

/**
 * @brief Stereo frames from the mixing thread to the AudioWorklet, which
 *        reads this struct as raw memory: keep its layout in step with the
 *        script in browser_output.cpp. The counters only grow and wrap.
 */
struct output_ring {
  static constexpr std::uint32_t kFrames = 16384; ///< a power of two

  std::atomic<std::uint32_t> written{0}; ///< frames mixed
  std::atomic<std::uint32_t> played{0}; ///< frames taken by the worklet
  std::atomic<std::uint32_t> missed{0}; ///< times the worklet found too few
  std::atomic<std::uint32_t> closed{0}; ///< 1: the worklet ends
  float samples[kFrames * 2] = {};
};
static_assert(offsetof(output_ring, samples) == 16);

/// @brief Decides how many frames to mix ahead: a short delay at first, a
///        longer one on a device that could not keep up with it.
class output_pacer {
 public:
  explicit output_pacer(std::uint32_t sample_rate)
      : step_(sample_rate / 40), target_(2 * step_), limit_(std::min(sample_rate / 5, output_ring::kFrames)) {}

  /// @brief Frames to mix now, given the ring's counters.
  std::uint32_t due(std::uint32_t written, std::uint32_t played, std::uint32_t missed) {
    if (missed != missed_) {
      missed_ = missed;
      target_ = std::min(target_ + step_, limit_);
    }
    const std::uint32_t ahead = written - played;
    return ahead < target_ ? target_ - ahead : 0;
  }

 private:
  std::uint32_t step_; ///< 25 ms
  std::uint32_t target_; ///< 50 ms at first
  std::uint32_t limit_; ///< 200 ms
  std::uint32_t missed_ = 0;
};

/// @brief A Web Audio output fed by a thread of its own.
class browser_output {
 public:
  /// Fills @p frames interleaved stereo frames; called on the mixing thread.
  using mix_function = std::function<void(float* out, std::uint32_t frames)>;

  /// @brief Opens an output, silent until start().
  /// @return Null where there is none: outside the browser build, or without
  ///         Web Audio's worklets.
  static std::unique_ptr<browser_output> open();

  /// @brief Stops the thread and closes the output.
  ~browser_output();

  std::uint32_t sample_rate() const {
    return sample_rate_;
  }

  /// @brief Starts calling @p mix. Call once.
  void start(mix_function mix);

 private:
  browser_output() = default;
  void run();

  output_ring* ring_ = nullptr; ///< never freed: the worklet may still read it
  int id_ = 0;
  std::uint32_t sample_rate_ = 0;
  mix_function mix_;
  std::atomic<bool> stop_{false};
  std::thread thread_;
};

} // namespace bdg::genie
