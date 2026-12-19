// MIT License © 2026 Binary Dice Games
/// @file net_prediction.cpp
/// @brief network_manager's prediction side: the fixed simulation tick, input
///        commands, state acknowledgement and replay
///        (spec/46_network_prediction/DESIGN.md sections 3 and 4).
#include "src/net/network_manager.hpp"

#include "src/logging/genie_log.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/scene_manager.hpp"

#include <algorithm>
#include <cmath>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr const char* kLogNet = "net";
/// Longest frame the simulation clock accepts (seconds).
constexpr double kMaxFrame = 0.25;
/// Window of the correction statistics (ms).
constexpr int64_t kStatsWindowMs = 1000;
/// Version, kind, seq, ack, bits, host time and both counts (upper bound).
constexpr size_t kStateHeaderBytes = 32;

network_component* net_of(object& obj) {
  return dynamic_cast<network_component*>(obj.find_component("NetworkComponent"_key));
}

pose_component* pose_of(const object& obj) {
  return dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key));
}

vec2 position_of(const object& obj) {
  auto* pose = pose_of(obj);
  return pose ? pose->position().xy() : vec2{0.0f, 0.0f};
}

bool longer_than(vec2 v, float limit) {
  return v.x * v.x + v.y * v.y > limit * limit;
}

} // namespace

// ── Registration and queries ───────────────────────────────────────────────

void network_manager::register_simulation(std::shared_ptr<predicted_simulation> sim) {
  if (!sim)
    return;
  for (auto& s : simulations_)
    if (s->component_class() == sim->component_class()) {
      s = std::move(sim);
      return;
    }
  simulations_.push_back(std::move(sim));
}

predicted_simulation* network_manager::find_simulation(const object& obj) const {
  for (const auto& s : simulations_)
    if (obj.find_component(s->component_class()))
      return s.get();
  return nullptr;
}

bool network_manager::predicting(const tracked_object& o) const {
  return state_ != net_state::offline && local_peer_ != kHostPeer && o.predicted && o.obj &&
         peer_of_owner(o.owner) == local_peer_ && find_simulation(*o.obj) != nullptr;
}

bool network_manager::predicts(const object& obj) const {
  auto* self = const_cast<network_manager*>(this);
  const tracked_object* o = self->repl_.find_local(obj.id().id);
  return o && predicting(*o);
}

uint8_t network_manager::wire_owner(const tracked_object& o) const {
  return o.predicted ? peer_of_owner(o.owner) : object_authority(o);
}

bool network_manager::owned_by_prediction(const tracked_object& o, key_t component, key_t field) const {
  if (!o.obj)
    return false;
  const predicted_simulation* sim = find_simulation(*o.obj);
  return sim && sim->owns_field(component, field);
}

const input_buffer* network_manager::input_of(const object& obj) const {
  auto it = predicted_.find(id_of(obj));
  return it == predicted_.end() ? nullptr : &it->second.input;
}

void network_manager::warn_unsimulated() {
  for (const auto& [id, o] : repl_.objects()) {
    if (!o.predicted || !o.obj || find_simulation(*o.obj))
      continue;
    if (warned_unsimulated_.insert(o.local_id).second)
      log_warning(kLogNet, "'" + o.obj->get_as<std::string>("name"_key, std::string{}) +
                               "' is Predicted but no component of it can be predicted: treated as Server");
  }
}

// ── Fixed tick ─────────────────────────────────────────────────────────────

void network_manager::reset_sim_clock(float first_dt) {
  clear_draw_offsets(); // stopped or paused: draw things where they are
  sim_clock_.reset();
  sim_last_ms_ = -1;
  sim_first_dt_ = first_dt;
}

void network_manager::simulate() {
  const int64_t t = now();
  double dt = sim_last_ms_ < 0 ? sim_first_dt_ : static_cast<double>(t - sim_last_ms_) / 1000.0;
  sim_last_ms_ = t;
  dt = std::min(dt, kMaxFrame);
  if (svc_.game_time)
    dt *= svc_.game_time->scale();
  simulate(dt);
}

