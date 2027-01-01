// MIT License © 2026 Binary Dice Games
/// @file net_session.cpp
/// @brief network_manager's session side: handshake, peers, join
///        snapshots, scene loads, links and timeouts
///        (spec/39_networking/DESIGN.md sections 3, 9.6 and 10).
#include "src/net/net_session.hpp"
#include "src/net/delayed_driver.hpp"
#include "src/net/network_manager.hpp"

#include "src/events/event_manager.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/scene_manager.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <unordered_set>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr const char* kLogNet = "net";
constexpr size_t kSnapshotChunkBytes = 64 * 1024;
constexpr int64_t kPingIntervalMs = 1000;
constexpr int64_t kFastPingIntervalMs = 100;
constexpr int kFastPings = 5;

} // namespace

const char* to_string(net_state s) {
  switch (s) {
  case net_state::offline:
    return "offline";
  case net_state::hosting:
    return "hosting";
  case net_state::connecting:
    return "connecting";
  case net_state::loading:
    return "loading";
  case net_state::connected:
    return "connected";
  }
  return "offline";
}

// ── Peers and links ────────────────────────────────────────────────────────

net_peer* network_manager::find_peer(uint8_t id) {
  auto it = peers_.find(id);
  return it == peers_.end() ? nullptr : &it->second;
}

const net_peer* network_manager::find_peer(uint8_t id) const {
  auto it = peers_.find(id);
  return it == peers_.end() ? nullptr : &it->second;
}

net_peer* network_manager::peer_by_link(net_link_id link) {
  auto it = link_peers_.find(link);
  return it == link_peers_.end() ? nullptr : find_peer(it->second);
}

void network_manager::send_to(uint8_t peer, net_channel channel, const std::vector<std::byte>& bytes) {
  if (!driver_)
    return;
  const net_peer* p = find_peer(peer);
  if (!p || !p->link_up || p->link == 0)
    return; // no direct link: the host relays (DESIGN 9.6)
  if (peer_replication* rp = repl_.find_peer(peer))
    rp->bytes_out += bytes.size();
  driver_->send(p->link, channel, bytes);
}

void network_manager::send_all(net_channel channel, const std::vector<std::byte>& bytes, uint8_t except) {
  for (auto& [pid, p] : peers_) {
    if (pid == except)
      continue;
    if (local_peer_ == kHostPeer ? !p.ready : !p.link_up)
      continue;
    send_to(pid, channel, bytes);
  }
}

std::vector<uint8_t> network_manager::peer_ids() const {
  std::vector<uint8_t> out{local_peer_};
  if (state_ != net_state::offline)
    for (const auto& [pid, p] : peers_)
      if (pid == kHostPeer || local_peer_ != kHostPeer || p.ready)
        out.push_back(pid);
  std::sort(out.begin(), out.end());
  return out;
}

std::string network_manager::peer_name(uint8_t peer) const {
  if (peer == local_peer_)
    return display_name_;
  const net_peer* p = find_peer(peer);
  return p ? p->name : std::string{};
}

void network_manager::publish(const char* channel, uint8_t peer, const std::string& text) {
  if (!svc_.events)
    return;
  dynamic_ptr params{key_t{0U}, {}};
  // Readable keys: scripts receive the params as a dict.
  (*params)["peer"_rkey] = static_cast<int32_t>(peer);
  (*params)["name"_rkey] = peer_name(peer);
  if (!text.empty())
    (*params)["reason"_rkey] = text;
  svc_.events->send(key_t{channel}, key_t{0U}, params);
  published_channels_.push_back(key_t{channel});
}

void network_manager::flush_events() {
  if (!svc_.events || published_channels_.empty())
    return;
  channel_set channels(published_channels_.begin(), published_channels_.end());
  published_channels_.clear();
  svc_.events->dispatch(channels);
}

std::unique_ptr<net_driver> network_manager::make_session_driver() const {
  std::unique_ptr<net_driver> driver = svc_.make_driver();
  if (driver && (settings_.debug_latency_ms > 0.0f || settings_.debug_loss > 0.0f)) {
    log_warning(kLogNet, "net.debug_latency_ms / net.debug_loss: sending is slowed on purpose");
    driver = std::make_unique<delayed_driver>(
        std::move(driver), svc_.clock, settings_.debug_latency_ms, settings_.debug_loss);
  }
  return driver;
}

