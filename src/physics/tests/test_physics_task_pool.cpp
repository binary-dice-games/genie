// MIT License © 2026 Binary Dice Games
// genie::physics_task_pool (spec/59_main_loop_performance/DESIGN.md
// section 4.3): the threads Box2D's task callbacks run on.
#include <gtest/gtest.h>

#include "src/physics/physics_task_pool.hpp"

#include <atomic>
#include <thread>
#include <vector>

using bdg::genie::physics_task_pool;

namespace {

void count_one(void* context) {
  static_cast<std::atomic<int>*>(context)->fetch_add(1);
}

} // namespace

TEST(PhysicsTaskPool, WithoutThreadsFinishRunsTheTaskAndThoseBeforeIt) {
  physics_task_pool pool(0);
  std::atomic<int> count{0};
  void* first = pool.enqueue(count_one, &count);
  void* second = pool.enqueue(count_one, &count);
  pool.finish(second); // runs the queue in order up to and including it
  EXPECT_EQ(count.load(), 2);
  pool.finish(first); // already done
  EXPECT_EQ(count.load(), 2);
  EXPECT_EQ(pool.thread_count(), 0u);
}

TEST(PhysicsTaskPool, EveryTaskRunsOnceWhicheverOrderTheyAreFinished) {
  physics_task_pool pool(3);
  std::atomic<int> count{0};
  for (int round = 0; round < 50; ++round) {
    std::vector<void*> handles;
    for (int i = 0; i < 20; ++i)
      handles.push_back(pool.enqueue(count_one, &count));
    for (auto it = handles.rbegin(); it != handles.rend(); ++it)
      pool.finish(*it);
    ASSERT_EQ(count.load(), (round + 1) * 20);
  }
}

TEST(PhysicsTaskPool, TasksRunConcurrentlyOnThePoolThreads) {
  // Two tasks that each wait for the other can only finish together if
  // they run at the same time: on a pool thread and the finishing thread.
  physics_task_pool pool(1);
  std::atomic<int> arrived{0};
  const auto meet = [](void* context) {
    auto* a = static_cast<std::atomic<int>*>(context);
    a->fetch_add(1);
    while (a->load() < 2)
      std::this_thread::yield();
  };
  void* first = pool.enqueue(meet, &arrived);
  void* second = pool.enqueue(meet, &arrived);
  pool.finish(first);
  pool.finish(second);
  EXPECT_EQ(arrived.load(), 2);
}
