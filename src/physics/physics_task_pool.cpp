// MIT License © 2026 Binary Dice Games
/**
 * @file physics_task_pool.cpp
 * @brief genie::physics_task_pool implementation.
 */
#include "src/physics/physics_task_pool.hpp"

namespace bdg::genie {

physics_task_pool::physics_task_pool(std::size_t threads) {
  threads_.reserve(threads);
  for (std::size_t i = 0; i < threads; ++i)
    threads_.emplace_back([this] { worker_main(); });
}

physics_task_pool::~physics_task_pool() {
  {
    std::lock_guard lock(mtx_);
    stop_ = true;
  }
  work_.notify_all();
  for (std::thread& t : threads_)
    t.join();
}

void* physics_task_pool::enqueue(task_fn fn, void* context) {
  auto* t = new task{fn, context, false};
  {
    std::lock_guard lock(mtx_);
    queue_.push_back(t);
  }
  work_.notify_one();
  return t;
}

void physics_task_pool::finish(void* handle) {
  auto* target = static_cast<task*>(handle);
  std::unique_lock lock(mtx_);
  while (!target->done) {
    if (!queue_.empty()) {
      // Help instead of idling: the target may be queued behind others, or
      // be a Box2D task that waits for one still queued.
      task* t = queue_.front();
      queue_.pop_front();
      run(t, lock);
      continue;
    }
    done_.wait(lock);
  }
  lock.unlock();
  delete target;
}

void physics_task_pool::run(task* t, std::unique_lock<std::mutex>& lock) {
  lock.unlock();
  t->fn(t->context);
  lock.lock();
  t->done = true;
  done_.notify_all();
}

void physics_task_pool::worker_main() {
  std::unique_lock lock(mtx_);
  while (true) {
    work_.wait(lock, [this] { return stop_ || !queue_.empty(); });
    if (stop_)
      return;
    task* t = queue_.front();
    queue_.pop_front();
    run(t, lock);
  }
}

} // namespace bdg::genie