// ── Session control ────────────────────────────────────────────────────────

void network_manager::record_scene_ids(const scene& sc) {
  // The file's objects are origin 0 everywhere; objects created before
  // hosting are runtime objects, and file objects already gone are
  // destroyed for joiners (DESIGN 10.1).
  if (!sc.source_path().empty() && svc_.scenes) {
    try {
      scene_ptr file = scene::load(sc.source_path(), svc_.scenes->resource_dir());
      repl_.record_scene_file(*file);
      record_file_components(*file);
      return;
    } catch (const std::exception& e) {
      log_warning(kLogNet, std::string{"cannot read the scene file for its object ids: "} + e.what());
    }
  }
  repl_.record_scene_file(sc);
  record_file_components(sc);
}

void network_manager::host(uint16_t port, net_mode mode, const std::string& address) {
  if (state_ != net_state::offline)
    throw std::runtime_error("host: already in a network session");
  if (!svc_.scenes)
    throw std::runtime_error("host: no scene manager");
  scene_ptr sc = svc_.scenes->active_scene();
  if (!sc)
    throw std::runtime_error("host: there is no active scene");
  if (sc->source_path().empty())
    log_warning(kLogNet, "hosting a scene that was not loaded from a file: joiners cannot load it");
  if (!svc_.make_driver)
    throw std::runtime_error("host: networking is not available in this build");
  driver_ = make_session_driver();
  if (!driver_)
    throw std::runtime_error("host: networking is not available in this build");
  if (!driver_->listen(net_endpoint{address, port})) {
    driver_.reset();
    throw std::runtime_error("host: cannot listen on port " + std::to_string(port));
  }
  state_ = net_state::hosting;
  mode_ = mode;
  local_peer_ = kHostPeer;
  next_peer_id_ = 2;
  load_id_ = 1;
  tick_ = 0;
  last_send_ms_ = 0;
  repl_.clear();
  interp_.clear();
  predicted_.clear();
  sim_tick_ = 0;
  sim_clock_.reset();
  scene_ = sc;
  scene_name_ = svc_.scenes->active();
  record_scene_ids(*sc);
  scan();
  log_info(kLogNet, "hosting on port " + std::to_string(port));
}

void network_manager::connect(const std::string& address, uint16_t port) {
  if (state_ != net_state::offline)
    throw std::runtime_error("connect: already in a network session");
  if (!svc_.make_driver)
    throw std::runtime_error("connect: networking is not available in this build");
  driver_ = make_session_driver();
  if (!driver_)
    throw std::runtime_error("connect: networking is not available in this build");
  if (!listen_endpoint_.address.empty() || listen_endpoint_.port != 0)
    if (!driver_->listen(listen_endpoint_))
      log_warning(kLogNet, "cannot accept direct links on " + listen_endpoint_.to_string());
  host_link_ = driver_->connect(net_endpoint{address, port});
  if (host_link_ == 0) {
    driver_.reset();
    throw std::runtime_error("connect: cannot open a link to " + address + ":" + std::to_string(port));
  }
  state_ = net_state::connecting;
  local_peer_ = 0;
  tick_ = 0;
  last_send_ms_ = 0;
  pings_sent_ = 0;
  repl_.clear();
  interp_.clear();
  predicted_.clear();
  sim_tick_ = 0;
  sim_clock_.reset();
  clock_.reset();
  connect_started_ms_ = now();
  net_peer& h = peers_[kHostPeer];
  h.id = kHostPeer;
  h.link = host_link_;
  h.last_heard_ms = connect_started_ms_;
  link_peers_[host_link_] = kHostPeer;
}

void network_manager::disconnect(const std::string& reason) {
  if (state_ == net_state::offline)
    return;
  const auto bye = encode(msg_bye{reason});
  for (auto& [pid, p] : peers_)
    if (p.link_up && p.link != 0 && driver_)
      driver_->send(p.link, net_channel::reliable, bye);
  end_session(reason, true);
  flush_events();
}

