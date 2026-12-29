// MIT License © 2026 Binary Dice Games
/// @file replicator.cpp
/// @brief Net-id table, snapshot compare, per-peer acks and apply
///        (spec/39_networking/DESIGN.md sections 6 and 9).
#include "src/net/replicator.hpp"

#include "src/logging/genie_log.hpp"
#include "src/scene/component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"

#include <algorithm>
#include <iterator>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr const char* kLogNet = "net";

uint64_t fnv(uint64_t h, uint64_t v) {
  for (int i = 0; i < 8; ++i) {
    h ^= (v >> (i * 8)) & 0xFFu;
    h *= 1099511628211ull;
  }
  return h;
}

uint64_t fnv_str(uint64_t h, const std::string& s) {
  for (char c : s) {
    h ^= static_cast<uint8_t>(c);
    h *= 1099511628211ull;
  }
  return h;
}

/// The object's NetVar map (ScriptComponent "net"); @p create makes it on
/// an object with a ScriptComponent (values may arrive before its scripts
/// ran).
dynamic* net_map(object& obj, bool create = false) {
  component* sc = obj.find_component("ScriptComponent"_key);
  if (!sc)
    return nullptr;
  field* f = sc->findField("net"_key);
  if (!f || !f->is<dynamic_ptr>() || !f->as<dynamic_ptr>()) {
    if (!create)
      return nullptr;
    dynamic_ptr map{key_t{0U}, {}};
    (*sc)["net"_key] = map;
    return map.get();
  }
  return f->as<dynamic_ptr>().get();
}

bool decode_value(const std::vector<std::byte>& bytes, field& out) {
  net_reader r{bytes};
  return r.field(out) && r.at_end();
}

std::string name_of(key_t k) {
  auto s = lookup_registered_key_name(k.id);
  return s ? *s : std::to_string(k.id);
}

/// Pre-order walk of @p root's subtree.
void preorder(object& root, const std::function<void(object&)>& fn) {
  fn(root);
  auto* children = root.findField<dynamic_ptr>("children"_key);
  if (!children || !*children)
    return;
  (*children)->forEachChild<object>([&](key_t, object& child) { preorder(child, fn); });
}

} // namespace

// ── Tables ─────────────────────────────────────────────────────────────────

void replicator::clear() {
  clear_objects();
  peers_.clear();
  next_serial_ = 1;
  counters_ = {};
}

void replicator::clear_objects() {
  objects_.clear();
  by_local_.clear();
  scene_file_ids_.clear();
  for (auto& [id, p] : peers_) {
    p.objects.clear();
    p.in_flight.clear();
    p.ready = false;
  }
}

void replicator::record_scene_file(const scene& sc) {
  scene_file_ids_.clear();
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    lyr.for_each_descendant([&](object& obj) { scene_file_ids_.insert(obj.id().id); });
  });
}

tracked_object* replicator::find(const net_id& id) {
  auto it = objects_.find(id);
  return it == objects_.end() ? nullptr : &it->second;
}

tracked_object* replicator::find_local(uint32_t local_id) {
  auto it = by_local_.find(local_id);
  return it == by_local_.end() ? nullptr : find(it->second);
}

tracked_object& replicator::track(object& obj, network_component& nc, const net_id& id, bool runtime, const net_id& root) {
  if (auto old = by_local_.find(obj.id().id); old != by_local_.end() && old->second != id)
    forget(old->second);
  tracked_object& o = objects_[id];
  o.id = id;
  o.local_id = obj.id().id;
  o.obj = &obj;
  o.net = &nc;
  o.runtime = runtime;
  o.spawn_root = root;
  o.seen = true;
  nc.set_id(id);
  nc.set_owning_object(&obj);
  o.owner_authority = nc.owner_authority();
  o.owner = nc.owner();
  o.predicted = nc.predicted();
  by_local_[o.local_id] = id;
  o.signature = layout_signature(obj);
  o.fields.clear();
  refresh_fields(o);
  for (auto& f : o.fields)
    f.last = encode_current(obj, f.ref); // a new object: its current values are the baseline
  return o;
}

void replicator::forget(const net_id& id) {
  auto it = objects_.find(id);
  if (it == objects_.end())
    return;
  by_local_.erase(it->second.local_id);
  objects_.erase(it);
  for (auto& [pid, p] : peers_)
    p.objects.erase(id);
}

