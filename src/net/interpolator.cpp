// MIT License © 2026 Binary Dice Games
/// @file interpolator.cpp
/// @brief Clock sync and snapshot interpolation
///        (spec/39_networking/DESIGN.md section 11).
#include "src/net/interpolator.hpp"

#include <algorithm>
#include <cmath>

namespace bdg::genie {

namespace {

constexpr float kPi = 3.14159265358979323846f;

float distance(const std::vector<float>& a, const std::vector<float>& b, bool angle) {
  float d2 = 0.0f;
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    const float d = angle ? angle_delta(a[i], b[i]) : b[i] - a[i];
    d2 += d * d;
  }
  return std::sqrt(d2);
}

std::vector<float> blend(const std::vector<float>& a, const std::vector<float>& b, float t, bool angle) {
  std::vector<float> out(b);
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i)
    out[i] = angle ? a[i] + angle_delta(a[i], b[i]) * t : a[i] + (b[i] - a[i]) * t;
  return out;
}

} // namespace

float angle_delta(float a, float b) {
  float d = std::fmod(b - a, 2.0f * kPi);
  if (d > kPi)
    d -= 2.0f * kPi;
  else if (d < -kPi)
    d += 2.0f * kPi;
  return d;
}

// ── net_clock ──────────────────────────────────────────────────────────────

void net_clock::add_sample(int64_t sent_ms, int64_t host_ms, int64_t received_ms) {
  const int64_t rtt = std::max<int64_t>(0, received_ms - sent_ms);
  samples_.push_back({rtt, host_ms + rtt / 2 - received_ms});
  while (samples_.size() > kWindow)
    samples_.pop_front();
  const auto best = std::min_element(samples_.begin(), samples_.end(),
      [](const sample& a, const sample& b) { return a.rtt < b.rtt; });
  offset_ = best->offset;
  best_rtt_ = best->rtt;
}

void net_clock::reset() {
  samples_.clear();
  offset_ = 0;
  best_rtt_ = -1;
}

// ── interpolator ───────────────────────────────────────────────────────────

bool interpolator::add(const net_id& id, uint64_t slot, int64_t host_time, const std::vector<float>& value,
    bool angle, const interp_settings& s) {
  if (value.empty())
    return false;
  buffer& b = buffers_[key{id, slot}];
  b.angle = angle;
  if (!b.samples.empty()) {
    const timed& newest = b.samples.back();
    if (host_time < newest.t) {
      // Out of order: insert in place (rare; the change sequence already
      // dropped anything older than what was applied).
      auto it = std::upper_bound(b.samples.begin(), b.samples.end(), host_time,
          [](int64_t t, const timed& x) { return t < x.t; });
      b.samples.insert(it, timed{host_time, value});
    } else if (distance(newest.v, value, angle) > s.snap_distance) {
      b.samples.clear(); // a teleport: no blending across it
      b.samples.push_back(timed{host_time, value});
    } else if (host_time == newest.t) {
      b.samples.back().v = value;
    } else {
      b.samples.push_back(timed{host_time, value});
    }
  } else {
    b.samples.push_back(timed{host_time, value});
  }
  while (b.samples.size() > kMaxSamples)
    b.samples.pop_front();
  return true;
}

std::optional<std::vector<float>> interpolator::sample(const net_id& id, uint64_t slot, int64_t render_time,
    const interp_settings& s) const {
  auto it = buffers_.find(key{id, slot});
  if (it == buffers_.end() || it->second.samples.empty())
    return std::nullopt;
  const auto& smp = it->second.samples;
  const bool angle = it->second.angle;
  if (render_time <= smp.front().t)
    return smp.front().v;
  if (render_time >= smp.back().t) {
    if (smp.size() < 2)
      return smp.back().v;
    // Extrapolate from the last two samples, at most max_extrapolation_ms.
    const timed& a = smp[smp.size() - 2];
    const timed& b = smp.back();
    const float span = static_cast<float>(b.t - a.t);
    if (span <= 0.0f)
      return b.v;
    const float ahead = std::min(static_cast<float>(render_time - b.t), s.max_extrapolation_ms);
    return blend(a.v, b.v, 1.0f + ahead / span, angle);
  }
  for (size_t i = 1; i < smp.size(); ++i) {
    if (smp[i].t >= render_time) {
      const timed& a = smp[i - 1];
      const timed& b = smp[i];
      const float span = static_cast<float>(b.t - a.t);
      const float t = span <= 0.0f ? 1.0f : static_cast<float>(render_time - a.t) / span;
      return blend(a.v, b.v, t, angle);
    }
  }
  return smp.back().v;
}

void interpolator::forget(const net_id& id) {
  for (auto it = buffers_.begin(); it != buffers_.end();) {
    if (it->first.id == id)
      it = buffers_.erase(it);
    else
      ++it;
  }
}

} // namespace bdg::genie