void network_manager::simulate(double dt) {
  expire_local_spawns();
  if (simulations_.empty()) {
    record_hit_targets();
    return;
  }
  // A joiner runs nothing until it has the host's scene and values.
  if (state_ == net_state::connecting || state_ == net_state::loading)
    return;
  std::shared_ptr<scene> sc = simulated_scene();
  if (!sc)
    return;

  std::vector<std::pair<object*, predicted_simulation*>> objects;
  std::unordered_set<object*> seen;
  for (const auto& sim : simulations_)
    sc->for_each_layer_ordered([&](key_t, layer& lyr) {
      lyr.for_each_component<component>(sim->component_class(), [&](object& obj, component&) {
        if (seen.insert(&obj).second)
          objects.emplace_back(&obj, sim.get());
      });
    });

  // Presses are remembered even on a frame that runs no step.
  for (auto& [obj, sim] : objects)
    if (!active() || !net_of(*obj) || owner_peer(*obj) == local_peer_)
      sim->latch_input(*obj);

  sim_clock_.set_rate(settings_.sim_rate);
  const int steps = sim_clock_.advance(dt);
  std::vector<net_id> predicted_now;
  for (int i = 0; i < steps; ++i) {
    ++sim_tick_;
    simulate_step(objects, sim_clock_.step(), predicted_now);
  }
  for (const net_id& id : predicted_now)
    send_input(id);
  update_draw_offsets(dt, steps > 0);
  record_hit_targets();
}

// ── Drawing ────────────────────────────────────────────────────────────────

std::shared_ptr<scene> network_manager::simulated_scene() const {
  if (active())
    return scene_.lock();
  return svc_.scenes ? svc_.scenes->active_scene() : nullptr;
}

vec2 network_manager::correction_offset(const draw_state& d) const {
  const float total = settings_.correction_ms / 1000.0f;
  const float k = total > 0.0f ? std::clamp(d.correction_left / total, 0.0f, 1.0f) : 0.0f;
  return {d.correction.x * k, d.correction.y * k};
}

void network_manager::smooth_correction(const object& obj, vec2 error) {
  draw_state& d = draw_[obj.id().id];
  const vec2 left = correction_offset(d);
  d.correction = {left.x + error.x, left.y + error.y};
  d.correction_left = settings_.correction_ms / 1000.0f;
  d.tick = sim_tick_;
  if (longer_than(d.correction, settings_.snap_distance)) {
    // Too far to glide: show it where it now is.
    d.correction = {0.0f, 0.0f};
    d.step_delta = {0.0f, 0.0f};
  }
}

void network_manager::update_draw_offsets(double dt, bool stepped) {
  if (draw_.empty())
    return;
  auto sc = simulated_scene();
  if (!sc)
    return;
  const float behind = 1.0f - sim_clock_.alpha();
  for (auto it = draw_.begin(); it != draw_.end();) {
    draw_state& d = it->second;
    object* obj = find_live(*sc, it->first);
    pose_component* pose = obj ? pose_of(*obj) : nullptr;
    d.correction_left = std::max(0.0f, d.correction_left - static_cast<float>(dt));
    // Gone, no longer simulated here, or a finished hand over.
    const bool done = d.handover ? d.correction_left <= 0.0f : stepped && d.tick != sim_tick_;
    if (!pose || done) {
      if (pose)
        pose->set_draw_offset({0.0f, 0.0f});
      it = draw_.erase(it);
      continue;
    }
    const vec2 correction = correction_offset(d);
    pose->set_draw_offset(
        {correction.x - d.step_delta.x * behind, correction.y - d.step_delta.y * behind});
    ++it;
  }
}

void network_manager::clear_draw_offsets() {
  if (draw_.empty())
    return;
  if (auto sc = simulated_scene())
    sc->for_each_layer_ordered([&](key_t, layer& lyr) {
      lyr.for_each_descendant([&](object& obj) {
        if (draw_.count(obj.id().id))
          if (pose_component* pose = pose_of(obj))
            pose->set_draw_offset({0.0f, 0.0f});
      });
    });
  draw_.clear();
}

object* network_manager::find_live(const scene& sc, uint32_t id) {
  object* out = nullptr;
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!out)
      lyr.for_each_descendant([&](object& obj) {
        if (!out && obj.id().id == id)
          out = &obj;
      });
  });
  return out;
}

// ── Predicted spawns ───────────────────────────────────────────────────────