void network_manager::end_session(const std::string& reason, bool notify) {
  if (state_ == net_state::offline)
    return;
  forget_prediction_objects();
  if (driver_) {
    for (auto& [pid, p] : peers_)
      if (p.link != 0)
        driver_->close(p.link);
    for (auto& [link, since] : pending_links_)
      driver_->close(link);
    driver_.reset();
  }
  held_events_.clear();
  peers_.clear();
  link_peers_.clear();
  pending_links_.clear();
  link_remote_.clear();
  reported_direct_.clear();
  host_link_ = 0;
  repl_.clear();
  interp_.clear();
  predicted_.clear();
  recent_corrections_.clear();
  clock_.reset();
  in_snapshot_ = false;
  state_ = net_state::offline;
  local_peer_ = kHostPeer;
  log_info(kLogNet, "network session ended: " + reason);
  if (notify)
    publish("session_ended", 0, reason);
}

// ── Receive ────────────────────────────────────────────────────────────────

void network_manager::receive() {
  if (state_ == net_state::offline || !driver_) {
    flush_events();
    return;
  }
  check_host_scene();
  if (state_ == net_state::hosting || state_ == net_state::connected)
    scan(); // object pointers are valid for this frame from here on
  std::vector<net_driver_event> events = std::exchange(held_events_, {});
  driver_->poll(events);
  for (auto& ev : events) {
    if (!driver_)
      break; // the session ended while handling an event
    switch (ev.type) {
    case net_driver_event::kind::connected:
      on_connected(ev);
      break;
    case net_driver_event::kind::disconnected:
      on_disconnected(ev.link);
      break;
    case net_driver_event::kind::received:
      on_message(ev.link, ev.channel, ev.payload);
      break;
    }
  }
  if (driver_)
    update_links();
  flush_events();
}

void network_manager::on_connected(const net_driver_event& ev) {
  if (local_peer_ != kHostPeer && ev.link == host_link_) {
    net_peer& h = peers_[kHostPeer];
    h.link_up = true;
    h.last_heard_ms = now();
    msg_hello hello;
    hello.project_id = svc_.project_id;
    hello.content_hash = svc_.content_hash ? svc_.content_hash() : 0;
    hello.name = display_name_;
    hello.listen_address = listen_endpoint_.address;
    hello.listen_port = listen_endpoint_.port;
    hello.sim_rate = static_cast<uint32_t>(std::lround(settings_.sim_rate * 1000.0f));
    hello_sent_ms_ = now();
    driver_->send(host_link_, net_channel::reliable, encode(hello));
    return;
  }
  if (net_peer* p = peer_by_link(ev.link)) {
    // An outgoing P2P link came up: identify ourselves.
    p->link_up = true;
    p->last_heard_ms = now();
    driver_->send(ev.link, net_channel::reliable, encode(msg_link_hello{local_peer_}));
    report_links();
    return;
  }
  pending_links_[ev.link] = now(); // a joiner (host) or a P2P peer: wait for its hello
  link_remote_[ev.link] = ev.remote;
}

void network_manager::on_disconnected(net_link_id link) {
  link_remote_.erase(link);
  pending_links_.erase(link);
  auto it = link_peers_.find(link);
  if (it == link_peers_.end())
    return;
  const uint8_t peer = it->second;
  if (local_peer_ != kHostPeer && peer == kHostPeer) {
    end_session(state_ == net_state::connecting ? "connection failed" : "host_left", true);
    return;
  }
  if (local_peer_ == kHostPeer) {
    drop_peer(peer, "disconnected");
    return;
  }
  link_peers_.erase(it);
  if (net_peer* p = find_peer(peer)) {
    p->link = 0;
    p->link_up = false;
    p->link_failed = true;
  }
  report_links();
}

