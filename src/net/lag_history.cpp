// MIT License © 2026 Binary Dice Games
/// @file lag_history.cpp
#include "src/net/lag_history.hpp"

namespace bdg::genie {

void lag_history::record(uint32_t id, int64_t time_ms, vec2 position) {
  auto& q = samples_[id];
  if (!q.empty() && q.back().time >= time_ms)
    q.back().position = position;
  else
    q.push_back({time_ms, position});
  // Keep one sample older than the window, to blend from.
  while (q.size() > 1 && q[1].time <= time_ms - kKeepMs)
    q.pop_front();
}

std::optional<vec2> lag_history::at(uint32_t id, int64_t time_ms) const {
  auto it = samples_.find(id);
  if (it == samples_.end() || it->second.empty())
    return std::nullopt;
  const auto& q = it->second;
  if (time_ms <= q.front().time)
    return q.front().position;
  for (size_t i = 1; i < q.size(); ++i) {
    if (q[i].time < time_ms)
      continue;
    const sample& a = q[i - 1];
    const sample& b = q[i];
    const float k = static_cast<float>(time_ms - a.time) / static_cast<float>(b.time - a.time);
    return vec2{a.position.x + (b.position.x - a.position.x) * k, a.position.y + (b.position.y - a.position.y) * k};
  }
  return q.back().position;
}

} // namespace bdg::genie
