// MIT License © 2026 Binary Dice Games
/// @file network_manager.cpp
/// @brief network_manager: replication, spawns, ownership and its bison
///        methods (spec/39_networking/DESIGN.md sections 8-10 and 13).
///        The session side (handshake, joins, links) is net_session.cpp.
#include "src/net/network_manager.hpp"

#include "src/packaging/vfs.hpp"

#include "src/events/event_manager.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/ref_param.hpp"
#include "src/scene/scene.hpp"
#include "src/server/scene_manager.hpp"

#include "src/rmi/shared/ids.hpp"

#include <algorithm>
#include <chrono>
#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr const char* kLogNet = "net";

int64_t steady_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

/// Pre-order walk of @p root's subtree.
void preorder(object& root, const std::function<void(object&)>& fn) {
  fn(root);
  auto* children = root.findField<dynamic_ptr>("children"_key);
  if (!children || !*children)
    return;
  (*children)->forEachChild<object>([&](key_t, object& child) { preorder(child, fn); });
}

network_component* net_of(object& obj) {
  return dynamic_cast<network_component*>(obj.find_component("NetworkComponent"_key));
}

/// The collection holding @p obj (its parent's "children" or its layer's
/// "objects") and its entry key there.
struct holder_slot {
  dynamic* owner = nullptr;
  key_t field{0U};
  key_t entry{0U};
  dynamic_ptr ptr;
};

holder_slot slot_of(object& obj) {
  holder_slot out;
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  if (!ud)
    return out;
  auto look = [&](dynamic& owner, key_t field_name) {
    auto* coll = owner.findField<dynamic_ptr>(field_name);
    if (!coll || !*coll)
      return false;
    bool found = false;
    (*coll)->forEach([&](key_t k, const field& f) {
      if (!found && f.is<dynamic_ptr>() && f.as<dynamic_ptr>().get() == &obj) {
        found = true;
        out.owner = &owner;
        out.field = field_name;
        out.entry = k;
        out.ptr = f.as<dynamic_ptr>();
      }
    });
    return found;
  };
  if (ud->parent != nullptr && look(*ud->parent, "children"_key))
    return out;
  if (ud->owning_layer != nullptr)
    look(*ud->owning_layer, "objects"_key);
  return out;
}

layer* find_layer(scene& sc, key_t key) {
  layer* out = nullptr;
  sc.for_each_layer_ordered([&](key_t k, layer& l) {
    if (k == key)
      out = &l;
  });
  return out;
}

key_t key_of_layer(const scene& sc, const layer* lyr) {
  key_t out{0U};
  sc.for_each_layer_ordered([&](key_t k, layer& l) {
    if (&l == lyr)
      out = k;
  });
  return out;
}

/// A key not used yet in @p owner's collection @p field_name.
key_t free_entry(dynamic& owner, key_t field_name, key_t wanted) {
  auto* coll = owner.findField<dynamic_ptr>(field_name);
  if (!coll || !*coll || !(*coll)->findField(wanted))
    return wanted;
  for (uint32_t n = 1;; ++n) {
    const key_t k{(wanted.id * 31u + n) | 0x80000000u};
    if (!(*coll)->findField(k))
      return k;
  }
}

int depth_of(const object& obj) {
  int d = 0;
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  for (object* p = ud ? ud->parent : nullptr; p != nullptr;) {
    ++d;
    auto pud = std::dynamic_pointer_cast<object_parent>(p->getUserdata());
    p = pud ? pud->parent : nullptr;
  }
  return d;
}

std::vector<uint32_t> component_keys(const object& obj) {
  std::vector<uint32_t> out;
  if (const field* comps = obj.findField("components"_key); comps && comps->is<dynamic_ptr>() && comps->as<dynamic_ptr>())
    comps->as<dynamic_ptr>()->forEach([&](key_t k, const field& f) {
      if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>())
        out.push_back(k.id);
    });
  std::sort(out.begin(), out.end());
  return out;
}

std::optional<std::vector<float>> as_floats(const field& v) {
  if (v.is<float>())
    return std::vector<float>{v.as<float>()};
  if (v.is<std::vector<float>>())
    return v.as<std::vector<float>>();
  return std::nullopt;
}

} // namespace

// ── network_component_host adapter ─────────────────────────────────────────

class network_manager::host_adapter : public network_component_host {
 public:
  explicit host_adapter(network_manager& mgr) : mgr_(mgr) {}
  bool component_is_authority(const object& obj) const override { return mgr_.is_authority(obj); }
  bool component_is_owner(const object& obj) const override { return mgr_.is_owner(obj); }
  void component_request_ownership(const object& obj) override { mgr_.request_ownership(obj); }

 private:
  network_manager& mgr_;
};

// ── Construction ───────────────────────────────────────────────────────────

network_manager_ptr network_manager::instantiate(net_services services) {
  return std::make_shared<network_manager>(
      dynamic::instantiate("genie"_key, "__GenieNetworkManager"_key), std::move(services));
}

network_manager::network_manager(dynamic&& base, net_services services)
    : dynamic(std::move(base)), svc_(std::move(services)), adapter_(std::make_shared<host_adapter>(*this)) {
  settings_ = svc_.settings ? *svc_.settings : net_settings::from_config();
  if (!svc_.clock)
    svc_.clock = steady_ms;
  if (svc_.scenes) {
    // The token outlives nothing: a guard left behind by a destroyed
    // manager (replaced in its context) is a no-op.
    std::weak_ptr<int> alive = guard_token_;
    svc_.scenes->set_switch_guard([this, alive](key_t) {
      if (alive.expired())
        return;
      if (state_ != net_state::offline && state_ != net_state::hosting && !applying_)
        throw std::runtime_error("only the network host changes the scene while connected");
    });
  }
}

network_manager::~network_manager() = default;

int64_t network_manager::now() const {
  return svc_.clock();
}

int64_t network_manager::host_time() const {
  return is_host() ? now() : now() + clock_.offset();
}

// ── Authority ──────────────────────────────────────────────────────────────

uint8_t network_manager::object_authority(const tracked_object& o) const {
  // The values the last scan (or ownership change) saw: `net` may be gone.
  if (!o.owner_authority)
    return kHostPeer;
  return peer_of_owner(o.owner);
}

