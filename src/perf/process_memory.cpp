// MIT License © 2026 Binary Dice Games
#include "src/perf/process_memory.hpp"

#include <atomic>
#include <chrono>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#define PSAPI_VERSION 2
#include <psapi.h>
#elif defined(__linux__)
#include <fstream>
#include <unistd.h>
#endif

namespace bdg::genie::perf {

namespace {

uint64_t read_resident_bytes() {
#if defined(_WIN32)
  PROCESS_MEMORY_COUNTERS counters{};
  if (K32GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
    return counters.WorkingSetSize;
#elif defined(__linux__)
  std::ifstream statm("/proc/self/statm");
  uint64_t total = 0, resident = 0;
  if (statm >> total >> resident)
    return resident * static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
#endif
  return 0;
}

} // namespace

uint64_t process_memory_bytes() {
  static std::atomic<uint64_t> cached{0};
  static std::atomic<int64_t> next_read_ms{0};
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  if (now >= next_read_ms.load(std::memory_order_relaxed)) {
    next_read_ms.store(now + 500, std::memory_order_relaxed);
    cached.store(read_resident_bytes(), std::memory_order_relaxed);
  }
  return cached.load(std::memory_order_relaxed);
}

} // namespace bdg::genie::perf