uint64_t replicator::layout_signature(const object& obj) {
  uint64_t h = 1469598103934665603ull;
  if (const field* comps = obj.findField("components"_key); comps && comps->is<dynamic_ptr>() && comps->as<dynamic_ptr>()) {
    comps->as<dynamic_ptr>()->forEach([&](key_t k, const field& f) {
      if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>())
        h = fnv(h, k.id);
    });
  }
  if (auto* nc = dynamic_cast<network_component*>(obj.find_component("NetworkComponent"_key))) {
    h = fnv_str(h, nc->get_as<std::string>("include"_key, std::string{}));
    h = fnv_str(h, "|" + nc->get_as<std::string>("exclude"_key, std::string{}));
  }
  if (dynamic* map = net_map(const_cast<object&>(obj))) {
    h = fnv(h, 0x6e6574u);
    map->forEach([&](key_t k, const field&) { h = fnv(h, k.id); });
  }
  return h;
}

void replicator::refresh_fields(tracked_object& o) {
  std::vector<replicated_field_ref> refs = replicated_fields(*o.obj);
  if (dynamic* map = net_map(*o.obj)) {
    map->forEach([&](key_t k, const field&) {
      if (k.id == dynamic::CLASS || k.id == dynamic::PARENT || k.id == dynamic::NAMESPACE)
        return;
      refs.push_back(replicated_field_ref{key_t{kNetVarComponent}, k, false});
    });
  }
  std::unordered_map<uint64_t, tracked_field> old;
  for (auto& f : o.fields)
    old.emplace(field_slot(f.ref.component, f.ref.field), std::move(f));
  o.fields.clear();
  o.fields.reserve(refs.size());
  for (const auto& ref : refs) {
    auto it = old.find(field_slot(ref.component, ref.field));
    if (it != old.end()) {
      it->second.ref = ref;
      o.fields.push_back(std::move(it->second));
    } else {
      tracked_field f;
      f.ref = ref; // `last` stays empty: compare() stamps it as a change
      o.fields.push_back(std::move(f));
    }
  }
}

// ── Scan ───────────────────────────────────────────────────────────────────

scan_result replicator::scan(scene& sc, const replicator_policy& policy,
    const std::function<bool(object& obj, network_component& nc)>& may_spawn) {
  scan_result result;
  for (auto& [id, o] : objects_) {
    o.seen = false;
    o.obj = nullptr;
    o.net = nullptr;
  }
  std::vector<std::pair<object*, network_component*>> fresh;
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    lyr.for_each_component<network_component>("NetworkComponent"_key, [&](object& obj, network_component& nc) {
      const uint32_t local = obj.id().id;
      if (tracked_object* o = find_local(local)) {
        if (o->seen)
          return; // indexed twice
        o->obj = &obj;
        o->net = &nc;
        o->seen = true;
        o->owner_authority = nc.owner_authority();
        o->owner = nc.owner();
        o->predicted = nc.predicted();
        nc.set_owning_object(&obj);
        const uint64_t sig = layout_signature(obj);
        if (sig != o->signature) {
          o->signature = sig;
          refresh_fields(*o);
        }
        return;
      }
      const net_id stored = nc.id();
      if (scene_file_ids_.count(local) && (!stored.valid() || stored == net_id{0, local})) {
        if (!find(net_id{0, local}))
          track(obj, nc, net_id{0, local}, false, net_id{});
        return;
      }
      fresh.emplace_back(&obj, &nc);
    });
  });

  // New runtime objects: group by spawn root (the outermost new ancestor).
  if (!fresh.empty()) {
    std::unordered_set<object*> fresh_set;
    for (auto& [obj, nc] : fresh)
      fresh_set.insert(obj);
    for (auto& [obj, nc] : fresh) {
      bool covered = false;
      auto ud = std::dynamic_pointer_cast<object_parent>(obj->getUserdata());
      for (object* p = ud ? ud->parent : nullptr; p != nullptr;) {
        if (fresh_set.count(p)) {
          covered = true;
          break;
        }
        auto pud = std::dynamic_pointer_cast<object_parent>(p->getUserdata());
        p = pud ? pud->parent : nullptr;
      }
      if (covered)
        continue;
      if (!may_spawn(*obj, *nc)) {
        result.rejected.push_back(obj);
        continue;
      }
      const net_id root{policy.local_peer, allocate_serial()};
      bool first = true;
      preorder(*obj, [&](object& node) {
        if (!fresh_set.count(&node))
          return;
        auto* nnc = dynamic_cast<network_component*>(node.find_component("NetworkComponent"_key));
        if (!nnc)
          return;
        const net_id id = first ? root : net_id{policy.local_peer, allocate_serial()};
        first = false;
        track(node, *nnc, id, true, root);
      });
      result.appeared.push_back(root);
    }
  }

  for (auto it = objects_.begin(); it != objects_.end();) {
    if (it->second.seen) {
      ++it;
      continue;
    }
    by_local_.erase(it->second.local_id);
    for (auto& [pid, p] : peers_)
      p.objects.erase(it->first);
    result.vanished.push_back(std::move(it->second));
    it = objects_.erase(it);
  }
  return result;
}