uint8_t network_manager::field_authority(const tracked_object& o, const tracked_field& f) const {
  if (f.ref.component.id == kNetVarComponent) {
    // Per-variable authority from the declaring class (DESIGN 12.3),
    // cached for when the object is gone.
    uint8_t role = f.role;
    if (o.obj && netvar_role_) {
      role = netvar_role_(*o.obj, f.ref.field);
      const_cast<tracked_field&>(f).role = role;
    }
    if (role == 1)
      return kHostPeer;
    if (role == 2)
      return o.owner_authority ? peer_of_owner(o.owner) : kHostPeer;
  }
  return object_authority(o);
}

bool network_manager::linked_directly(uint8_t a, uint8_t b) const {
  if (a == b)
    return true;
  if (a == kHostPeer || b == kHostPeer)
    return true;
  if (mode_ != net_mode::p2p)
    return false;
  if (a == local_peer_ || b == local_peer_) {
    const net_peer* p = find_peer(a == local_peer_ ? b : a);
    return p && p->link_up;
  }
  if (local_peer_ == kHostPeer) {
    const net_peer* pa = find_peer(a);
    return pa && pa->direct.count(b) != 0;
  }
  return false;
}

bool network_manager::provides_object(const tracked_object& o, uint8_t peer) const {
  const uint8_t a = object_authority(o);
  if (peer == a || peer == local_peer_)
    return false;
  if (a == local_peer_)
    return local_peer_ == kHostPeer || linked_directly(local_peer_, peer);
  if (local_peer_ == kHostPeer)
    return !linked_directly(a, peer);
  return false;
}

bool network_manager::provides_field(const tracked_object& o, const tracked_field& f, uint8_t peer) const {
  const uint8_t a = field_authority(o, f);
  if (peer == a || peer == local_peer_)
    return false;
  if (o.predicted && peer == peer_of_owner(o.owner) && owned_by_prediction(o, f.ref.component, f.ref.field))
    return false;
  if (a == local_peer_)
    return local_peer_ == kHostPeer || linked_directly(local_peer_, peer);
  if (local_peer_ == kHostPeer)
    return !linked_directly(a, peer);
  return false;
}

bool network_manager::provides_spawn(const tracked_object& o, uint8_t peer) const {
  // The host creates objects for other owners (`owner=`): nobody else has
  // them yet, so it spawns them on every peer, the owner included.
  if (o.runtime && local_peer_ == kHostPeer && o.id.origin == kHostPeer && peer != local_peer_)
    return true;
  return provides_object(o, peer);
}

replicator_policy network_manager::policy() const {
  replicator_policy p;
  p.local_peer = local_peer_;
  p.field_authority = [this](const tracked_object& o, const tracked_field& f) { return field_authority(o, f); };
  p.provides = [this](const tracked_object& o, const tracked_field& f, uint8_t peer) {
    return provides_field(o, f, peer);
  };
  return p;
}

net_id network_manager::id_of(const object& obj) const {
  auto* self = const_cast<network_manager*>(this);
  if (tracked_object* o = self->repl_.find_local(obj.id().id))
    return o->id;
  return net_id{};
}

uint8_t network_manager::owner_peer(const object& obj) const {
  if (state_ == net_state::offline)
    return local_peer_;
  auto* nc = net_of(const_cast<object&>(obj));
  if (!nc || !(nc->owner_authority() || (nc->predicted() && find_simulation(obj))))
    return kHostPeer;
  return peer_of_owner(nc->owner());
}

object* network_manager::object_of(const net_id& id) const {
  auto* self = const_cast<network_manager*>(this);
  tracked_object* o = self->repl_.find(id);
  return o ? o->obj : nullptr;
}

bool network_manager::is_authority(const object& obj) const {
  if (state_ == net_state::offline)
    return true;
  auto* self = const_cast<network_manager*>(this);
  tracked_object* o = self->repl_.find_local(obj.id().id);
  if (!o) {
    auto* nc = net_of(const_cast<object&>(obj));
    if (!nc)
      return true; // not networked: local
    tracked_object tmp;
    tmp.owner_authority = nc->owner_authority();
    tmp.owner = nc->owner();
    return object_authority(tmp) == local_peer_;
  }
  return object_authority(*o) == local_peer_;
}

bool network_manager::is_owner(const object& obj) const {
  if (state_ == net_state::offline)
    return true;
  auto* nc = net_of(const_cast<object&>(obj));
  if (!nc)
    return true;
  // A Predicted object without a simulation behaves as Server.
  if (!(nc->owner_authority() || (nc->predicted() && find_simulation(obj))))
    return local_peer_ == kHostPeer;
  return peer_of_owner(nc->owner()) == local_peer_;
}

bool network_manager::is_remote(const object& obj) const {
  if (state_ == net_state::offline)
    return false;
  auto* self = const_cast<network_manager*>(this);
  tracked_object* o = self->repl_.find_local(obj.id().id);
  return o && object_authority(*o) != local_peer_ && !predicting(*o);
}

void network_manager::request_ownership(const object& obj) {
  if (state_ == net_state::offline)
    return;
  tracked_object* o = repl_.find_local(obj.id().id);
  if (!o)
    throw std::runtime_error("request_ownership: the object is not networked");
  if (local_peer_ == kHostPeer) {
    if (o->net && (o->owner_authority || o->predicted))
      change_owner(*o, kHostPeer);
    return;
  }
  send_to(kHostPeer, net_channel::reliable, encode(msg_kind::ownership_request, msg_object_ref{o->id}));
}

void network_manager::set_owner(const object& obj, uint8_t peer) {
  if (state_ == net_state::offline) {
    if (auto* nc = net_of(const_cast<object&>(obj)))
      nc->set_owner(peer);
    return;
  }
  if (local_peer_ != kHostPeer)
    throw std::runtime_error("set_owner: only the network host assigns owners");
  if (peer != kHostPeer && !find_peer(peer))
    throw std::runtime_error("set_owner: unknown peer " + std::to_string(peer));
  tracked_object* o = repl_.find_local(obj.id().id);
  if (!o) {
    // Created this frame and not tracked yet: its spawn carries the owner.
    auto* nc = net_of(const_cast<object&>(obj));
    if (!nc)
      throw std::runtime_error("set_owner: the object is not networked");
    nc->set_owner(peer == kHostPeer ? 0 : peer);
    return;
  }
  change_owner(*o, peer);
}

