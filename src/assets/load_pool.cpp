// MIT License © 2026 Binary Dice Games
/// @file load_pool.cpp
#include "src/assets/load_pool.hpp"

#include <algorithm>
#include <utility>

namespace bdg::genie {

load_pool::load_pool(unsigned workers)
    : worker_count_(workers ? workers : std::clamp(std::thread::hardware_concurrency(), 2u, 8u)) {}

load_pool::~load_pool() {
  queues_.wlock()->stopping = true;
  queues_.notify_all();
  for (std::thread& worker : workers_)
    worker.join();
  if (finisher_thread_.joinable())
    finisher_thread_.join();
}

void load_pool::submit(job work_item) {
  {
    auto q = queues_.wlock();
    q->jobs.push_back(std::move(work_item));
    if (workers_.empty()) {
      q->working = worker_count_;
      for (unsigned i = 0; i < worker_count_; ++i)
        workers_.emplace_back([this] { work(); });
      finisher_thread_ = std::thread([this] { finish(); });
    }
  }
  // Workers and the finisher wait on the same condition: all of them look.
  queues_.notify_all();
}

void load_pool::work() {
  for (;;) {
    job next;
    queues_.wait([&](queues& q) {
      if (!q.jobs.empty()) {
        next = std::move(q.jobs.front());
        q.jobs.pop_front();
        return true;
      }
      return q.stopping;
    });
    if (!next)
      break; // stopping, and nothing left
    if (finisher after = next()) {
      queues_.wlock()->finishers.push_back(std::move(after));
      queues_.notify_all();
    }
  }
  --queues_.wlock()->working;
  queues_.notify_all();
}

void load_pool::finish() {
  for (;;) {
    finisher next;
    queues_.wait([&](queues& q) {
      if (!q.finishers.empty()) {
        next = std::move(q.finishers.front());
        q.finishers.pop_front();
        return true;
      }
      return q.stopping && q.working == 0;
    });
    if (!next)
      break;
    next();
  }
}

} // namespace bdg::genie
