// MIT License © 2026 Binary Dice Games
/// @file genie_log.cpp
/// @brief Implementation of the process-wide engine log.

#include "src/logging/genie_log.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <deque>
#include <mutex>
#include <set>

namespace bdg::genie {

namespace {

struct log_store {
  std::mutex mtx;
  std::deque<log_entry> entries;
  std::set<std::string> components;
  std::uint64_t next_seq = 1;
  std::atomic<std::uint64_t> last_seq{0};
};

log_store& store() {
  static log_store s;
  return s;
}

std::string lowercase(std::string_view s) {
  std::string out(s);
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return out;
}

} // namespace

namespace {
std::atomic<int> g_echo_level{static_cast<int>(log_level::warning)};
} // namespace

void set_log_echo_level(log_level level) {
  g_echo_level.store(static_cast<int>(level), std::memory_order_relaxed);
}

std::optional<log_level> parse_log_level(std::string_view name) {
  for (log_level l : {log_level::debug, log_level::info, log_level::warning, log_level::error})
    if (name == log_level_name(l))
      return l;
  return std::nullopt;
}

const char* log_level_name(log_level level) {
  switch (level) {
  case log_level::debug:
    return "debug";
  case log_level::info:
    return "info";
  case log_level::warning:
    return "warning";
  case log_level::error:
    return "error";
  }
  return "info";
}

void log_write(log_level level, std::string_view component,
               std::string_view message) {
  try {
    log_entry entry;
    entry.time_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch())
                        .count();
    entry.level = level;
    entry.component = std::string{component};
    entry.message = std::string{message};
    {
      auto& s = store();
      std::lock_guard<std::mutex> lock{s.mtx};
      entry.seq = s.next_seq++;
      s.components.insert(entry.component);
      s.entries.push_back(entry);
      while (s.entries.size() > kLogCapacity)
        s.entries.pop_front();
      s.last_seq.store(entry.seq, std::memory_order_release);
    }
    if (static_cast<int>(level) >= g_echo_level.load(std::memory_order_relaxed))
      std::fprintf(stderr, "[genie] %s [%s] %s\n", log_level_name(level),
                   entry.component.c_str(), entry.message.c_str());
  } catch (...) {
    // Logging must never take the engine down.
  }
}

std::uint64_t log_sequence() {
  return store().last_seq.load(std::memory_order_acquire);
}

std::vector<log_entry> log_snapshot(const log_filter& filter,
                                    std::size_t limit) {
  const std::string needle = lowercase(filter.text);
  std::vector<log_entry> out;
  auto& s = store();
  std::lock_guard<std::mutex> lock{s.mtx};
  // Newest first so the limit keeps the newest entries; reversed below.
  for (auto it = s.entries.rbegin(); it != s.entries.rend(); ++it) {
    if (out.size() >= limit)
      break;
    if (it->level < filter.min_level)
      continue;
    if (!filter.component.empty() && it->component != filter.component)
      continue;
    if (!needle.empty() && lowercase(it->message).find(needle) ==
                               std::string::npos)
      continue;
    out.push_back(*it);
  }
  std::reverse(out.begin(), out.end());
  return out;
}

std::vector<std::string> log_components() {
  auto& s = store();
  std::lock_guard<std::mutex> lock{s.mtx};
  return {s.components.begin(), s.components.end()};
}

void log_clear() {
  auto& s = store();
  std::lock_guard<std::mutex> lock{s.mtx};
  s.entries.clear();
  // Bump the sequence so pollers see the change.
  s.last_seq.store(s.next_seq++, std::memory_order_release);
}

} // namespace bdg::genie