void network_manager::change_owner(tracked_object& o, uint8_t peer) {
  if (!o.net)
    return;
  o.net->set_owner(peer == kHostPeer ? 0 : peer);
  o.owner = o.net->owner();
  o.epoch = static_cast<uint8_t>(o.epoch + 1);
  repl_.reset_sequences(o);
  if (o.predicted) {
    // The host stays the authority, so nothing changes by itself: resend
    // what the previous owner was taking from state acks.
    for (auto& f : o.fields)
      f.change_seq = tick_ + 1;
    predicted_.erase(o.id);
  }
  if (object_authority(o) == local_peer_)
    interp_.forget(o.id);
  send_all(net_channel::reliable, encode(msg_ownership_changed{o.id, peer, o.epoch}));
}

void network_manager::handle_ownership_request(uint8_t from, const net_id& id) {
  if (local_peer_ != kHostPeer)
    return violation(from, "ownership_request to a non-host");
  tracked_object* o = repl_.find(id);
  if (!o || !o->net)
    return violation(from, "ownership_request for an unknown object");
  if (!o->owner_authority)
    return; // Server authority objects stay with the host
  if (object_authority(*o) == from)
    return;
  change_owner(*o, from);
}

void network_manager::handle_ownership_changed(uint8_t from, const msg_ownership_changed& m) {
  if (from != kHostPeer)
    return violation(from, "ownership_changed from a non-host");
  tracked_object* o = repl_.find(m.id);
  if (!o || !o->net)
    return;
  o->net->set_owner(m.owner == kHostPeer ? 0 : m.owner);
  o->owner = o->net->owner();
  o->epoch = m.epoch;
  repl_.reset_sequences(*o);
  predicted_.erase(o->id);
  if (predicting(*o))
    interp_.forget(o->id);
  if (object_authority(*o) == local_peer_) {
    interp_.forget(o->id);
    // Our displayed values become the baseline of the new sequence space.
    for (auto& f : o->fields)
      f.last = replicator::encode_current(*o->obj, f.ref);
  }
}

void network_manager::apply_owner_leave(uint8_t peer) {
  std::vector<net_id> destroy;
  for (auto& [id, o] : repl_.objects()) {
    if (!o.net || !(o.owner_authority || o.predicted) || peer_of_owner(o.owner) != peer)
      continue;
    if (o.net->transfer_to_host_on_leave())
      change_owner(o, kHostPeer);
    else
      destroy.push_back(id);
  }
  // Roots only: destroying a parent removes its networked children.
  for (const net_id& id : destroy) {
    tracked_object* o = repl_.find(id);
    if (!o || !o->obj)
      continue;
    send_all(net_channel::reliable, encode(msg_kind::destroy, msg_object_ref{id}), peer);
    remove_local(*o->obj);
  }
}

// ── Scene structure ────────────────────────────────────────────────────────

void network_manager::remove_local(object& obj) {
  std::vector<uint32_t> ids;
  preorder(obj, [&](object& n) { ids.push_back(n.id().id); });
  for (uint32_t lid : ids) {
    if (tracked_object* o = repl_.find_local(lid)) {
      interp_.forget(o->id);
      predicted_.erase(o->id);
      repl_.forget(o->id);
    }
  }
  holder_slot slot = slot_of(obj);
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  dynamic_ptr keep = slot.ptr; // obj stays alive until the end of this call
  if (ud && ud->owning_layer)
    ud->owning_layer->remove_subtree(obj);
  if (slot.owner)
    remove_collection_entry(*slot.owner, slot.field, slot.entry);
  if (auto sc = scene_.lock())
    sc->unindex_subtree(obj);
}

net_parent_ref network_manager::where_of(const object& obj) const {
  net_parent_ref where;
  holder_slot slot = slot_of(const_cast<object&>(obj));
  where.entry = slot.entry;
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  if (ud && ud->parent) {
    const net_id pid = id_of(*ud->parent);
    if (pid.valid()) {
      where.has_parent = true;
      where.parent = pid;
      return where;
    }
    auto* self = const_cast<network_manager*>(this);
    if (self->repl_.scene_file_object(ud->parent->id().id)) {
      where.has_parent = true;
      where.parent = net_id{0, ud->parent->id().id};
      return where;
    }
  }
  if (auto sc = scene_.lock(); sc && ud)
    where.layer = key_of_layer(*sc, ud->owning_layer);
  return where;
}

bool network_manager::place(object& obj, const net_parent_ref& where, dynamic_ptr holder) {
  auto sc = scene_.lock();
  if (!sc)
    return false;
  layer* lyr = nullptr;
  if (where.has_parent) {
    object* parent = object_of(where.parent);
    if (!parent && where.parent.origin == 0)
      parent = sc->find_object(key_t{where.parent.serial});
    if (!parent)
      return false;
    parent->add_child(free_entry(*parent, "children"_key, where.entry), std::move(holder));
    auto pud = std::dynamic_pointer_cast<object_parent>(parent->getUserdata());
    lyr = pud ? pud->owning_layer : nullptr;
  } else {
    lyr = find_layer(*sc, where.layer);
    if (!lyr)
      return false;
    lyr->add_object(free_entry(*lyr, "objects"_key, where.entry), std::move(holder));
  }
  if (lyr)
    lyr->mark_dirty(obj);
  sc->index_subtree(obj);
  return true;
}

msg_spawn network_manager::make_spawn(const tracked_object& root) const {
  msg_spawn m;
  m.id = root.id;
  m.owner = wire_owner(root);
  m.where = where_of(*root.obj);
  auto* self = const_cast<network_manager*>(this);
  preorder(*root.obj, [&](object& n) {
    if (tracked_object* t = self->repl_.find_local(n.id().id))
      m.subtree_ids.push_back(t->id);
  });
  m.subtree = slot_of(*root.obj).ptr;
  if (auto it = spawn_keys_.find(root.local_id); it != spawn_keys_.end())
    m.key = it->second;
  return m;
}

// ── Scan and send ──────────────────────────────────────────────────────────

void network_manager::scan() {
  auto sc = scene_.lock();
  if (!sc)
    return;
  scan_result res = repl_.scan(*sc, policy(), [this](object& obj, network_component& nc) {
    if (!nc.owner_authority()) {
      if (local_peer_ != kHostPeer) {
        log_error(kLogNet, "'" + obj.get_as<std::string>("name"_key, std::string{}) +
                               "': only the network host spawns Server-authority networked objects");
        return false;
      }
      return true;
    }
    if (local_peer_ != kHostPeer)
      nc.set_owner(local_peer_);
    return true;
  });
  for (object* obj : res.rejected)
    remove_local(*obj);
  handle_vanished(res.vanished);
  warn_unsimulated();
  for (auto& [id, o] : repl_.objects())
    if (o.net)
      o.net->set_host(adapter_);
}