// ── Compare ────────────────────────────────────────────────────────────────

size_t replicator::compare(const replicator_policy& policy, uint32_t tick) {
  size_t changed = 0;
  for (auto& [id, o] : objects_) {
    if (!o.obj)
      continue;
    for (auto& f : o.fields) {
      if (policy.field_authority(o, f) != policy.local_peer)
        continue;
      std::vector<std::byte> now = encode_current(*o.obj, f.ref);
      if (now != f.last) {
        f.last = std::move(now);
        f.change_seq = tick;
        ++changed;
      }
    }
  }
  return changed;
}

net_object_values replicator::current_values(const tracked_object& o) const {
  net_object_values v;
  v.id = o.id;
  v.epoch = o.epoch;
  for (const auto& f : o.fields) {
    if (f.last.empty())
      continue;
    net_field_value fv;
    fv.component = f.ref.component;
    fv.key = f.ref.field;
    fv.change_seq = f.change_seq;
    if (decode_value(f.last, fv.value))
      v.fields.push_back(std::move(fv));
  }
  return v;
}

// ── Peers ──────────────────────────────────────────────────────────────────

peer_replication& replicator::peer(uint8_t id) {
  auto& p = peers_[id];
  p.peer = id;
  return p;
}

peer_replication* replicator::find_peer(uint8_t id) {
  auto it = peers_.find(id);
  return it == peers_.end() ? nullptr : &it->second;
}

void replicator::remove_peer(uint8_t id) {
  peers_.erase(id);
}

void replicator::mark_ready(peer_replication& p, const tracked_object& o, const std::unordered_map<uint64_t, uint32_t>* at) {
  auto& e = p.objects[o.id];
  e.st = peer_replication::status::ready;
  e.pending_since = 0;
  if (at) {
    e.acked = *at;
    return;
  }
  for (const auto& f : o.fields)
    e.acked[field_slot(f.ref.component, f.ref.field)] = f.change_seq;
}

size_t replicator::pending_fields(const peer_replication& p, const replicator_policy& policy) {
  size_t n = 0;
  for (const auto& [id, o] : objects_) {
    if (!o.obj)
      continue;
    auto it = p.objects.find(id);
    if (it == p.objects.end() || it->second.st != peer_replication::status::ready)
      continue;
    for (const auto& f : o.fields) {
      if (!policy.provides(o, f, p.peer))
        continue;
      auto a = it->second.acked.find(field_slot(f.ref.component, f.ref.field));
      const uint32_t acked = a == it->second.acked.end() ? 0 : a->second;
      if (!f.last.empty() && f.change_seq > acked)
        ++n;
    }
  }
  return n;
}

