// MIT License © 2026 Binary Dice Games
/**
 * @file physics_task_pool.hpp
 * @brief genie::physics_task_pool -- the worker threads a physics_manager
 *        lends to Box2D's task callbacks
 *        (spec/59_main_loop_performance/DESIGN.md section 4.3).
 */
#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace bdg::genie {

/**
 * @brief A small FIFO thread pool shaped like Box2D's task interface:
 * `enqueue()` queues a callback and returns a handle, `finish()` waits for
 * it. The waiting thread runs queued tasks itself meanwhile, so a pool with
 * fewer threads than tasks (even none) always makes progress.
 *
 * Shared by every world of one physics_manager: worlds step one at a time
 * on the main thread, so their tasks never interleave. Thread-safe.
 */
class physics_task_pool {
 public:
  using task_fn = void (*)(void* context);

  /// @brief Starts @p threads worker threads (0: every task runs on the
  ///        thread that calls `finish()`).
  explicit physics_task_pool(std::size_t threads);

  /// @brief Stops and joins the threads. Every enqueued task must have been
  ///        finished.
  ~physics_task_pool();

  physics_task_pool(const physics_task_pool&) = delete;
  physics_task_pool& operator=(const physics_task_pool&) = delete;

  /// @brief Queues @p fn(@p context).
  /// @return The handle `finish()` takes; never null.
  void* enqueue(task_fn fn, void* context);

  /// @brief Blocks until the task @p handle has run, running queued tasks on
  ///        this thread meanwhile, then frees the handle.
  void finish(void* handle);

  std::size_t thread_count() const { return threads_.size(); }

 private:
  struct task {
    task_fn fn = nullptr;
    void* context = nullptr;
    bool done = false;
  };

  /// Runs @p t without the lock and marks it done. Called with @p lock held.
  void run(task* t, std::unique_lock<std::mutex>& lock);
  void worker_main();

  std::mutex mtx_;
  std::condition_variable work_, done_;
  std::deque<task*> queue_;
  bool stop_ = false;
  std::vector<std::thread> threads_;
};

} // namespace bdg::genie
