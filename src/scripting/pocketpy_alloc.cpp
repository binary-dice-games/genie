// MIT License © 2026 Binary Dice Games
/// @file pocketpy_alloc.cpp
/// @brief Per-VM heap accounting allocator and watchdog clock for PocketPy
///        (see pocketpy_hooks.h).
#include "src/scripting/pocketpy_hooks.h"
#include "src/scripting/pocketpy_sandbox.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>

namespace {

constexpr int kMaxVms = 16;

/// Block header; 16 bytes keeps the user pointer max_align_t-aligned on
/// every supported platform (including wasm32).
struct alignas(16) block_header {
  std::size_t size;
  std::int32_t vm;
  std::int32_t magic;
};
static_assert(sizeof(block_header) == 16);
constexpr std::int32_t kMagic = 0x67706b61; // "gpka"

std::atomic<int> g_current_vm{0};
std::atomic<std::int64_t> g_clock_epoch_ns{0};

/// genie_pk_sampled_ns() reads the real clock every so many calls.
constexpr unsigned kClockInterval = 256;
unsigned g_clock_calls = 0;        // guarded by script_vm's VM mutex, like the VMs
std::int64_t g_clock_sample_ns = 0;

std::int64_t steady_ns() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
std::atomic<std::int64_t> g_bytes[kMaxVms];
std::atomic<std::int64_t> g_blocks[kMaxVms];
std::atomic<std::int64_t> g_caps[kMaxVms];
std::atomic<int> g_cap_hit[kMaxVms];

int clamp_vm(int index) {
  return (index < 0 || index >= kMaxVms) ? 0 : index;
}

void charge(int vm, std::int64_t delta) {
  std::int64_t now =
      g_bytes[vm].fetch_add(delta, std::memory_order_relaxed) + delta;
  if (delta > 0) {
    std::int64_t cap = g_caps[vm].load(std::memory_order_relaxed);
    if (cap > 0 && now > cap && g_cap_hit[vm].exchange(1) == 0) {
      // Stop the running script at its next bytecode (DESIGN 5.5).
      genie_pk_force_timeout();
    }
  }
}

block_header* header_of(void* user) {
  return reinterpret_cast<block_header*>(
      static_cast<char*>(user) - sizeof(block_header));
}

} // namespace

extern "C" {

void* genie_pk_malloc(size_t size) {
  auto* h =
      static_cast<block_header*>(std::malloc(sizeof(block_header) + size));
  if (h == nullptr) {
    return nullptr;
  }
  int vm = g_current_vm.load(std::memory_order_relaxed);
  h->size = size;
  h->vm = vm;
  h->magic = kMagic;
  g_blocks[vm].fetch_add(1, std::memory_order_relaxed);
  charge(vm, static_cast<std::int64_t>(size));
  return h + 1;
}

void* genie_pk_realloc(void* ptr, size_t size) {
  if (ptr == nullptr) {
    return genie_pk_malloc(size);
  }
  block_header* old = header_of(ptr);
  std::size_t old_size = old->size;
  int vm = old->vm;
  auto* h = static_cast<block_header*>(
      std::realloc(old, sizeof(block_header) + size));
  if (h == nullptr) {
    return nullptr;
  }
  h->size = size;
  charge(
      vm,
      static_cast<std::int64_t>(size) - static_cast<std::int64_t>(old_size));
  return h + 1;
}

void genie_pk_free(void* ptr) {
  if (ptr == nullptr) {
    return;
  }
  block_header* h = header_of(ptr);
  g_blocks[h->vm].fetch_sub(1, std::memory_order_relaxed);
  charge(h->vm, -static_cast<std::int64_t>(h->size));
  h->magic = 0;
  std::free(h);
}

void genie_pk_alloc_set_vm(int index) {
  g_current_vm.store(clamp_vm(index), std::memory_order_relaxed);
}

int64_t genie_pk_alloc_bytes(int index) {
  return g_bytes[clamp_vm(index)].load(std::memory_order_relaxed);
}

int64_t genie_pk_alloc_footprint(int index) {
  return genie_pk_alloc_bytes(index) + g_blocks[clamp_vm(index)].load(std::memory_order_relaxed) *
                                           static_cast<std::int64_t>(sizeof(block_header));
}

void genie_pk_alloc_set_cap(int index, int64_t cap_bytes) {
  index = clamp_vm(index);
  g_caps[index].store(cap_bytes, std::memory_order_relaxed);
  g_cap_hit[index].store(0, std::memory_order_relaxed);
}

int genie_pk_alloc_cap_hit(int index) {
  return g_cap_hit[clamp_vm(index)].load(std::memory_order_relaxed);
}

int64_t genie_pk_sampled_ns(void) {
  if (g_clock_calls++ % kClockInterval == 0)
    g_clock_sample_ns = steady_ns();
  return g_clock_sample_ns;
}

clock_t genie_pk_clock(void) {
  std::int64_t elapsed_ns =
      genie_pk_sampled_ns() - g_clock_epoch_ns.load(std::memory_order_relaxed);
  if (elapsed_ns < 0) {
    elapsed_ns = 0;
  }
  // CLOCKS_PER_SEC units; entries are short, so this never overflows even a
  // 32-bit clock_t (~35 minutes at 1e6 per second).
  auto ticks = static_cast<std::int64_t>(
      static_cast<double>(elapsed_ns) * (CLOCKS_PER_SEC / 1e9));
  return static_cast<clock_t>(ticks + 2);
}

void genie_pk_clock_reset(void) {
  g_clock_calls = 0;
  g_clock_epoch_ns.store(steady_ns(), std::memory_order_relaxed);
}

} // extern "C"
