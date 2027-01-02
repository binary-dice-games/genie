// MIT License © 2026 Binary Dice Games
#include "src/perf/perf_monitor.hpp"

#include <chrono>

namespace bdg::genie::perf {

namespace {

uint64_t steady_ns() {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

float to_ms(uint64_t ns) {
  return static_cast<float>(static_cast<double>(ns) / 1.0e6);
}

struct system_info {
  const char* name;
  const char* label;
  group_id group;
};

constexpr system_info kSystems[kSystemCount] = {
    {"scripts", "Scripts", group_id::logic},
    {"script_gc", "Script garbage collection", group_id::logic},
    {"coroutines", "Coroutines", group_id::logic},
    {"physics", "Physics", group_id::physics},
    {"property_animation", "Property animation", group_id::animation},
    {"sprite_animation", "Sprite animation", group_id::animation},
    {"particles", "Particle simulation", group_id::particles},
    {"input", "Input", group_id::other_simulation},
    {"audio", "Audio", group_id::other_simulation},
    {"navigation", "Navigation", group_id::other_simulation},
    {"video", "Video", group_id::other_simulation},
    {"loading", "Loading", group_id::other_simulation},
    {"network", "Network", group_id::other_simulation},
    {"cull_sort", "Cull and sort", group_id::render},
    {"geometry_build", "Geometry build", group_id::render},
    {"geometry_pass", "Geometry pass", group_id::render},
    {"shadows", "Shadows", group_id::render},
    {"lighting", "Lighting", group_id::render},
    {"post", "Post-processing", group_id::render},
    {"ui_widgets", "UI widgets", group_id::ui_editor},
    {"ui_submit", "UI submit", group_id::ui_editor},
    {"thumbnails", "Thumbnails", group_id::ui_editor},
    {"overlays", "Editor overlays", group_id::ui_editor},
    {"perf_panel", "Performance panel", group_id::ui_editor},
    {"other", "Other", group_id::other},
};

constexpr const char* kGroupNames[kGroupCount][2] = {{"logic", "Logic"}, {"physics", "Physics"},
    {"animation", "Animation"}, {"particles", "Particles"}, {"render", "Render"},
    {"other_simulation", "Other simulation"}, {"ui_editor", "UI and editor"}, {"other", "Other"}};

constexpr const char* kCounterNames[kCounterCount] = {
    "objects_total",
    "objects_drawable",
    "objects_visible",
    "sprites_synced",
    "cells_drawn",
    "tiles_drawn",
    "text_glyphs",
    "draw_calls",
    "ui_draw_calls",
    "gpu_submits",
    "render_passes",
    "triangles",
    "vertices",
    "breaks_texture",
    "breaks_shader",
    "breaks_params",
    "overdraw",
    "textures_bound",
    "textures_resident",
    "texture_bytes",
    "target_bytes",
    "assets_loading",
    "process_memory_bytes",
    "emitters",
    "particles_live",
    "particles_drawn",
    "physics_bodies",
    "physics_triggers",
    "physics_contacts",
    "physics_substeps",
    "nav_tasks_pending",
    "lights_total",
    "lights_in_view",
    "lights_dropped",
    "shadow_lights",
    "shadow_casters",
    "shadow_lights_dropped",
    "post_passes",
    "script_instances",
    "coroutines",
    "sounds_playing",
    "videos_playing",
    "net_corrections_per_s",
    "net_input_buffer",
    "ao_quads",
    "gpu_ms"};

constexpr const char* kBackgroundNames[kBackgroundCount] = {"asset_decode", "video_decode", "editor_panels"};

} // namespace

const char* system_name(system_id id) {
  return kSystems[static_cast<size_t>(id)].name;
}
const char* system_label(system_id id) {
  return kSystems[static_cast<size_t>(id)].label;
}
group_id system_group(system_id id) {
  return kSystems[static_cast<size_t>(id)].group;
}
const char* group_name(group_id id) {
  return kGroupNames[static_cast<size_t>(id)][0];
}
const char* group_label(group_id id) {
  return kGroupNames[static_cast<size_t>(id)][1];
}
const char* counter_name(counter_id id) {
  return kCounterNames[static_cast<size_t>(id)];
}
const char* background_name(background_id id) {
  return kBackgroundNames[static_cast<size_t>(id)];
}

// ── monitor ──────────────────────────────────────────────────────────────────

monitor::monitor(clock_fn clock) : clock_(clock ? clock : &steady_ns) {
  stack_.reserve(32);
}

monitor& monitor::instance() {
  static monitor m;
  return m;
}

void monitor::acquire() {
  std::lock_guard<std::mutex> lk{mtx_};
  if (refs_.load(std::memory_order_relaxed) == 0) {
    ring_.assign(kHistoryCapacity, frame_sample{});
    head_ = size_ = 0;
    layers_.clear();
    for (auto& b : background_ns_)
      b.store(0, std::memory_order_relaxed);
    reset_requested_.store(true, std::memory_order_release);
  }
  refs_.fetch_add(1, std::memory_order_relaxed);
}

void monitor::release() {
  std::lock_guard<std::mutex> lk{mtx_};
  if (refs_.load(std::memory_order_relaxed) > 0)
    refs_.fetch_sub(1, std::memory_order_relaxed);
}

void monitor::clear() {
  std::lock_guard<std::mutex> lk{mtx_};
  head_ = size_ = 0;
  layers_.clear();
  reset_requested_.store(true, std::memory_order_release);
}

void monitor::begin_frame() {
  if (!enabled())
    return;
  std::thread::id none{};
  const std::thread::id self = std::this_thread::get_id();
  // Another thread's open frame (a second server in this process) wins.
  if (!owner_.compare_exchange_strong(none, self) && none != self)
    return;
  if (reset_requested_.exchange(false, std::memory_order_acq_rel))
    previous_start_ = 0;
  frame_start_ = clock_();
  present_start_ = 0;
  present_ns_ = 0;
  view_ = -1;
  stack_.clear();
  current_ = frame_sample{};
  current_.counters[static_cast<size_t>(counter_id::gpu_ms)] = -1.0;
}

bool monitor::in_frame() const {
  return owner_.load(std::memory_order_acquire) == std::this_thread::get_id();
}

void monitor::set_running(bool running) {
  if (in_frame())
    current_.running = running;
}

void monitor::begin_present() {
  if (in_frame())
    present_start_ = clock_();
}

void monitor::end_present() {
  if (!in_frame() || present_start_ == 0)
    return;
  const uint64_t waited = clock_() - present_start_;
  present_ns_ += waited;
  if (!stack_.empty())
    stack_.back().child_ns += waited;
  present_start_ = 0;
}

void monitor::end_frame() {
  if (!in_frame())
    return;
  end_present();
  while (!stack_.empty())
    pop_scope();
  const uint64_t end = clock_();
  current_.work_ms = to_ms(end - frame_start_ - present_ns_);
  current_.present_ms = to_ms(present_ns_);
  if (previous_start_ != 0) {
    current_.interval_ms = to_ms(frame_start_ - previous_start_);
    current_.interval_valid = current_.running || current_.interval_ms <= kIdleGapMs;
  }
  previous_start_ = frame_start_;

  float claimed = 0.0f;
  for (size_t i = 0; i < kSystemCount; ++i)
    claimed += current_.systems[i];
  const float other = current_.work_ms - claimed;
  current_.systems[static_cast<size_t>(system_id::other)] = other > 0.0f ? other : 0.0f;

  for (size_t i = 0; i < kBackgroundCount; ++i)
    current_.background[i] = to_ms(background_ns_[i].exchange(0, std::memory_order_relaxed));

  for (size_t i = 0; i < kCounterCount; ++i) {
    // No-op unless a Perfetto capture is running.
    BISON_TRACE_COUNTER(kCounterNames[i], current_.counters[i]);
  }

  {
    std::lock_guard<std::mutex> lk{mtx_};
    if (!ring_.empty()) {
      current_.sequence = sequence_.load(std::memory_order_relaxed) + 1;
      ring_[head_] = current_;
      head_ = (head_ + 1) % ring_.size();
      if (size_ < ring_.size())
        ++size_;
      sequence_.store(current_.sequence, std::memory_order_release);
    }
  }
  owner_.store(std::thread::id{}, std::memory_order_release);
}

void monitor::push_scope(system_id id) {
  if (in_frame())
    stack_.push_back({id, clock_(), 0});
}

float monitor::pop_scope(float* self_ms) {
  if (!in_frame() || stack_.empty())
    return 0.0f;
  const open_scope top = stack_.back();
  stack_.pop_back();
  const uint64_t elapsed = clock_() - top.start;
  const uint64_t self = elapsed > top.child_ns ? elapsed - top.child_ns : 0;
  if (!stack_.empty())
    stack_.back().child_ns += elapsed;
  if (self_ms)
    *self_ms = to_ms(self);
  const size_t i = static_cast<size_t>(top.id);
  current_.systems[i] += to_ms(self);
  if (view_ >= 0)
    current_.views[static_cast<size_t>(view_)].systems[i] += to_ms(self);
  return to_ms(elapsed);
}

void monitor::add(counter_id id, double value) {
  if (!in_frame())
    return;
  const size_t i = static_cast<size_t>(id);
  current_.counters[i] += value;
  if (view_ >= 0)
    current_.views[static_cast<size_t>(view_)].counters[i] += static_cast<float>(value);
}

void monitor::set(counter_id id, double value) {
  if (!in_frame())
    return;
  const size_t i = static_cast<size_t>(id);
  current_.counters[i] = value;
  if (view_ >= 0)
    current_.views[static_cast<size_t>(view_)].counters[i] = static_cast<float>(value);
}

void monitor::attribute(attribution_kind kind, std::string_view name, float ms) {
  if (!in_frame())
    return;
  uint16_t id = 0;
  {
    std::lock_guard<std::mutex> lk{mtx_};
    size_t i = 0;
    while (i < names_.size() && !(names_[i].kind == kind && names_[i].name == name))
      ++i;
    if (i == names_.size()) {
      if (names_.size() >= 1024)
        return;
      names_.push_back({kind, std::string{name}});
    }
    id = static_cast<uint16_t>(i);
  }
  for (uint8_t i = 0; i < current_.attribution_count; ++i) {
    if (current_.attributions[i].id == id) {
      current_.attributions[i].ms += ms;
      return;
    }
  }
  if (current_.attribution_count < kMaxAttributions)
    current_.attributions[current_.attribution_count++] = {id, ms};
}

void monitor::set_layers(std::vector<layer_stats> layers) {
  if (!in_frame())
    return;
  std::lock_guard<std::mutex> lk{mtx_};
  layers_ = std::move(layers);
}

void monitor::begin_view(uint64_t key) {
  if (!in_frame())
    return;
  view_ = -1;
  for (size_t i = 0; i < kMaxViews; ++i) {
    if (current_.views[i].key == key || current_.views[i].key == 0) {
      current_.views[i].key = key;
      view_ = static_cast<int32_t>(i);
      return;
    }
  }
}

void monitor::end_view() {
  if (in_frame())
    view_ = -1;
}

void monitor::add_background(background_id id, uint64_t ns) {
  background_ns_[static_cast<size_t>(id)].fetch_add(ns, std::memory_order_relaxed);
}

snapshot monitor::take_snapshot(size_t window) const {
  snapshot out;
  std::lock_guard<std::mutex> lk{mtx_};
  const size_t n = window < size_ ? window : size_;
  out.frames.reserve(n);
  for (size_t i = 0; i < n; ++i)
    out.frames.push_back(ring_[(head_ + ring_.size() - n + i) % ring_.size()]);
  out.layers = layers_;
  out.attribution_names = names_;
  return out;
}

// ── scopes ───────────────────────────────────────────────────────────────────

scope::scope(system_id id) : slice_(system_name(id)), id_(id) {
  monitor& m = monitor::instance();
  if (m.enabled() && m.in_frame()) {
    m.push_scope(id);
    active_ = true;
  }
}

scope::~scope() {
  if (!active_)
    return;
  monitor& m = monitor::instance();
  float self_ms = 0.0f;
  m.pop_scope(&self_ms);
  // What no script is credited with, so the entries add up to the system.
  if (id_ == system_id::scripts)
    m.attribute(attribution_kind::engine, "Running scripts", self_ms);
}

attributed_scope::attributed_scope(system_id id, attribution_kind kind, std::string_view name)
    : slice_(system_name(id)), kind_(kind) {
  monitor& m = monitor::instance();
  if (m.enabled() && m.in_frame()) {
    name_ = name;
    m.push_scope(id);
    active_ = true;
  }
}

attributed_scope::~attributed_scope() {
  if (active_) {
    monitor& m = monitor::instance();
    const float ms = m.pop_scope();
    m.attribute(kind_, name_, ms);
  }
}

background_scope::background_scope(background_id id) : slice_(background_name(id)), id_(id) {
  monitor& m = monitor::instance();
  if (m.enabled())
    start_ = m.now_ns();
}

background_scope::~background_scope() {
  if (start_ != 0) {
    monitor& m = monitor::instance();
    m.add_background(id_, m.now_ns() - start_);
  }
}

} // namespace bdg::genie::perf