std::vector<msg_state> replicator::build_packets(peer_replication& p, const replicator_policy& policy, uint32_t tick,
    uint64_t host_time, size_t max_payload, int max_packets, bool ack_only_if_empty) {
  struct candidate {
    uint32_t since;
    net_id id;
    tracked_object* o;
    std::vector<const tracked_field*> fields;
  };
  std::vector<candidate> cands;
  for (auto& [id, o] : objects_) {
    if (!o.obj)
      continue;
    auto it = p.objects.find(id);
    if (it == p.objects.end() || it->second.st != peer_replication::status::ready)
      continue;
    auto& entry = it->second;
    candidate c{0, id, &o, {}};
    for (const auto& f : o.fields) {
      if (!policy.provides(o, f, p.peer))
        continue;
      auto a = entry.acked.find(field_slot(f.ref.component, f.ref.field));
      const uint32_t acked = a == entry.acked.end() ? 0 : a->second;
      if (!f.last.empty() && f.change_seq > acked)
        c.fields.push_back(&f);
    }
    if (c.fields.empty()) {
      entry.pending_since = 0;
      continue;
    }
    if (entry.pending_since == 0)
      entry.pending_since = tick;
    c.since = entry.pending_since;
    cands.push_back(std::move(c));
  }
  std::sort(cands.begin(), cands.end(), [](const candidate& a, const candidate& b) {
    return a.since != b.since ? a.since < b.since : a.id < b.id;
  });

  std::vector<msg_state> packets;
  std::vector<msg_state> large;
  if (cands.empty() && !ack_only_if_empty)
    return packets;
  const size_t header = 24; // version, kind, seq, ack, bits, host time, count (upper bound)
  auto start = [&](std::vector<msg_state>& list) -> msg_state& {
    msg_state& m = list.emplace_back();
    m.seq = p.next_seq;
    p.next_seq = static_cast<uint16_t>(p.next_seq + 1);
    if (p.next_seq == 0)
      p.next_seq = 1;
    m.ack = p.received.any() ? p.received.latest() : 0;
    m.ack_bits = p.received.any() ? p.received.bits() : 0;
    m.host_time = host_time;
    p.in_flight[m.seq].clear();
    return m;
  };
  size_t used = header;
  msg_state* cur = &start(packets);
  for (auto& c : cands) {
    net_object_values ov;
    ov.id = c.id;
    ov.epoch = c.o->epoch;
    size_t base = encoded_size(ov);
    for (const tracked_field* f : c.fields) {
      net_field_value fv;
      fv.component = f->ref.component;
      fv.key = f->ref.field;
      fv.change_seq = f->change_seq;
      if (!decode_value(f->last, fv.value))
        continue;
      net_object_values one;
      one.id = ov.id;
      one.epoch = ov.epoch;
      one.fields.push_back(fv);
      const size_t fsize = encoded_size(one) - base + 1; // +1: the count varint may grow
      if (header + base + fsize > max_payload) {
        const uint64_t slot = field_slot(fv.component, fv.key);
        auto& sent = p.objects[c.id].large_sent;
        if (auto s = sent.find(slot); s != sent.end() && tick - s->second < kLargeResendTicks)
          continue;
        sent[slot] = tick;
        msg_state& m = start(large);
        m.reliable = true;
        p.in_flight[m.seq].push_back({c.id, slot, fv.change_seq});
        m.objects.push_back(std::move(one));
        ++counters_.fields_sent;
        continue;
      }
      if (used + (ov.fields.empty() ? base : 0) + fsize > max_payload) {
        if (!ov.fields.empty()) {
          cur->objects.push_back(ov);
          ov.fields.clear();
        }
        if (static_cast<int>(packets.size()) >= max_packets)
          goto done;
        cur = &start(packets);
        used = header;
      }
      if (ov.fields.empty())
        used += base;
      used += fsize;
      p.in_flight[cur->seq].push_back({c.id, field_slot(fv.component, fv.key), fv.change_seq});
      ov.fields.push_back(std::move(fv));
      ++counters_.fields_sent;
    }
    if (!ov.fields.empty())
      cur->objects.push_back(std::move(ov));
  }
done:
  std::move(large.begin(), large.end(), std::back_inserter(packets));
  // Keep the in-flight window bounded: anything 64 sequences old is lost.
  while (p.in_flight.size() > 64)
    p.in_flight.erase(p.in_flight.begin());
  return packets;
}

void replicator::on_ack(peer_replication& p, uint16_t ack, uint32_t ack_bits) {
  if (ack == 0 && ack_bits == 0)
    return;
  for (uint16_t seq : ack_window::acknowledged(ack, ack_bits)) {
    auto it = p.in_flight.find(seq);
    if (it == p.in_flight.end())
      continue;
    for (const auto& s : it->second) {
      auto oit = p.objects.find(s.id);
      if (oit == p.objects.end())
        continue;
      uint32_t& acked = oit->second.acked[s.slot];
      acked = std::max(acked, s.change_seq);
      oit->second.large_sent.erase(s.slot);
    }
    p.in_flight.erase(it);
  }
}

// ── Apply ──────────────────────────────────────────────────────────────────

