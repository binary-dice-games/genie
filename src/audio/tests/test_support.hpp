// MIT License © 2026 Binary Dice Games
/**
 * @file test_support.hpp
 * @brief Shared test-only helpers for `src/audio/tests/`: a process-unique
 *        `wish::context` id and a bounded wait for an asset to finish
 *        loading.
 */
#pragma once

#include "src/assets/asset.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace bdg::genie::audio_test {

/**
 * @brief A `wish::context` id that is unique across concurrently running
 *        test processes, not just within this one.
 *
 * `wish::context` derives its `resource_dir` from its id alone
 * (`<temp>/wish_<id>`) and deletes that directory on destruction. ctest
 * runs every test in its own process, so a plain per-process counter
 * starting at 1 makes parallel tests (`ctest -j`) share -- and delete out
 * from under each other -- the same directory. Mixing in the process id
 * keeps each process's directories disjoint.
 *
 * @return A non-zero id: the low 8 bits count up per call, the rest is the
 *         process id.
 */
inline std::uint32_t unique_session_id() {
#if defined(_WIN32)
  auto pid = static_cast<std::uint32_t>(::_getpid());
#else
  auto pid = static_cast<std::uint32_t>(::getpid());
#endif
  static std::atomic<std::uint32_t> counter{0};
  std::uint32_t seq = (counter.fetch_add(1) % 0xFFu) + 1u; // 1..255, never 0
  return (pid << 8) | seq;
}

/**
 * @brief Poll @p a until its `state()` is `"loaded"_key`, for at most
 *        @p timeout.
 *
 * `asset_manager::load()` returns immediately and loads on a background
 * worker; use this before asserting on anything that depends on a loaded
 * asset.
 *
 * @return Success once loaded; failure (with the last observed state) if
 *         @p a is null, its load failed, or @p timeout elapsed first.
 */
inline ::testing::AssertionResult wait_until_loaded(
    const asset_ptr& a, std::chrono::milliseconds timeout = std::chrono::seconds(5)) {
  if (!a)
    return ::testing::AssertionFailure() << "asset is null";
  auto deadline = std::chrono::steady_clock::now() + timeout;
  while (true) {
    auto state = a->state();
    if (state.id == bison::key_t{"loaded"}.id)
      return ::testing::AssertionSuccess();
    if (state.id == bison::key_t{"failed"}.id)
      return ::testing::AssertionFailure() << "asset failed to load";
    if (std::chrono::steady_clock::now() >= deadline)
      return ::testing::AssertionFailure() << "asset still not loaded after " << timeout.count() << " ms";
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
}

} // namespace bdg::genie::audio_test
