// MIT License © 2026 Binary Dice Games
/**
 * @file thread_pool.hpp
 * @brief genie::toolchains::thread_pool -- fixed-size worker pool used by
 *        `asset_processor` (spec/13_asset_toolchains/DESIGN.md) to bake
 *        multiple stale assets in parallel.
 */
#pragma once

#include "src/bison/bison_sync.hpp"

#include <cstddef>
#include <functional>
#include <queue>
#include <thread>
#include <vector>

namespace bdg::genie::toolchains {

/**
 * @brief Fixed-size pool of worker threads draining a shared task queue.
 *
 * State shared between the calling thread and the workers (the task queue
 * itself, the pending-task count, and the shutdown flag) is held in a
 * `bison::synchronized<thread_pool_state>` rather than a raw
 * `std::mutex`/`std::condition_variable` pair -- `synchronized<T>` makes
 * every read/write of that state go through an explicit `.rlock()`/
 * `.wlock()` (or `wait()`/`withWLock()`), so the lock scope can't be
 * accidentally widened or forgotten the way it can with a bare mutex, and
 * it comes with its own condition variable so no separate one is needed.
 */
class thread_pool {
 public:
  /// @brief Starts @p worker_count worker threads (minimum 1).
  explicit thread_pool(size_t worker_count);

  /// @brief Signals shutdown and joins every worker thread. Any task still
  ///        queued (but not yet started) is still run first -- see
  ///        `worker_loop()`'s wait predicate.
  ~thread_pool();

  thread_pool(const thread_pool&) = delete;
  thread_pool& operator=(const thread_pool&) = delete;

  /// @brief Queues @p task to run on the next available worker.
  void enqueue(std::function<void()> task);

  /// @brief Blocks until every task enqueued so far (including ones queued
  ///        after this call started, as long as they were enqueued before
  ///        this call returns) has finished running.
  void wait_idle();

 private:
  /// @brief Protected by `thread_pool`'s own `bison::synchronized` wrapper
  ///        below -- never accessed outside of `state_`'s lock.
  struct state {
    std::queue<std::function<void()>> tasks;
    size_t pending = 0; // queued + currently executing; 0 == fully idle
    bool stop = false;
  };

  void worker_loop();

  std::vector<std::thread> workers_;
  bison::synchronized<state> state_;
};

} // namespace bdg::genie::toolchains