void network_manager::predict_spawn(object& spawned, uint8_t index) {
  if (!stepping_.inside || !active())
    return;
  if (!stepping_.predicting) {
    // Host: tag the spawn with the remote command that made it.
    if (stepping_.confirmed)
      spawn_keys_[spawned.id().id] = net_spawn_key{stepping_.owner, stepping_.tick, index};
    return;
  }
  const net_spawn_key key{local_peer_, stepping_.tick, index};
  const bool duplicate = std::any_of(
      local_spawns_.begin(), local_spawns_.end(), [&](const local_spawn& l) { return l.key == key; });
  if (stepping_.replaying || duplicate) {
    remove_local(spawned);
    return;
  }
  // A copy of its own: the next scan must not treat it as a networked spawn.
  spawned.remove_component("NetworkComponent"_key);
  local_spawns_.push_back(local_spawn{key, spawned.id().id, now() + kSpawnConfirmMs});
}

std::optional<vec2> network_manager::take_local_spawn(const net_spawn_key& key) {
  auto it = std::find_if(
      local_spawns_.begin(), local_spawns_.end(), [&](const local_spawn& l) { return l.key == key; });
  if (it == local_spawns_.end())
    return std::nullopt;
  const uint32_t id = it->local_id;
  local_spawns_.erase(it);
  auto sc = scene_.lock();
  object* obj = sc ? find_live(*sc, id) : nullptr;
  if (!obj)
    return std::nullopt; // the game removed it already
  const vec2 at = position_of(*obj);
  remove_local(*obj);
  return at;
}

void network_manager::hand_over_spawn(object& replica, vec2 from) {
  pose_component* pose = pose_of(replica);
  if (!pose)
    return;
  const vec2 to = pose->position().xy();
  smooth_correction(replica, {from.x - to.x, from.y - to.y});
  draw_state& d = draw_[replica.id().id];
  d.handover = true;
  pose->set_draw_offset(correction_offset(d));
}

void network_manager::expire_local_spawns() {
  const int64_t t = now();
  for (size_t i = 0; i < local_spawns_.size();) {
    if (t < local_spawns_[i].expires_ms) {
      ++i;
      continue;
    }
    const net_spawn_key key = local_spawns_[i].key;
    take_local_spawn(key); // the host never made it
  }
}

void network_manager::forget_prediction_objects() {
  clear_draw_offsets();
  while (!local_spawns_.empty()) {
    const net_spawn_key key = local_spawns_.front().key;
    take_local_spawn(key);
  }
  spawn_keys_.clear();
}

// ── Lag compensation ───────────────────────────────────────────────────────

void network_manager::track_hit_target(const object& obj) {
  hit_targets_.insert(obj.id().id);
}

void network_manager::record_hit_targets() {
  if (hit_targets_.empty())
    return;
  auto sc = simulated_scene();
  if (!sc)
    return;
  const int64_t t = now();
  std::unordered_set<uint32_t> gone = hit_targets_;
  sc->for_each_layer_ordered([&](key_t, layer& lyr) {
    lyr.for_each_descendant([&](object& obj) {
      const uint32_t id = obj.id().id;
      if (gone.erase(id))
        lag_.record(id, t, obj.world_transform().apply({0.0f, 0.0f}));
    });
  });
  for (uint32_t id : gone) {
    hit_targets_.erase(id);
    lag_.forget(id);
  }
}

vec2 network_manager::position_at(const object& obj, int64_t host_ms) const {
  const vec2 current = obj.world_transform().apply({0.0f, 0.0f});
  const float limit = settings_.lag_compensation_ms;
  const int64_t t = now();
  if (limit <= 0.0f || host_ms >= t || !is_host())
    return current;
  const auto past = lag_.at(obj.id().id, std::max(host_ms, t - static_cast<int64_t>(limit)));
  return past ? *past : current;
}