void network_manager::handle_vanished(std::vector<tracked_object>& vanished) {
  for (auto& o : vanished) {
    interp_.forget(o.id);
    predicted_.erase(o.id);
    const uint8_t a = object_authority(o);
    if (a != local_peer_ && local_peer_ != kHostPeer) {
      log_warning(kLogNet, "a networked object this app is not authority for was destroyed locally");
      continue;
    }
    if (a != local_peer_) {
      // The host removed someone else's object: allowed (DESIGN 10.3);
      // tell everyone, its authority included.
      send_all(net_channel::reliable, encode(msg_kind::destroy, msg_object_ref{o.id}));
      continue;
    }
    for (auto& [pid, p] : peers_)
      if (p.ready || local_peer_ != kHostPeer)
        if (provides_object(o, pid))
          send_to(pid, net_channel::reliable, encode(msg_kind::destroy, msg_object_ref{o.id}));
  }
}

void network_manager::send_spawns() {
  // Roots this app provides, parent before child.
  std::vector<tracked_object*> roots;
  for (auto& [id, o] : repl_.objects())
    if (o.obj && (!o.runtime || o.spawn_root == o.id))
      roots.push_back(&o);
  std::sort(roots.begin(), roots.end(), [](const tracked_object* a, const tracked_object* b) {
    const int da = depth_of(*a->obj);
    const int db = depth_of(*b->obj);
    return da != db ? da < db : a->id < b->id;
  });
  for (auto& [pid, p] : peers_) {
    const bool receives = local_peer_ == kHostPeer ? p.ready : p.link_up;
    if (!receives)
      continue;
    peer_replication& rp = repl_.peer(pid);
    for (tracked_object* o : roots) {
      auto& entry = rp.objects[o->id];
      if (entry.st != peer_replication::status::unknown || !provides_spawn(*o, pid))
        continue;
      if (!o->runtime) {
        // Scene-file objects exist everywhere: send every value once.
        static const std::unordered_map<uint64_t, uint32_t> nothing;
        repl_.mark_ready(rp, *o, &nothing);
        continue;
      }
      msg_spawn m = make_spawn(*o);
      if (!m.subtree)
        continue;
      for (const net_id& sid : m.subtree_ids) {
        tracked_object* t = repl_.find(sid);
        if (!t)
          continue;
        auto& e = rp.objects[sid];
        if (e.st == peer_replication::status::ready)
          continue;
        e.st = peer_replication::status::spawn_sent;
        e.at_spawn.clear();
        for (const auto& f : t->fields)
          e.at_spawn[field_slot(f.ref.component, f.ref.field)] = f.change_seq;
      }
      send_to(pid, net_channel::reliable, encode(m));
      if (o->epoch != 0)
        send_to(pid, net_channel::reliable, encode(msg_ownership_changed{o->id, wire_owner(*o), o->epoch}));
    }
  }
}

void network_manager::record_file_components(const scene& file) {
  file_components_.clear();
  file.for_each_layer_ordered([&](key_t, layer& lyr) {
    lyr.for_each_descendant([&](object& obj) { file_components_[obj.id().id] = component_keys(obj); });
  });
}

void network_manager::send_component_diffs(uint8_t peer) {
  std::vector<const tracked_object*> file_objects;
  for (auto& [id, o] : repl_.objects())
    if (o.obj && !o.runtime && file_components_.count(o.obj->id().id))
      file_objects.push_back(&o);
  std::sort(file_objects.begin(), file_objects.end(),
      [](const tracked_object* a, const tracked_object* b) { return a->id < b->id; });
  for (const tracked_object* o : file_objects) {
    const std::vector<uint32_t>& was = file_components_[o->obj->id().id];
    const std::vector<uint32_t> now = component_keys(*o->obj);
    std::vector<uint32_t> added;
    std::vector<uint32_t> removed;
    std::set_difference(now.begin(), now.end(), was.begin(), was.end(), std::back_inserter(added));
    std::set_difference(was.begin(), was.end(), now.begin(), now.end(), std::back_inserter(removed));
    for (uint32_t k : added) {
      component* c = o->obj->find_component(key_t{k});
      if (!c || dynamic_cast<network_component*>(c))
        continue;
      auto* comps = o->obj->findField<dynamic_ptr>("components"_key);
      field* f = (comps && *comps) ? (*comps)->findField(key_t{k}) : nullptr;
      if (f && f->is<dynamic_ptr>() && f->as<dynamic_ptr>())
        send_to(peer, net_channel::reliable, encode(msg_component_added{o->id, key_t{k}, f->as<dynamic_ptr>()}));
    }
    for (uint32_t k : removed)
      send_to(peer, net_channel::reliable, encode(msg_component_removed{o->id, key_t{k}}));
  }
}

void network_manager::send_structure() {
  auto sc = scene_.lock();
  if (!sc)
    return;
  for (auto& [id, o] : repl_.objects()) {
    if (!o.obj)
      continue;
    auto ud = std::dynamic_pointer_cast<object_parent>(o.obj->getUserdata());
    const void* parent = ud ? ud->parent : nullptr;
    const void* lyr = ud ? ud->owning_layer : nullptr;
    std::vector<uint32_t> comps = component_keys(*o.obj);
    if (o.last_layer == nullptr) {
      o.last_parent = parent;
      o.last_layer = lyr;
      o.component_keys = std::move(comps);
      continue;
    }
    const bool moved = parent != o.last_parent || lyr != o.last_layer;
    const bool comps_changed = comps != o.component_keys;
    if (!moved && !comps_changed)
      continue;
    std::vector<uint32_t> added;
    std::vector<uint32_t> removed;
    std::set_difference(comps.begin(), comps.end(), o.component_keys.begin(), o.component_keys.end(),
        std::back_inserter(added));
    std::set_difference(o.component_keys.begin(), o.component_keys.end(), comps.begin(), comps.end(),
        std::back_inserter(removed));
    o.last_parent = parent;
    o.last_layer = lyr;
    o.component_keys = comps;
    for (auto& [pid, p] : peers_) {
      peer_replication* rp = repl_.find_peer(pid);
      auto it = rp ? rp->objects.find(id) : decltype(rp->objects.end()){};
      if (!rp || it == rp->objects.end() || it->second.st == peer_replication::status::unknown)
        continue;
      if (!provides_object(o, pid))
        continue;
      if (moved)
        send_to(pid, net_channel::reliable, encode(msg_reparent{id, where_of(*o.obj)}));
      for (uint32_t k : added) {
        component* c = o.obj->find_component(key_t{k});
        if (!c || dynamic_cast<network_component*>(c))
          continue;
        auto* comps_coll = o.obj->findField<dynamic_ptr>("components"_key);
        dynamic_ptr ptr;
        if (comps_coll && *comps_coll)
          if (field* f = (*comps_coll)->findField(key_t{k}); f && f->is<dynamic_ptr>())
            ptr = f->as<dynamic_ptr>();
        if (ptr)
          send_to(pid, net_channel::reliable, encode(msg_component_added{id, key_t{k}, ptr}));
      }
      for (uint32_t k : removed)
        send_to(pid, net_channel::reliable, encode(msg_component_removed{id, key_t{k}}));
    }
  }
}