void network_manager::on_message(net_link_id link, net_channel, std::span<const std::byte> data) {
  const auto kind = peek_kind(data);
  auto lp = link_peers_.find(link);
  if (lp == link_peers_.end()) {
    // Unidentified link: a joiner's hello (host) or a P2P link_hello.
    if (local_peer_ == kHostPeer) {
      if (!kind) {
        driver_->send(link, net_channel::reliable, encode(msg_reject{"protocol version mismatch"}));
        driver_->close(link);
        pending_links_.erase(link);
        return;
      }
      if (*kind == msg_kind::hello)
        handle_hello(link, data);
      else
        ++dropped_messages_;
      return;
    }
    msg_link_hello lh;
    if (kind && *kind == msg_kind::link_hello && decode(data, lh) && lh.peer_id != local_peer_ && lh.peer_id != 0 &&
        lh.peer_id != kHostPeer) {
      net_peer& p = peers_[lh.peer_id];
      p.id = lh.peer_id;
      if (p.link != 0 && p.link != link && driver_)
        driver_->close(p.link);
      p.link = link;
      p.link_up = true;
      p.link_failed = false;
      p.last_heard_ms = now();
      link_peers_[link] = lh.peer_id;
      pending_links_.erase(link);
      report_links();
    } else {
      ++dropped_messages_;
    }
    return;
  }
  const uint8_t from = lp->second;
  if (net_peer* p = find_peer(from))
    p->last_heard_ms = now();
  if (!kind) {
    violation(from, "unknown message kind or protocol version");
    return;
  }
  dispatch(from, *kind, data);
}

void network_manager::dispatch(uint8_t from, msg_kind kind, std::span<const std::byte> data) {
  const bool from_host = from == kHostPeer;
  const bool to_host = local_peer_ == kHostPeer;
  auto host_only = [&]() {
    if (from_host && !to_host)
      return true;
    violation(from, "a host message from a peer");
    return false;
  };
  switch (kind) {
  case msg_kind::welcome: {
    msg_welcome m;
    if (!host_only() || !decode(data, m) || state_ != net_state::connecting)
      return;
    local_peer_ = m.peer_id;
    mode_ = m.mode;
    state_ = net_state::loading;
    clock_.add_sample(hello_sent_ms_, static_cast<int64_t>(m.host_time), now());
    log_info(kLogNet, "joined as peer " + std::to_string(m.peer_id));
    return;
  }
  case msg_kind::reject: {
    msg_reject m;
    if (!host_only() || !decode(data, m))
      return;
    end_session("rejected: " + m.reason, true);
    return;
  }
  case msg_kind::peer_list: {
    msg_peer_list m;
    if (host_only() && decode(data, m))
      apply_peer_list(m);
    return;
  }
  case msg_kind::scene_load: {
    msg_scene_load m;
    if (host_only() && decode(data, m))
      load_scene(m);
    return;
  }
  case msg_kind::scene_loaded: {
    msg_load_ref m;
    if (!to_host || !decode(data, msg_kind::scene_loaded, m))
      return violation(from, "malformed scene_loaded");
    net_peer* p = find_peer(from);
    if (p && m.load_id == p->load_id && m.load_id == load_id_)
      send_snapshot(*p);
    return;
  }
  case msg_kind::snapshot_begin: {
    msg_load_ref m;
    if (host_only() && decode(data, msg_kind::snapshot_begin, m) && m.load_id == load_id_)
      in_snapshot_ = true;
    return;
  }
  case msg_kind::snapshot_end: {
    msg_load_ref m;
    if (!host_only() || !decode(data, msg_kind::snapshot_end, m) || m.load_id != load_id_)
      return;
    in_snapshot_ = false;
    state_ = net_state::connected;
    // Everything this app owns starts in sync (snapshot values are ours).
    scan();
    return;
  }
  case msg_kind::field_values: {
    msg_field_values m;
    if (host_only() && decode(data, m))
      handle_field_values(from, m);
    return;
  }
  case msg_kind::spawn:
    return handle_spawn(from, data);
  case msg_kind::spawned: {
    msg_object_ref m;
    if (decode(data, msg_kind::spawned, m))
      handle_spawned(from, m);
    return;
  }
  case msg_kind::destroy: {
    msg_object_ref m;
    if (decode(data, msg_kind::destroy, m))
      handle_destroy(from, m.id);
    return;
  }
  case msg_kind::component_added: {
    msg_component_added m;
    if (decode(data, m))
      handle_component_added(from, m);
    else
      violation(from, "malformed component_added");
    return;
  }
  case msg_kind::component_removed: {
    msg_component_removed m;
    if (decode(data, m))
      handle_component_removed(from, m);
    return;
  }
  case msg_kind::reparent: {
    msg_reparent m;
    if (decode(data, m))
      handle_reparent(from, m);
    return;
  }
  case msg_kind::ownership_request: {
    msg_object_ref m;
    if (decode(data, msg_kind::ownership_request, m))
      handle_ownership_request(from, m.id);
    return;
  }
  case msg_kind::ownership_changed: {
    msg_ownership_changed m;
    if (host_only() && decode(data, m))
      handle_ownership_changed(from, m);
    return;
  }
  case msg_kind::rpc: {
    msg_rpc m;
    if (!decode(data, m))
      return violation(from, "malformed remote call");
    handle_rpc(from, m);
    return;
  }
  case msg_kind::time_ping: {
    msg_time_ping m;
    if (decode(data, m))
      handle_ping(from, m);
    return;
  }
  case msg_kind::time_pong: {
    msg_time_pong m;
    if (from_host && decode(data, m))
      handle_pong(m);
    return;
  }
  case msg_kind::bye: {
    msg_bye m;
    decode(data, m);
    if (to_host)
      drop_peer(from, m.reason.empty() ? "bye" : m.reason);
    else if (from_host)
      end_session("host_left", true);
    else if (net_peer* p = find_peer(from)) {
      link_peers_.erase(p->link);
      p->link = 0;
      p->link_up = false;
    }
    return;
  }
  case msg_kind::state:
    return handle_state(from, data);
  case msg_kind::input: {
    msg_input m;
    if (!to_host || !decode(data, m))
      return violation(from, "malformed input");
    handle_input(from, m);
    return;
  }
  case msg_kind::link_status: {
    msg_link_status m;
    if (!to_host || !decode(data, m))
      return;
    if (net_peer* p = find_peer(from))
      p->direct = std::set<uint8_t>(m.direct.begin(), m.direct.end());
    return;
  }
  case msg_kind::hello:
  case msg_kind::link_hello:
  case msg_kind::kind_count:
    ++dropped_messages_;
    return;
  }
}