void network_manager::simulate_step(const std::vector<std::pair<object*, predicted_simulation*>>& objects,
    float dt, std::vector<net_id>& predicted_now) {
  const int64_t host_now = host_time();
  for (const auto& [obj, sim] : objects) {
    sim_step s;
    s.tick = sim_tick_;
    s.dt = dt;
    s.view_time = host_now;
    std::vector<std::byte> command;
    step_context context;
    context.inside = true;
    context.tick = s.tick;
    const auto run = [&] {
      const vec2 before = position_of(*obj);
      stepping_ = context;
      sim->step(*obj, command, s);
      stepping_ = {};
      const vec2 after = position_of(*obj);
      draw_state& d = draw_[obj->id().id];
      d.step_delta = {after.x - before.x, after.y - before.y};
      if (longer_than(d.step_delta, settings_.snap_distance))
        d.step_delta = {0.0f, 0.0f};
      d.tick = sim_tick_;
    };
    const auto step_local = [&] {
      sim->sample_input(*obj, command);
      run();
    };
    auto* nc = net_of(*obj);
    if (!active() || !nc) {
      step_local(); // offline, or not networked: this app's alone
      continue;
    }
    tracked_object* o = repl_.find_local(obj->id().id);
    if (!o)
      continue; // created this frame: the next scan tracks it
    if (!o->predicted) {
      if (object_authority(*o) == local_peer_)
        step_local();
      continue;
    }
    const uint8_t owner = peer_of_owner(o->owner);
    if (owner == local_peer_) {
      if (local_peer_ == kHostPeer) {
        step_local();
        continue;
      }
      // Predict: run the command now and remember it until the host answers.
      sim->sample_input(*obj, command);
      if (command.size() > kMaxCommandBytes) {
        log_error(kLogNet, "an input command is larger than " + std::to_string(kMaxCommandBytes) + " bytes");
        command.clear();
      }
      s.view_time = host_now - static_cast<int64_t>(settings_.interp_delay_ms);
      context.predicting = true;
      run();
      prediction_history::entry e;
      e.tick = s.tick;
      e.view_time = s.view_time;
      e.command = std::move(command);
      sim->save(*obj, e.state);
      predicted_[o->id].history.push(std::move(e));
      if (std::find(predicted_now.begin(), predicted_now.end(), o->id) == predicted_now.end())
        predicted_now.push_back(o->id);
      continue;
    }
    if (local_peer_ != kHostPeer)
      continue; // somebody else's: replicated and interpolated
    predicted_object& p = predicted_[o->id];
    const int repeat_ticks =
        static_cast<int>(std::lround(settings_.input_repeat_ms * settings_.sim_rate / 1000.0f));
    input_buffer::result r = p.input.take(static_cast<size_t>(settings_.input_buffer_ticks), repeat_ticks);
    command = std::move(r.value.data);
    if (r.type == input_buffer::kind::repeat)
      sim->clear_presses(command);
    else if (r.type != input_buffer::kind::real)
      command.clear();
    if (r.type == input_buffer::kind::real) {
      // The shooter's view, but never further back than the limit.
      const int64_t oldest = host_now - static_cast<int64_t>(std::max(0.0f, settings_.lag_compensation_ms));
      s.tick = r.value.tick;
      s.view_time = std::clamp(r.value.view_time, oldest, host_now);
      context.confirmed = true;
      context.owner = owner;
      context.tick = r.value.tick;
    }
    run();
    if (r.type == input_buffer::kind::real) {
      p.ack_tick = r.value.tick;
      p.ack_state.clear();
      sim->save(*obj, p.ack_state);
    }
  }
}

// ── Messages ───────────────────────────────────────────────────────────────

void network_manager::send_input(const net_id& id) {
  auto it = predicted_.find(id);
  if (!driver_ || it == predicted_.end())
    return;
  const auto& entries = it->second.history.entries();
  msg_input m;
  m.id = id;
  const size_t n = std::min(entries.size(), kMaxInputCommands);
  for (size_t i = entries.size() - n; i < entries.size(); ++i)
    m.commands.push_back(msg_input_command{
        entries[i].tick, static_cast<uint64_t>(std::max<int64_t>(0, entries[i].view_time)), entries[i].command});
  auto bytes = encode(m);
  // Large commands: drop the oldest until the datagram fits.
  while (bytes.size() > driver_->max_unreliable_payload() && m.commands.size() > 1) {
    m.commands.erase(m.commands.begin());
    bytes = encode(m);
  }
  send_to(kHostPeer, net_channel::unreliable, bytes);
}

