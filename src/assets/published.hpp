// MIT License © 2026 Binary Dice Games
/**
 * @file published.hpp
 * @brief A value that is replaced as a whole while others read it.
 */
#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <utility>
#include <vector>

namespace bdg::genie {

/**
 * @brief The loaded content of an asset (spec/66 AST-3): immutable once
 *        published, so a reader needs no lock and never sees half a reload.
 *
 * Reading is one atomic load. References into a replaced value stay valid for
 * `kGrace`, far longer than the frame a reader may keep them.
 *
 * `set()` calls must not overlap each other (an asset's `write_lock()`).
 */
template <typename T>
class published {
 public:
  static constexpr std::chrono::seconds kGrace{5};

  published() : now_(std::make_unique<const T>()), current_(now_.get()) {}

  const T& operator*() const {
    return *current_.load(std::memory_order_acquire);
  }
  const T* operator->() const {
    return current_.load(std::memory_order_acquire);
  }

  /// @brief Replace the value.
  void set(T value) {
    const auto time = std::chrono::steady_clock::now();
    std::erase_if(retired_, [&](const auto& r) { return time - r.first > kGrace; });
    auto next = std::make_unique<const T>(std::move(value));
    current_.store(next.get(), std::memory_order_release);
    retired_.emplace_back(time, std::exchange(now_, std::move(next)));
  }

 private:
  std::unique_ptr<const T> now_;
  std::atomic<const T*> current_;
  std::vector<std::pair<std::chrono::steady_clock::time_point, std::unique_ptr<const T>>> retired_;
};

} // namespace bdg::genie
