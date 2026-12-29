// MIT License © 2026 Binary Dice Games
/**
 * @file memory_report.hpp
 * @brief Who holds the process's system and GPU memory, for the performance
 *        panel's usage bars (spec/38_performance_panel/DESIGN.md section 8).
 *        No dependency on other engine code.
 */
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace bdg::genie::perf {

enum class memory_domain { system, gpu };

/// @brief In the order the bars show them; `other` stays last.
enum class memory_category { textures, fonts, render_targets, geometry, audio, video, scripts, other };
inline constexpr size_t kMemoryCategories = 8;

const char* memory_category_label(memory_category category);

/// @brief One consumer: an asset, a buffer or a subsystem.
struct memory_item {
  memory_domain domain = memory_domain::system;
  memory_category category = memory_category::other;
  std::string name;
  std::string detail; ///< Size in pixels, count, ... May be empty.
  uint64_t bytes = 0;
};

struct memory_summary {
  std::array<uint64_t, kMemoryCategories> bytes{};
  uint64_t total = 0;
};

/// @brief Bytes per category of @p domain.
memory_summary summarize_memory(const std::vector<memory_item>& items, memory_domain domain);

/// @brief The items of one bar segment, largest first (ties by name).
std::vector<memory_item> memory_items_of(
    const std::vector<memory_item>& items, memory_domain domain, memory_category category);

/// @brief `"512 B"`, `"1.5 KB"`, `"12.0 MB"`, `"1.25 GB"`.
std::string format_bytes(uint64_t bytes);

/**
 * Process-wide hand-over from the render thread, which owns the GPU resources,
 * to the panel. The renderer publishes only while someone holds a reference.
 * Thread-safe.
 */
class memory_monitor {
 public:
  using clock = std::chrono::steady_clock;
  static constexpr std::chrono::milliseconds kPublishInterval{500};

  static memory_monitor& instance();

  void acquire();
  /// @brief Dropping the last reference forgets the published items.
  void release();
  bool wanted() const { return users_.load(std::memory_order_relaxed) > 0; }

  /// @brief True when wanted and nothing was published for kPublishInterval.
  bool due(clock::time_point now = clock::now()) const;
  /// @brief Replace the published items.
  void publish(std::vector<memory_item> items, clock::time_point now = clock::now());
  std::vector<memory_item> published() const;

  /// @brief Say what an otherwise anonymous resource (@p handle) holds.
  void label(const void* handle, memory_category category, std::string name);
  /// @brief Drop @p handle's label: call when the resource is destroyed (a
  ///        later resource can get the same handle). No-op when unlabelled.
  void forget(const void* handle);
  /// @brief The label of @p handle, or {other, ""}.
  std::pair<memory_category, std::string> label_of(const void* handle) const;

 private:
  std::atomic<int> users_{0};
  mutable std::mutex mtx_;
  std::vector<memory_item> items_;
  clock::time_point published_at_{};
  std::unordered_map<const void*, std::pair<memory_category, std::string>> labels_;
};

} // namespace bdg::genie::perf