void network_manager::send_state_packets() {
  if (!driver_)
    return;
  const size_t max_payload = driver_->max_unreliable_payload();
  const replicator_policy pol = policy();
  for (auto& [pid, p] : peers_) {
    const bool receives = local_peer_ == kHostPeer ? p.ready : p.link_up;
    if (!receives || p.link == 0)
      continue;
    peer_replication& rp = repl_.peer(pid);
    auto packets = repl_.build_packets(rp, pol, tick_, static_cast<uint64_t>(std::max<int64_t>(0, host_time())),
        max_payload, settings_.max_packets_per_tick, p.owe_ack);
    p.owe_ack = false;
    for (const auto& m : packets) {
      auto bytes = encode(m);
      rp.bytes_out += bytes.size();
      driver_->send(p.link, m.reliable ? net_channel::reliable : net_channel::unreliable, bytes);
    }
  }
}

void network_manager::send() {
  if (state_ == net_state::offline || !driver_)
    return;
  const int64_t t = now();
  const float rate = std::max(1.0f, settings_.tick_rate);
  if (last_send_ms_ != 0 && static_cast<float>(t - last_send_ms_) < 1000.0f / rate - 0.5f)
    return;
  last_send_ms_ = t;
  ++tick_;
  if (state_ == net_state::hosting || state_ == net_state::connected) {
    scan();
    repl_.compare(policy(), tick_);
    send_structure();
    send_spawns();
  }
  send_state_packets();
  send_predicted_states();
  send_pings();
  check_timeouts();
  if (state_ == net_state::offline)
    flush_events(); // the session timed out: no receive() follows to deliver session_ended
}

void network_manager::keep_alive() {
  if (state_ == net_state::offline || !driver_)
    return;
  driver_->poll(held_events_); // also what sends the pings on their way
  send_pings();
}

void network_manager::debug_step(double sim_dt) {
  receive();
  update_display();
  if (sim_dt > 0.0)
    simulate(sim_dt);
  last_send_ms_ = 0;
  send();
}

void network_manager::update_display() {
  if (state_ == net_state::offline || interp_.empty())
    return;
  const int64_t render_time = host_time() - static_cast<int64_t>(settings_.interp_delay_ms);
  const interp_settings is{settings_.max_extrapolation_ms, settings_.snap_distance};
  for (auto& [id, o] : repl_.objects()) {
    if (!o.obj)
      continue;
    for (auto& f : o.fields) {
      if (!f.ref.interpolated)
        continue;
      auto v = interp_.sample(id, field_slot(f.ref.component, f.ref.field), render_time, is);
      if (!v)
        continue;
      if (v->size() == 1)
        replicator::write_value(*o.obj, f.ref, field{(*v)[0]});
      else
        replicator::write_value(*o.obj, f.ref, field{*v});
    }
  }
}

// ── Received structure ─────────────────────────────────────────────────────

void network_manager::handle_spawn(uint8_t from, std::span<const std::byte> data) {
  msg_spawn m;
  if (!decode(data, m) || !m.subtree)
    return violation(from, "malformed spawn");
  auto* root = dynamic_cast<object*>(m.subtree.get());
  if (!root)
    return violation(from, "spawn of something that is not an object");
  const auto reply = [&] {
    send_to(from, net_channel::reliable, encode(msg_kind::spawned, msg_object_ref{m.id}));
    if (from != kHostPeer && local_peer_ != kHostPeer)
      send_to(kHostPeer, net_channel::reliable, encode(msg_kind::spawned, msg_object_ref{m.id}));
  };
  if (repl_.find(m.id)) {
    reply(); // already known (snapshot, or relayed and direct)
    return;
  }
  auto* root_nc = net_of(*root);
  if (!root_nc)
    return violation(from, "spawn without a NetworkComponent");
  if (from != kHostPeer) {
    // Only the host relays others' objects or spawns Server authority.
    if (m.id.origin != from || !root_nc->owner_authority() || m.owner != from)
      return violation(from, "spawn not allowed for this peer");
  }
  // Fresh local ids; networked objects take the listed net ids in pre-order.
  std::vector<std::pair<object*, network_component*>> networked;
  preorder(*root, [&](object& n) {
    n["id"_key] = rmi::shared::generate_id();
    if (auto* nc = net_of(n))
      networked.emplace_back(&n, nc);
  });
  if (networked.size() != m.subtree_ids.size() || networked.empty() || m.subtree_ids.front() != m.id)
    return violation(from, "spawn net ids do not match its subtree");
  root_nc->set_owner(m.owner == kHostPeer ? 0 : m.owner);
  // The object this app already shows as a predicted copy.
  std::optional<vec2> predicted_at;
  if (m.key.valid() && m.key.owner == local_peer_)
    predicted_at = take_local_spawn(m.key);
  if (!place(*root, m.where, m.subtree)) {
    ++dropped_messages_;
    log_warning(kLogNet, "spawn dropped: its parent is unknown here");
    return;
  }
  for (size_t i = 0; i < networked.size(); ++i) {
    if (repl_.find(m.subtree_ids[i]))
      continue;
    tracked_object& t = repl_.track(*networked[i].first, *networked[i].second, m.subtree_ids[i], true, m.id);
    t.net->set_host(adapter_);
    // The sender has it: never spawn it back.
    static const std::unordered_map<uint64_t, uint32_t> nothing;
    repl_.mark_ready(repl_.peer(from), t, &nothing);
  }
  if (predicted_at)
    hand_over_spawn(*root, *predicted_at);
  reply();
}