// ── Handshake and joins (host) ─────────────────────────────────────────────

void network_manager::handle_hello(net_link_id link, std::span<const std::byte> data) {
  const auto reject = [&](const std::string& reason) {
    driver_->send(link, net_channel::reliable, encode(msg_reject{reason}));
    driver_->close(link);
    pending_links_.erase(link);
    log_info(kLogNet, "rejected a joiner: " + reason);
  };
  msg_hello m;
  if (!decode(data, m))
    return reject("malformed hello");
  if (m.project_id != svc_.project_id)
    return reject("different project (\"" + m.project_id + "\", host: \"" + svc_.project_id + "\")");
  const uint64_t ours = svc_.content_hash ? svc_.content_hash() : 0;
  if (ours != 0 && m.content_hash != 0 && ours != m.content_hash)
    return reject("different content (rebuild or update the project)");
  if (m.sim_rate != static_cast<uint32_t>(std::lround(settings_.sim_rate * 1000.0f)))
    return reject("different net.sim_rate");
  if (static_cast<int32_t>(peers_.size()) + 1 >= settings_.max_peers || next_peer_id_ == 255)
    return reject("the session is full");
  const uint8_t id = next_peer_id_++;
  net_peer& p = peers_[id];
  p.id = id;
  p.name = m.name;
  p.link = link;
  p.link_up = true;
  p.welcomed = true;
  p.last_heard_ms = now();
  p.endpoint = net_endpoint{m.listen_address, m.listen_port};
  if (p.endpoint.address.empty() && p.endpoint.port != 0)
    p.endpoint.address = link_remote_[link].address; // reachable where it came from
  link_peers_[link] = id;
  pending_links_.erase(link);
  link_remote_.erase(link);
  driver_->send(link, net_channel::reliable,
      encode(msg_welcome{id, mode_, static_cast<uint64_t>(std::max<int64_t>(0, now()))}));
  msg_peer_list list;
  list.mode = mode_;
  list.peers.push_back(net_peer_entry{kHostPeer, display_name_, {}, 0});
  for (const auto& [pid, q] : peers_)
    if (q.ready)
      list.peers.push_back(net_peer_entry{pid, q.name, q.endpoint.address, q.endpoint.port});
  driver_->send(link, net_channel::reliable, encode(list));
  start_scene_for(p);
}

