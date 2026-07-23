// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/toolchains/thread_pool.hpp"

#include <atomic>
#include <chrono>
#include <thread>

namespace toolchains = bdg::genie::toolchains;

TEST(ThreadPoolTest, RunsEveryEnqueuedTaskExactlyOnce) {
  toolchains::thread_pool pool(4);
  std::atomic<int> counter{0};
  constexpr int kTasks = 200;
  for (int i = 0; i < kTasks; ++i)
    pool.enqueue(
        [&counter] { counter.fetch_add(1, std::memory_order_relaxed); });
  pool.wait_idle();
  EXPECT_EQ(counter.load(), kTasks);
}

TEST(ThreadPoolTest, WaitIdleBlocksUntilTasksActuallyFinish) {
  toolchains::thread_pool pool(2);
  std::atomic<int> counter{0};
  constexpr int kTasks = 20;
  for (int i = 0; i < kTasks; ++i) {
    pool.enqueue([&counter] {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      counter.fetch_add(1, std::memory_order_relaxed);
    });
  }
  pool.wait_idle();
  // wait_idle() must not return before every task has actually run to
  // completion -- not merely been dequeued.
  EXPECT_EQ(counter.load(), kTasks);
}

TEST(ThreadPoolTest, DestructorDrainsQueuedTasksBeforeJoining) {
  std::atomic<int> counter{0};
  constexpr int kTasks = 10;
  {
    toolchains::thread_pool pool(2);
    for (int i = 0; i < kTasks; ++i)
      pool.enqueue(
          [&counter] { counter.fetch_add(1, std::memory_order_relaxed); });
    // No wait_idle() call -- the destructor below must still drain the
    // queue before joining its workers.
  }
  EXPECT_EQ(counter.load(), kTasks);
}

TEST(ThreadPoolTest, SupportsMultipleWaitIdleRounds) {
  toolchains::thread_pool pool(4);
  std::atomic<int> counter{0};
  for (int round = 1; round <= 3; ++round) {
    for (int i = 0; i < 10; ++i)
      pool.enqueue(
          [&counter] { counter.fetch_add(1, std::memory_order_relaxed); });
    pool.wait_idle();
    EXPECT_EQ(counter.load(), round * 10);
  }
}

TEST(ThreadPoolTest, SingleWorkerStillProcessesAllTasks) {
  toolchains::thread_pool pool(1);
  std::atomic<int> counter{0};
  constexpr int kTasks = 25;
  for (int i = 0; i < kTasks; ++i)
    pool.enqueue(
        [&counter] { counter.fetch_add(1, std::memory_order_relaxed); });
  pool.wait_idle();
  EXPECT_EQ(counter.load(), kTasks);
}