void network_manager::handle_spawned(uint8_t from, const msg_object_ref& m) {
  peer_replication* rp = repl_.find_peer(from);
  tracked_object* root = repl_.find(m.id);
  if (!rp || !root || !root->obj)
    return;
  preorder(*root->obj, [&](object& n) {
    tracked_object* t = repl_.find_local(n.id().id);
    if (!t)
      return;
    auto& e = rp->objects[t->id];
    if (e.st == peer_replication::status::ready)
      return;
    if (e.st == peer_replication::status::spawn_sent) {
      const auto at = e.at_spawn;
      repl_.mark_ready(*rp, *t, &at);
    } else {
      static const std::unordered_map<uint64_t, uint32_t> nothing;
      repl_.mark_ready(*rp, *t, &nothing); // got it from someone else
    }
  });
}

void network_manager::handle_destroy(uint8_t from, const net_id& id) {
  tracked_object* o = repl_.find(id);
  if (!o) {
    // A scene-file object that is not networked (join snapshot).
    if (from == kHostPeer && id.origin == 0)
      if (auto sc = scene_.lock())
        if (object* obj = sc->find_object(key_t{id.serial}))
          remove_local(*obj);
    return;
  }
  if (from != kHostPeer && object_authority(*o) != from)
    return violation(from, "destroy of an object it is not authority for");
  if (!o->obj)
    return;
  if (local_peer_ == kHostPeer) {
    const tracked_object copy = *o;
    for (auto& [pid, p] : peers_)
      if (pid != from && p.ready && provides_object(copy, pid))
        send_to(pid, net_channel::reliable, encode(msg_kind::destroy, msg_object_ref{id}));
  }
  remove_local(*o->obj);
}

void network_manager::handle_reparent(uint8_t from, const msg_reparent& m) {
  tracked_object* o = repl_.find(m.id);
  if (!o || !o->obj)
    return;
  if (from != kHostPeer && object_authority(*o) != from)
    return violation(from, "reparent of an object it is not authority for");
  holder_slot slot = slot_of(*o->obj);
  if (!slot.owner)
    return;
  dynamic_ptr keep = slot.ptr;
  auto ud = std::dynamic_pointer_cast<object_parent>(o->obj->getUserdata());
  if (ud && ud->owning_layer)
    ud->owning_layer->remove_subtree(*o->obj);
  remove_collection_entry(*slot.owner, slot.field, slot.entry);
  if (!place(*o->obj, m.where, keep)) {
    // Put it back where it was.
    set_collection_entry(*slot.owner, slot.field, slot.entry, keep);
    if (ud && ud->owning_layer)
      ud->owning_layer->link_objects();
    ++dropped_messages_;
  }
}

void network_manager::handle_component_added(uint8_t from, const msg_component_added& m) {
  tracked_object* o = repl_.find(m.id);
  if (!o || !o->obj || !m.component)
    return;
  if (from != kHostPeer && object_authority(*o) != from)
    return violation(from, "component change on an object it is not authority for");
  if (!dynamic_cast<component*>(m.component.get()) || dynamic_cast<network_component*>(m.component.get()))
    return violation(from, "component_added without a component");
  o->obj->set_component(m.entry, m.component);
}

void network_manager::handle_component_removed(uint8_t from, const msg_component_removed& m) {
  tracked_object* o = repl_.find(m.id);
  if (!o || !o->obj)
    return;
  if (from != kHostPeer && object_authority(*o) != from)
    return violation(from, "component change on an object it is not authority for");
  if (m.entry == key_t{"NetworkComponent"})
    return;
  o->obj->remove_component(m.entry);
}

// ── Received values ────────────────────────────────────────────────────────

void network_manager::handle_state(uint8_t from, std::span<const std::byte> data) {
  msg_state m;
  if (!decode(data, m))
    return violation(from, "malformed state packet");
  peer_replication& rp = repl_.peer(from);
  rp.bytes_in += data.size();
  repl_.on_ack(rp, m.ack, m.ack_bits);
  if (!m.predicted.empty()) {
    if (from != kHostPeer || local_peer_ == kHostPeer)
      return violation(from, "predicted state from a non-host");
    if (state_ == net_state::connected)
      for (const auto& s : m.predicted)
        handle_predicted_state(s);
  }
  if (m.objects.empty())
    return;
  if (state_ != net_state::hosting && state_ != net_state::connected)
    return; // still loading: not acked, sent again
  const interp_settings is{settings_.max_extrapolation_ms, settings_.snap_distance};
  const bool all = repl_.apply(
      m.objects, m.host_time,
      [&](const tracked_object& o, const net_field_value& fv) {
        tracked_field probe; // a NetVar this app has no entry for yet
        probe.ref = replicated_field_ref{fv.component, fv.key, false};
        uint8_t a = field_authority(o, probe);
        const uint64_t slot = field_slot(fv.component, fv.key);
        for (const auto& f : o.fields)
          if (field_slot(f.ref.component, f.ref.field) == slot)
            a = field_authority(o, f);
        if (a == local_peer_) {
          if (from != a)
            violation(from, "state for a field this app is authority for");
          return false;
        }
        if (predicting(o) && owned_by_prediction(o, fv.component, fv.key))
          return false; // ours to predict; the state ack corrects it
        if (from == a || from == kHostPeer)
          return true;
        violation(from, "state for a field it is not authority for");
        return false;
      },
      [&](tracked_object& o, tracked_field& f, const field& value, uint64_t t) {
        if (!o.net || !o.net->interpolate())
          return false;
        auto v = as_floats(value);
        if (!v)
          return false;
        return interp_.add(o.id, field_slot(f.ref.component, f.ref.field), static_cast<int64_t>(t), *v,
            f.ref.field == "rotation"_key, is);
      },
      false);
  if (all) {
    rp.received.receive(m.seq);
    if (net_peer* p = find_peer(from))
      p->owe_ack = true;
  }
}