void network_manager::start_scene_for(net_peer& p) {
  auto sc = scene_.lock();
  if (!sc)
    return;
  p.load_id = load_id_;
  p.ready = false;
  msg_scene_load m;
  m.load_id = load_id_;
  m.path = sc->source_path();
  m.name = lookup_registered_key_name(scene_name_.id).value_or(m.path);
  send_to(p.id, net_channel::reliable, encode(m));
}

void network_manager::send_snapshot(net_peer& p) {
  auto sc = scene_.lock();
  if (!sc)
    return;
  peer_replication& rp = repl_.peer(p.id);
  rp.objects.clear();
  rp.in_flight.clear();
  send_to(p.id, net_channel::reliable, encode(msg_kind::snapshot_begin, msg_load_ref{load_id_}));

  // Scene-file objects gone from the live scene.
  std::unordered_set<uint32_t> live;
  sc->for_each_layer_ordered([&](key_t, layer& lyr) {
    lyr.for_each_descendant([&](object& obj) { live.insert(obj.id().id); });
  });
  std::vector<uint32_t> gone;
  for (uint32_t fid : repl_.scene_file_ids())
    if (!live.count(fid))
      gone.push_back(fid);
  std::sort(gone.begin(), gone.end());
  for (uint32_t fid : gone)
    send_to(p.id, net_channel::reliable, encode(msg_kind::destroy, msg_object_ref{net_id{0, fid}}));

  // Runtime objects, parent before child.
  std::vector<tracked_object*> roots;
  for (auto& [id, o] : repl_.objects())
    if (o.obj && o.runtime && o.spawn_root == o.id)
      roots.push_back(&o);
  auto depth = [](const object& obj) {
    int d = 0;
    auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
    for (object* q = ud ? ud->parent : nullptr; q != nullptr;) {
      ++d;
      auto qud = std::dynamic_pointer_cast<object_parent>(q->getUserdata());
      q = qud ? qud->parent : nullptr;
    }
    return d;
  };
  std::sort(roots.begin(), roots.end(), [&](const tracked_object* a, const tracked_object* b) {
    const int da = depth(*a->obj);
    const int db = depth(*b->obj);
    return da != db ? da < db : a->id < b->id;
  });
  for (tracked_object* o : roots) {
    msg_spawn m = make_spawn(*o);
    if (m.subtree)
      send_to(p.id, net_channel::reliable, encode(m));
  }
  send_component_diffs(p.id);
  for (auto& [id, o] : repl_.objects())
    if (o.obj && o.epoch != 0)
      send_to(p.id, net_channel::reliable, encode(msg_ownership_changed{id, wire_owner(o), o.epoch}));

  // Every current value, in chunks.
  msg_field_values chunk;
  size_t chunk_bytes = 0;
  for (auto& [id, o] : repl_.objects()) {
    if (!o.obj)
      continue;
    net_object_values v = repl_.current_values(o);
    chunk_bytes += encoded_size(v);
    chunk.objects.push_back(std::move(v));
    if (chunk_bytes >= kSnapshotChunkBytes) {
      send_to(p.id, net_channel::reliable, encode(chunk));
      chunk.objects.clear();
      chunk_bytes = 0;
    }
  }
  if (!chunk.objects.empty())
    send_to(p.id, net_channel::reliable, encode(chunk));
  send_to(p.id, net_channel::reliable, encode(msg_kind::snapshot_end, msg_load_ref{load_id_}));

  for (auto& [id, o] : repl_.objects())
    if (o.obj)
      repl_.mark_ready(rp, o);
  const bool first = !p.ready;
  p.ready = true;
  if (first) {
    broadcast_peer_list();
    publish("peer_joined", p.id);
  }
}

