// MIT License © 2026 Binary Dice Games
/// @file memory_report.cpp
#include "src/perf/memory_report.hpp"

#include <algorithm>
#include <cstdio>

namespace bdg::genie::perf {

const char* memory_category_label(memory_category category) {
  static constexpr const char* kLabels[] = {
      "Textures", "Fonts", "Render targets", "Geometry", "Audio", "Video", "Scripts", "Other"};
  static_assert(std::size(kLabels) == kMemoryCategories);
  return kLabels[static_cast<size_t>(category)];
}

memory_summary summarize_memory(const std::vector<memory_item>& items, memory_domain domain) {
  memory_summary s;
  for (const memory_item& item : items) {
    if (item.domain != domain)
      continue;
    s.bytes[static_cast<size_t>(item.category)] += item.bytes;
    s.total += item.bytes;
  }
  return s;
}

std::vector<memory_item> memory_items_of(
    const std::vector<memory_item>& items, memory_domain domain, memory_category category) {
  std::vector<memory_item> result;
  for (const memory_item& item : items)
    if (item.domain == domain && item.category == category)
      result.push_back(item);
  std::sort(result.begin(), result.end(), [](const memory_item& a, const memory_item& b) {
    return a.bytes != b.bytes ? a.bytes > b.bytes : a.name < b.name;
  });
  return result;
}

std::string format_bytes(uint64_t bytes) {
  char buf[32];
  const double v = static_cast<double>(bytes);
  if (bytes < 1024)
    std::snprintf(buf, sizeof(buf), "%u B", static_cast<unsigned>(bytes));
  else if (bytes < (1ull << 20))
    std::snprintf(buf, sizeof(buf), "%.1f KB", v / 1024.0);
  else if (bytes < (1ull << 30))
    std::snprintf(buf, sizeof(buf), "%.1f MB", v / (1ull << 20));
  else
    std::snprintf(buf, sizeof(buf), "%.2f GB", v / (1ull << 30));
  return buf;
}

memory_monitor& memory_monitor::instance() {
  static memory_monitor monitor;
  return monitor;
}

void memory_monitor::acquire() {
  users_.fetch_add(1, std::memory_order_relaxed);
}

void memory_monitor::release() {
  if (users_.fetch_sub(1, std::memory_order_relaxed) != 1)
    return;
  std::lock_guard<std::mutex> lock(mtx_);
  items_.clear();
  published_at_ = {};
}

bool memory_monitor::due(clock::time_point now) const {
  if (!wanted())
    return false;
  std::lock_guard<std::mutex> lock(mtx_);
  return published_at_ == clock::time_point{} || now - published_at_ >= kPublishInterval;
}

void memory_monitor::publish(std::vector<memory_item> items, clock::time_point now) {
  std::lock_guard<std::mutex> lock(mtx_);
  items_ = std::move(items);
  published_at_ = now;
}

std::vector<memory_item> memory_monitor::published() const {
  std::lock_guard<std::mutex> lock(mtx_);
  return items_;
}

void memory_monitor::label(const void* handle, memory_category category, std::string name) {
  std::lock_guard<std::mutex> lock(mtx_);
  labels_[handle] = {category, std::move(name)};
}

void memory_monitor::forget(const void* handle) {
  std::lock_guard<std::mutex> lock(mtx_);
  labels_.erase(handle);
}

std::pair<memory_category, std::string> memory_monitor::label_of(const void* handle) const {
  std::lock_guard<std::mutex> lock(mtx_);
  auto it = labels_.find(handle);
  return it != labels_.end() ? it->second : std::pair<memory_category, std::string>{memory_category::other, {}};
}

} // namespace bdg::genie::perf