void network_manager::handle_field_values(uint8_t from, const msg_field_values& m) {
  if (from != kHostPeer)
    return violation(from, "field_values from a non-host");
  repl_.apply(
      m.objects, static_cast<uint64_t>(std::max<int64_t>(0, host_time())),
      [](const tracked_object&, const net_field_value&) { return true; },
      nullptr, true);
}

void network_manager::violation(uint8_t peer, const std::string& what) {
  ++dropped_messages_;
  log_warning(kLogNet, "dropped a message from peer " + std::to_string(peer) + ": " + what);
  if (local_peer_ != kHostPeer)
    return;
  net_peer* p = find_peer(peer);
  if (!p)
    return;
  if (++p->violations >= 32)
    drop_peer(peer, "too many invalid messages");
}

// ── Statistics ─────────────────────────────────────────────────────────────

std::vector<net_peer_stats> network_manager::stats() {
  std::vector<net_peer_stats> out;
  const replicator_policy pol = policy();
  for (auto& [pid, p] : peers_) {
    net_peer_stats s;
    s.peer = pid;
    s.direct = p.link_up;
    if (driver_ && p.link != 0) {
      const net_link_stats ls = driver_->stats(p.link);
      s.rtt_ms = ls.rtt_ms;
      s.loss = ls.loss;
    }
    if (pid == kHostPeer && clock_.best_rtt() >= 0 && s.rtt_ms == 0.0f)
      s.rtt_ms = static_cast<float>(clock_.best_rtt());
    if (peer_replication* rp = repl_.find_peer(pid)) {
      s.bytes_in = rp->bytes_in;
      s.bytes_out = rp->bytes_out;
      s.pending_fields = repl_.pending_fields(*rp, pol);
    }
    if (pid == kHostPeer && local_peer_ != kHostPeer) {
      s.corrections_per_s = corrections_per_s();
      s.mean_error = mean_correction_error();
    }
    for (const auto& [id, pr] : predicted_)
      if (const tracked_object* o = repl_.find(id); o && peer_of_owner(o->owner) == pid)
        s.input_buffer += static_cast<int32_t>(pr.input.queued());
    out.push_back(s);
  }
  return out;
}

// ── Remote calls (DESIGN 12.4) ─────────────────────────────────────────────

void network_manager::send_rpc(const object& target, const std::string& name, dynamic_ptr args, uint8_t dest) {
  if (state_ == net_state::offline)
    throw std::runtime_error("remote call: no network session");
  msg_rpc m;
  m.target = id_of(target);
  if (!m.target.valid())
    throw std::runtime_error("remote call: the target is not networked");
  m.dest = dest;
  m.sender = local_peer_;
  m.name = name;
  m.args = args ? args : dynamic_ptr{key_t{0U}, {}};
  const auto bytes = encode(m);
  if (dest == local_peer_)
    return;
  if (local_peer_ == kHostPeer) {
    if (dest == 0)
      send_all(net_channel::reliable, bytes);
    else
      send_to(dest, net_channel::reliable, bytes);
    return;
  }
  // A non-host sends to the host, or straight to a directly linked peer.
  const net_peer* p = dest == 0 ? nullptr : find_peer(dest);
  if (p && p->link_up && dest != kHostPeer)
    send_to(dest, net_channel::reliable, bytes);
  else
    send_to(kHostPeer, net_channel::reliable, bytes);
}

void network_manager::handle_rpc(uint8_t from, const msg_rpc& m) {
  if (from != kHostPeer && m.sender != from)
    return violation(from, "remote call with a forged sender");
  if (m.name.empty() || m.name[0] == '_')
    return violation(from, "remote call of a private name");
  tracked_object* o = repl_.find(m.target);
  if (!o || !o->obj) {
    ++dropped_messages_;
    return; // destroyed meanwhile
  }
  if (m.dest == 0) {
    // Broadcast: from the host or the target's authority.
    if (m.sender != kHostPeer && m.sender != object_authority(*o))
      return violation(from, "broadcast by a peer that is not the target's authority");
    if (local_peer_ == kHostPeer)
      for (auto& [pid, p] : peers_)
        if (p.ready && pid != from && pid != m.sender)
          send_to(pid, net_channel::reliable, encode(m));
  } else if (m.dest != local_peer_) {
    if (local_peer_ == kHostPeer && find_peer(m.dest))
      send_to(m.dest, net_channel::reliable, encode(m)); // relay
    else
      ++dropped_messages_;
    return;
  }
  if (rpc_handler_)
    rpc_handler_(*o->obj, m.name, m.args, m.sender);
}

// ── Content hash ───────────────────────────────────────────────────────────