void network_manager::broadcast_peer_list() {
  msg_peer_list list;
  list.mode = mode_;
  list.peers.push_back(net_peer_entry{kHostPeer, display_name_, {}, 0});
  for (const auto& [pid, p] : peers_)
    if (p.ready)
      list.peers.push_back(net_peer_entry{pid, p.name, p.endpoint.address, p.endpoint.port});
  send_all(net_channel::reliable, encode(list));
}

void network_manager::drop_peer(uint8_t peer, const std::string& reason) {
  net_peer* p = find_peer(peer);
  if (!p)
    return;
  log_info(kLogNet, "peer " + std::to_string(peer) + " left: " + reason);
  const bool was_ready = p->ready;
  apply_owner_leave(peer);
  p = find_peer(peer);
  if (!p)
    return;
  if (driver_ && p->link != 0)
    driver_->close(p->link);
  link_peers_.erase(p->link);
  const std::string name = p->name;
  repl_.remove_peer(peer);
  // Publish while its name is still known.
  if (was_ready)
    publish("peer_left", peer, reason);
  peers_.erase(peer);
  for (auto& [pid, q] : peers_)
    q.direct.erase(peer);
  if (was_ready)
    broadcast_peer_list();
}

void network_manager::check_host_scene() {
  if (state_ != net_state::hosting || !svc_.scenes)
    return;
  scene_ptr active = svc_.scenes->active_scene();
  if (!active || active == scene_.lock())
    return;
  // A scene change reuses the join path (DESIGN 10.4).
  scene_ = active;
  scene_name_ = svc_.scenes->active();
  ++load_id_;
  repl_.clear_objects();
  interp_.clear();
  predicted_.clear();
  local_spawns_.clear();
  spawn_keys_.clear();
  record_scene_ids(*active);
  scan();
  for (auto& [pid, p] : peers_)
    if (p.welcomed)
      start_scene_for(p);
}

// ── Joiner side ────────────────────────────────────────────────────────────

void network_manager::apply_peer_list(const msg_peer_list& m) {
  mode_ = m.mode;
  std::set<uint8_t> listed;
  for (const auto& e : m.peers) {
    if (e.peer_id == local_peer_ || e.peer_id == 0)
      continue;
    listed.insert(e.peer_id);
    auto [it, fresh] = peers_.try_emplace(e.peer_id);
    net_peer& p = it->second;
    p.id = e.peer_id;
    p.name = e.name;
    if (e.peer_id != kHostPeer)
      p.endpoint = net_endpoint{e.address, e.port};
    p.ready = true;
    if (fresh || e.peer_id == kHostPeer && p.last_heard_ms == 0)
      p.last_heard_ms = now();
    if (fresh)
      publish("peer_joined", e.peer_id);
  }
  std::vector<uint8_t> gone;
  for (const auto& [pid, p] : peers_)
    if (pid != kHostPeer && !listed.count(pid))
      gone.push_back(pid);
  for (uint8_t pid : gone) {
    publish("peer_left", pid);
    net_peer& p = peers_[pid];
    if (driver_ && p.link != 0)
      driver_->close(p.link);
    link_peers_.erase(p.link);
    repl_.remove_peer(pid);
    peers_.erase(pid);
  }
  report_links();
}

void network_manager::load_scene(const msg_scene_load& m) {
  if (!svc_.scenes)
    return;
  const key_t name{m.name};
  register_key_name(name.id, m.name);
  scene_ptr sc;
  applying_ = true;
  try {
    sc = svc_.scenes->load(m.path, name);
    svc_.scenes->set_active(name);
  } catch (const std::exception& e) {
    applying_ = false;
    log_error(kLogNet, "cannot load the host's scene '" + m.path + "': " + e.what());
    disconnect("scene load failed");
    return;
  }
  applying_ = false;
  scene_ = sc;
  scene_name_ = name;
  load_id_ = m.load_id;
  repl_.clear_objects();
  interp_.clear();
  predicted_.clear();
  local_spawns_.clear();
  spawn_keys_.clear();
  repl_.record_scene_file(*sc);
  in_snapshot_ = false;
  state_ = net_state::loading;
  scan();
  send_to(kHostPeer, net_channel::reliable, encode(msg_kind::scene_loaded, msg_load_ref{m.load_id}));
}

