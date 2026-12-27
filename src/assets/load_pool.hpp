// MIT License © 2026 Binary Dice Games
/**
 * @file load_pool.hpp
 * @brief The threads asset loads run on (spec/66 AST-4).
 */
#pragma once

#include "src/bison/bison_sync.hpp"

#include <deque>
#include <functional>
#include <thread>
#include <vector>

namespace bdg::genie {

/**
 * @brief A fixed number of workers and one finisher thread.
 *
 * A job runs on a worker and returns what has to happen afterwards, which runs
 * on the finisher, one at a time and in the order the jobs ended. A worker
 * never runs the second half, so a finisher that waits for a lock (the
 * session's) cannot stop further jobs: whoever holds that lock may wait for
 * them.
 *
 * Threads start with the first job. The destructor runs every job and finisher
 * already submitted, then joins.
 */
class load_pool {
 public:
  using finisher = std::function<void()>;
  using job = std::function<finisher()>;

  /// @param workers  Worker threads; 0 picks one per hardware thread, 2 to 8.
  explicit load_pool(unsigned workers = 0);
  ~load_pool();

  load_pool(const load_pool&) = delete;
  load_pool& operator=(const load_pool&) = delete;

  /// @brief Queue @p work. It must not throw, and neither must its finisher.
  void submit(job work);

  unsigned worker_count() const {
    return worker_count_;
  }

 private:
  void work();
  void finish();

  struct queues {
    std::deque<job> jobs;
    std::deque<finisher> finishers;
    unsigned working = 0; ///< workers that have not left work()
    bool stopping = false;
  };

  const unsigned worker_count_;
  bison::synchronized<queues> queues_;
  /// Touched by submit() under `queues_`'s lock, and by the destructor.
  std::vector<std::thread> workers_;
  std::thread finisher_thread_;
};

} // namespace bdg::genie