void network_manager::handle_input(uint8_t from, const msg_input& m) {
  // Not a violation: commands in flight across an ownership change or a
  // despawn are normal.
  const tracked_object* o = repl_.find(m.id);
  if (!o || !o->predicted || peer_of_owner(o->owner) != from) {
    ++dropped_messages_;
    return;
  }
  predicted_object& p = predicted_[m.id];
  for (const auto& c : m.commands)
    p.input.push(input_buffer::command{c.tick, static_cast<int64_t>(c.view_time), c.data});
}

void network_manager::send_predicted_states() {
  if (!driver_ || local_peer_ != kHostPeer || predicted_.empty())
    return;
  const size_t max_payload = driver_->max_unreliable_payload();
  for (auto& [pid, peer] : peers_) {
    if (!peer.ready || peer.link == 0)
      continue;
    msg_state m;
    m.host_time = static_cast<uint64_t>(std::max<int64_t>(0, host_time()));
    size_t used = kStateHeaderBytes;
    const auto flush = [&] {
      if (m.predicted.empty())
        return;
      send_to(pid, net_channel::unreliable, encode(m));
      m.predicted.clear();
      used = kStateHeaderBytes;
    };
    for (const auto& [id, p] : predicted_) {
      if (p.ack_tick == 0)
        continue;
      const tracked_object* o = repl_.find(id);
      if (!o || !o->predicted || peer_of_owner(o->owner) != pid)
        continue;
      net_predicted_state s{id, o->epoch, p.ack_tick, p.ack_state};
      const size_t size = encoded_size(s);
      if (s.state.size() > kMaxStateBytes || kStateHeaderBytes + size > max_payload) {
        if (warned_unsimulated_.insert(o->local_id).second)
          log_error(kLogNet, "a predicted state is too large to send");
        continue;
      }
      if (used + size > max_payload)
        flush();
      used += size;
      m.predicted.push_back(std::move(s));
    }
    flush();
  }
}

void network_manager::handle_predicted_state(const net_predicted_state& s) {
  const tracked_object* o = repl_.find(s.id);
  if (!o || !predicting(*o) || s.epoch != o->epoch)
    return;
  predicted_object& p = predicted_[s.id];
  if (s.tick <= p.acked)
    return; // older than one already applied
  p.acked = s.tick;
  object& obj = *o->obj;
  predicted_simulation& sim = *find_simulation(obj);
  if (const auto* e = p.history.find(s.tick); e && sim.error(e->state, s.state) <= settings_.prediction_tolerance) {
    p.history.drop_through(s.tick);
    return;
  }
  // Rewind to the host's state and run the unanswered commands again.
  ++corrections_;
  const vec2 shown = position_of(obj);
  sim.load(obj, s.state);
  p.history.drop_through(s.tick);
  for (auto& e : p.history.entries()) {
    sim_step step;
    step.tick = e.tick;
    step.dt = sim_clock_.step();
    step.replaying = true;
    step.view_time = e.view_time;
    stepping_ = step_context{true, true, true, false, local_peer_, e.tick};
    sim.step(obj, e.command, step);
    stepping_ = {};
    e.state.clear();
    sim.save(obj, e.state);
  }
  const vec2 now_at = position_of(obj);
  smooth_correction(obj, {shown.x - now_at.x, shown.y - now_at.y});
  const int64_t t = now();
  while (!recent_corrections_.empty() && t - recent_corrections_.front().first >= kStatsWindowMs)
    recent_corrections_.pop_front();
  recent_corrections_.emplace_back(t, std::hypot(shown.x - now_at.x, shown.y - now_at.y));
}

// ── Statistics ─────────────────────────────────────────────────────────────

float network_manager::corrections_per_s() const {
  const int64_t t = now();
  return static_cast<float>(std::count_if(recent_corrections_.begin(), recent_corrections_.end(),
      [&](const auto& c) { return t - c.first < kStatsWindowMs; }));
}

float network_manager::mean_correction_error() const {
  const int64_t t = now();
  float sum = 0.0f;
  int n = 0;
  for (const auto& [time, size] : recent_corrections_)
    if (t - time < kStatsWindowMs) {
      sum += size;
      ++n;
    }
  return n ? sum / static_cast<float>(n) : 0.0f;
}

size_t network_manager::buffered_commands() const {
  size_t n = 0;
  for (const auto& [id, p] : predicted_)
    n += p.input.queued();
  return n;
}

} // namespace bdg::genie