// ── Links, pings and timeouts ──────────────────────────────────────────────

void network_manager::update_links() {
  if (local_peer_ == kHostPeer || mode_ != net_mode::p2p || state_ != net_state::connected)
    return;
  const int64_t t = now();
  const int64_t link_timeout = std::min<int64_t>(3000, settings_.timeout_ms / 2);
  for (auto& [pid, p] : peers_) {
    if (pid == kHostPeer || p.link_failed)
      continue;
    if (p.link == 0 && pid < local_peer_ && (!p.endpoint.address.empty() || p.endpoint.port != 0)) {
      // The newer peer opens the link to the older one.
      p.link = driver_->connect(p.endpoint);
      p.link_started_ms = t;
      if (p.link != 0)
        link_peers_[p.link] = pid;
      else
        p.link_failed = true;
      continue;
    }
    if (p.link != 0 && !p.link_up && t - p.link_started_ms > link_timeout) {
      log_info(kLogNet, "no direct link to peer " + std::to_string(pid) + ": relaying through the host");
      driver_->close(p.link);
      link_peers_.erase(p.link);
      p.link = 0;
      p.link_failed = true;
    }
  }
  report_links();
}

void network_manager::report_links() {
  if (local_peer_ == kHostPeer || mode_ != net_mode::p2p || !driver_)
    return;
  std::set<uint8_t> direct;
  for (const auto& [pid, p] : peers_)
    if (pid != kHostPeer && p.link_up)
      direct.insert(pid);
  if (direct == reported_direct_)
    return;
  reported_direct_ = direct;
  send_to(kHostPeer, net_channel::reliable, encode(msg_link_status{std::vector<uint8_t>(direct.begin(), direct.end())}));
}

void network_manager::send_pings() {
  if (state_ == net_state::connecting)
    return;
  const int64_t t = now();
  const int64_t interval = pings_sent_ < kFastPings ? kFastPingIntervalMs : kPingIntervalMs;
  if (last_ping_ms_ != 0 && t - last_ping_ms_ < interval)
    return;
  last_ping_ms_ = t;
  ++pings_sent_;
  const auto bytes = encode(msg_time_ping{static_cast<uint64_t>(std::max<int64_t>(0, t))});
  for (auto& [pid, p] : peers_)
    if (p.link_up)
      send_to(pid, net_channel::unreliable, bytes);
}

void network_manager::handle_ping(uint8_t from, const msg_time_ping& m) {
  send_to(from, net_channel::unreliable,
      encode(msg_time_pong{m.client_time, static_cast<uint64_t>(std::max<int64_t>(0, host_time()))}));
}

void network_manager::handle_pong(const msg_time_pong& m) {
  if (local_peer_ == kHostPeer)
    return;
  clock_.add_sample(static_cast<int64_t>(m.client_time), static_cast<int64_t>(m.host_time), now());
}

void network_manager::check_timeouts() {
  const int64_t t = now();
  const int64_t limit = settings_.timeout_ms;
  if (local_peer_ != kHostPeer) {
    if (state_ == net_state::connecting && t - connect_started_ms_ > limit) {
      end_session("timeout", true);
      return;
    }
    const net_peer* h = find_peer(kHostPeer);
    if (h && h->link_up && t - h->last_heard_ms > limit)
      end_session("timeout", true);
    return;
  }
  std::vector<uint8_t> silent;
  for (const auto& [pid, p] : peers_)
    if (t - p.last_heard_ms > limit)
      silent.push_back(pid);
  for (uint8_t pid : silent)
    drop_peer(pid, "timeout");
  for (auto it = pending_links_.begin(); it != pending_links_.end();) {
    if (t - it->second > limit) {
      if (driver_)
        driver_->close(it->first);
      link_remote_.erase(it->first);
      it = pending_links_.erase(it);
    } else {
      ++it;
    }
  }
}

} // namespace bdg::genie
