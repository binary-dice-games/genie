// MIT License © 2026 Binary Dice Games
/// @file thread_pool.cpp
#include "src/toolchains/thread_pool.hpp"

#include <algorithm>
#include <utility>

namespace bdg::genie::toolchains {

thread_pool::thread_pool(size_t worker_count) {
  worker_count = std::max<size_t>(1, worker_count);
  workers_.reserve(worker_count);
  for (size_t i = 0; i < worker_count; ++i)
    workers_.emplace_back([this] { worker_loop(); });
}

thread_pool::~thread_pool() {
  state_.withWLock([](state& s) { s.stop = true; });
  state_.notify_all();
  for (auto& w : workers_)
    w.join();
}

void thread_pool::enqueue(std::function<void()> task) {
  state_.withWLock([&](state& s) {
    s.tasks.push(std::move(task));
    ++s.pending;
  });
  state_.notify_one();
}

void thread_pool::wait_idle() {
  state_.wait([](state& s) { return s.pending == 0; });
}

void thread_pool::worker_loop() {
  for (;;) {
    std::function<void()> task;
    bool stopping = false;

    // The pop happens inside the predicate itself, which `synchronized::wait()`
    // always calls under its own lock -- so "check for a task" and "take it"
    // are one atomic step, with no window for a second thread to steal it
    // between the wait returning and a separate pop.
    state_.wait([&](state& s) {
      if (!s.tasks.empty()) {
        task = std::move(s.tasks.front());
        s.tasks.pop();
        return true;
      }
      // Only stop once the queue is drained -- work queued before shutdown
      // still runs.
      stopping = s.stop;
      return stopping;
    });

    if (!task) {
      if (stopping)
        return;
      continue; // spurious: predicate returned true with no task and no stop
    }

    task();

    bool became_idle = false;
    state_.withWLock([&](state& s) {
      --s.pending;
      became_idle = (s.pending == 0);
    });
    if (became_idle)
      state_.notify_all(); // wake any wait_idle() callers
  }
}

} // namespace bdg::genie::toolchains