uint64_t project_content_hash(const std::filesystem::path& resource_dir) {
  namespace fs = std::filesystem;
  if (resource_dir.empty())
    return 0;
  // Root-relative paths of every .scene file: through the vfs when the
  // directory is a registered root (a packaged game has no loose files),
  // else from disk.
  std::vector<std::string> files;
  auto [vfs_root, prefix] = vfs::route(resource_dir);
  if (vfs_root && prefix.empty()) {
    std::vector<std::string> dirs{""};
    while (!dirs.empty()) {
      const std::string dir = dirs.back();
      dirs.pop_back();
      for (const auto& entry : vfs_root->list(dir)) {
        const std::string rel = dir.empty() ? entry : dir + "/" + entry;
        if (!entry.empty() && entry.back() == '/')
          dirs.push_back(rel.substr(0, rel.size() - 1));
        else if (fs::path(entry).extension() == ".scene")
          files.push_back(rel);
      }
    }
  } else {
    std::error_code ec;
    if (!fs::is_directory(resource_dir, ec))
      return 0;
    for (fs::recursive_directory_iterator it(resource_dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
      if (it->is_regular_file(ec) && it->path().extension() == ".scene")
        files.push_back(it->path().lexically_relative(resource_dir).generic_string());
    }
  }
  if (files.empty())
    return 0;
  std::sort(files.begin(), files.end());
  uint64_t h = 1469598103934665603ull;
  auto mix = [&](const char* data, size_t n) {
    for (size_t i = 0; i < n; ++i) {
      h ^= static_cast<uint8_t>(data[i]);
      h *= 1099511628211ull;
    }
  };
  for (const auto& rel : files) {
    mix(rel.data(), rel.size());
    if (auto bytes = vfs::read_all(resource_dir / rel))
      mix(bytes->data(), bytes->size());
  }
  return h == 0 ? 1 : h;
}

// ── Registration ───────────────────────────────────────────────────────────

void register_network_manager() {
  auto proto = dynamic_ptr{"__GenieNetworkManager"_rkey, {}};
  auto self_of = [](dynamic& self) -> network_manager& { return static_cast<network_manager&>(self); };
  proto->addMethod("host"_rkey,
      method{[self_of](dynamic& self, const dynamic& p) -> dynamic {
               const auto mode_name = p.get_as<std::string>("mode"_key, std::string{"client_server"});
               net_mode mode = net_mode::client_server;
               if (mode_name == "p2p")
                 mode = net_mode::p2p;
               else if (mode_name != "client_server")
                 throw std::runtime_error("\"mode\" must be \"client_server\" or \"p2p\"");
               auto& mgr = self_of(self);
               const int32_t port = p.get_as<int32_t>("port"_key, mgr.settings().port);
               if (port < 0 || port > 65535)
                 throw std::runtime_error("\"port\" out of range");
               if (const auto* name = p.findField<std::string>("name"_key))
                 mgr.set_display_name(*name);
               mgr.host(static_cast<uint16_t>(port), mode, p.get_as<std::string>("address"_key, std::string{}));
               return dynamic{};
             },
          attr<DisplayName>("host"),
          attr<Description>("Host a network session on the active scene. Params: \"port\" (int, default "
                            "net.port), \"mode\" (\"client_server\" or \"p2p\"), \"address\" (string), \"name\" (display "
                            "name).")});
  proto->addMethod("connect"_rkey,
      method{[self_of](dynamic& self, const dynamic& p) -> dynamic {
               auto& mgr = self_of(self);
               const int32_t port = p.get_as<int32_t>("port"_key, mgr.settings().port);
               if (port < 0 || port > 65535)
                 throw std::runtime_error("\"port\" out of range");
               if (const auto* name = p.findField<std::string>("name"_key))
                 mgr.set_display_name(*name);
               mgr.connect(p.get_as<std::string>("address"_key, std::string{"127.0.0.1"}), static_cast<uint16_t>(port));
               return dynamic{};
             },
          attr<DisplayName>("connect"),
          attr<Description>("Join a network session. Params: \"address\" (string), \"port\" (int), \"name\" "
                            "(display name).")});
  proto->addMethod("disconnect"_rkey,
      method{[self_of](dynamic& self, const dynamic&) -> dynamic {
               self_of(self).disconnect();
               return dynamic{};
             },
          attr<DisplayName>("disconnect"), attr<Description>("Leave the network session.")});
  proto->addMethod("state"_rkey,
      method{[self_of](dynamic& self, const dynamic&) -> dynamic {
               dynamic r;
               r["value"_key] = std::string{to_string(self_of(self).state())};
               return r;
             },
          attr<DisplayName>("state"),
          attr<Description>("\"offline\", \"hosting\", \"connecting\", \"loading\" or \"connected\".")});
  proto->addMethod("local_peer"_rkey,
      method{[self_of](dynamic& self, const dynamic&) -> dynamic {
               dynamic r;
               r["value"_key] = static_cast<int32_t>(self_of(self).local_peer());
               return r;
             },
          attr<DisplayName>("local_peer"), attr<Description>("This app's peer id (offline: 1).")});
  proto->addMethod("peers"_rkey,
      method{[self_of](dynamic& self, const dynamic&) -> dynamic {
               auto& mgr = self_of(self);
               dynamic_ptr list{key_t{0U}, {}};
               size_t i = 0;
               for (uint8_t id : mgr.peer_ids()) {
                 dynamic_ptr e{key_t{0U}, {}};
                 (*e)["peer"_key] = static_cast<int32_t>(id);
                 (*e)["name"_key] = mgr.peer_name(id);
                 list[i++] = e;
               }
               dynamic r;
               r["value"_key] = list;
               return r;
             },
          attr<DisplayName>("peers"), attr<Description>("Every peer of the session: \"peer\" and \"name\".")});
  proto->addMethod("stats"_rkey,
      method{[self_of](dynamic& self, const dynamic&) -> dynamic {
               auto& mgr = self_of(self);
               dynamic_ptr list{key_t{0U}, {}};
               size_t i = 0;
               for (const auto& s : mgr.stats()) {
                 dynamic_ptr e{key_t{0U}, {}};
                 (*e)["peer"_key] = static_cast<int32_t>(s.peer);
                 (*e)["rtt_ms"_key] = s.rtt_ms;
                 (*e)["loss"_key] = s.loss;
                 (*e)["bytes_out"_key] = static_cast<float>(s.bytes_out);
                 (*e)["bytes_in"_key] = static_cast<float>(s.bytes_in);
                 (*e)["pending_fields"_key] = static_cast<int32_t>(s.pending_fields);
                 (*e)["direct"_key] = s.direct;
                 (*e)["corrections_per_s"_key] = s.corrections_per_s;
                 (*e)["mean_error"_key] = s.mean_error;
                 (*e)["input_buffer"_key] = s.input_buffer;
                 list[i++] = e;
               }
               dynamic r;
               r["peers"_key] = list;
               r["dropped_messages"_key] = static_cast<float>(mgr.dropped_messages());
               r["local_write_warnings"_key] = static_cast<float>(mgr.counters().local_write_warnings);
               return r;
             },
          attr<DisplayName>("stats"),
          attr<Description>("Per peer: \"rtt_ms\", \"loss\", \"bytes_out\", \"bytes_in\", \"pending_fields\", "
                            "\"direct\", \"corrections_per_s\", \"mean_error\", \"input_buffer\"; plus "
                            "\"dropped_messages\".")});
  proto->addMethod("set_owner"_rkey,
      method{[self_of](dynamic& self, const dynamic& p) -> dynamic {
               auto ptr = resolve_ref_param(p, "object"_key);
               auto* obj = dynamic_cast<object*>(ptr.get());
               if (!obj)
                 throw std::runtime_error("set_owner: missing \"object\"");
               const int32_t peer = p.get_as<int32_t>("peer"_key, 0);
               if (peer < 0 || peer > 254)
                 throw std::runtime_error("set_owner: \"peer\" out of range");
               self_of(self).set_owner(*obj, peer == 0 ? kHostPeer : static_cast<uint8_t>(peer));
               return dynamic{};
             },
          attr<DisplayName>("set_owner"),
          attr<Description>("Host only: make \"peer\" the owner of \"object\".")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Network"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("Multiplayer sessions and replication."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