bool replicator::apply(const std::vector<net_object_values>& objects, uint64_t host_time,
    const std::function<bool(const tracked_object& o, const net_field_value& f)>& accept,
    const std::function<bool(tracked_object& o, tracked_field& f, const field& value, uint64_t host_time)>& interpolate,
    bool snapshot) {
  bool all_known = true;
  for (const auto& ov : objects) {
    tracked_object* o = find(ov.id);
    if (!o || !o->obj) {
      all_known = false;
      counters_.fields_dropped += ov.fields.size();
      continue;
    }
    if (snapshot) {
      o->epoch = ov.epoch;
    } else if (ov.epoch != o->epoch) {
      // A newer epoch: the ownership change has not reached us yet.
      if (static_cast<int8_t>(ov.epoch - o->epoch) > 0)
        all_known = false;
      counters_.fields_dropped += ov.fields.size();
      continue;
    }
    for (const auto& fv : ov.fields) {
      const uint64_t slot = field_slot(fv.component, fv.key);
      tracked_field* tf = nullptr;
      for (auto& f : o->fields)
        if (field_slot(f.ref.component, f.ref.field) == slot)
          tf = &f;
      if (!tf && layout_signature(*o->obj) != o->signature) {
        // A component added this frame (component_added just applied).
        o->signature = layout_signature(*o->obj);
        refresh_fields(*o);
        for (auto& f : o->fields)
          if (field_slot(f.ref.component, f.ref.field) == slot)
            tf = &f;
      }
      if (!tf) {
        // A NetVar the local map does not have yet; other fields must exist.
        if (fv.component.id != kNetVarComponent || !net_map(*o->obj, true)) {
          ++counters_.fields_dropped;
          continue;
        }
        tracked_field f;
        f.ref = replicated_field_ref{fv.component, fv.key, false};
        o->fields.push_back(std::move(f));
        tf = &o->fields.back();
      }
      if (!accept(*o, fv)) {
        ++counters_.fields_dropped;
        continue;
      }
      if (fv.change_seq < tf->change_seq || (!snapshot && fv.change_seq == tf->change_seq && !tf->last.empty()))
        continue; // older or duplicate
      // An interpolated field shows a blend, not the last value: no check.
      const bool interpolating = tf->ref.interpolated && o->net && o->net->interpolate();
      if (!interpolating && !tf->last.empty()) {
        if (encode_current(*o->obj, tf->ref) != tf->last && !tf->warned) {
          tf->warned = true;
          ++counters_.local_write_warnings;
          const std::string comp = tf->ref.component.id == 0 ? std::string{"Object"}
              : tf->ref.component.id == kNetVarComponent ? std::string{"net"}
                                                           : name_of(tf->ref.component);
          log_warning(kLogNet, "local write to replicated field " + comp + "." + name_of(tf->ref.field) +
                                   " discarded: this app is not its authority");
        }
      }
      if (!(interpolating && interpolate && interpolate(*o, *tf, fv.value, host_time)))
        write_value(*o->obj, tf->ref, fv.value);
      net_writer w;
      w.field(fv.value);
      tf->last = w.release();
      tf->change_seq = fv.change_seq;
      ++counters_.fields_applied;
    }
    // A NetVar written above changes the layout signature: refresh now so
    // the next scan keeps the entries we just added.
    o->signature = layout_signature(*o->obj);
  }
  return all_known;
}

void replicator::reset_sequences(tracked_object& o) {
  for (auto& f : o.fields)
    f.change_seq = 0;
  for (auto& [pid, p] : peers_) {
    auto it = p.objects.find(o.id);
    if (it == p.objects.end())
      continue;
    for (auto& [slot, acked] : it->second.acked)
      acked = 0;
  }
}

// ── Field access ───────────────────────────────────────────────────────────

dynamic* replicator::holder(object& obj, const replicated_field_ref& ref) {
  if (ref.component.id == 0)
    return &obj;
  if (ref.component.id == kNetVarComponent)
    return net_map(obj);
  return obj.find_component(ref.component);
}

std::vector<std::byte> replicator::encode_current(object& obj, const replicated_field_ref& ref) {
  net_writer w;
  dynamic* h = holder(obj, ref);
  const field* f = h ? h->findField(ref.field) : nullptr;
  if (f)
    w.field(*f);
  else
    w.field(field{std::monostate{}});
  return w.release();
}

void replicator::write_value(object& obj, const replicated_field_ref& ref, const field& value) {
  dynamic* h = holder(obj, ref);
  if (!h || value.is<std::monostate>())
    return;
  if (auto* pose = dynamic_cast<pose_component*>(h)) {
    if (ref.field == "position"_key && value.is<std::vector<float>>() && value.as<std::vector<float>>().size() >= 2) {
      const auto& v = value.as<std::vector<float>>();
      if (v.size() >= 3)
        pose->set_position(v[0], v[1], v[2]);
      else
        pose->set_position(v[0], v[1]); // an older peer: keep z

      return;
    }
    if (ref.field == "scale"_key && value.is<std::vector<float>>() && value.as<std::vector<float>>().size() >= 2) {
      const auto& v = value.as<std::vector<float>>();
      pose->set_scale(v[0], v[1]);
      return;
    }
    if (ref.field == "rotation"_key && value.is<float>()) {
      pose->set_rotation(value.as<float>());
      return;
    }
  }
  (*h)[ref.field] = value;
  if (auto* comp = dynamic_cast<component*>(h))
    comp->note_field_write(ref.field);
}

} // namespace bdg::genie
