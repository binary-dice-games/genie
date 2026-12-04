// MIT License © 2026 Binary Dice Games
/**
 * @file udp_driver.cpp
 * @brief ENet implementation of `udp_driver`.
 */
#include "src/net/udp_driver.hpp"

#include "src/logging/genie_log.hpp"

#include <enet/enet.h>

#include <cstdint>
#include <mutex>
#include <string>

namespace bdg::genie {

namespace {

constexpr size_t kMaxLinks = 64;
constexpr size_t kChannels = 2; // 0 reliable, 1 unreliable
constexpr const char* kLogNet = "net";

/// enet_initialize()/enet_deinitialize() reference count.
std::mutex& init_mutex() {
  static std::mutex m;
  return m;
}
int& init_count() {
  static int n = 0;
  return n;
}

bool acquire_enet() {
  std::lock_guard lock(init_mutex());
  if (init_count() == 0 && enet_initialize() != 0)
    return false;
  ++init_count();
  return true;
}

void release_enet() {
  std::lock_guard lock(init_mutex());
  if (init_count() > 0 && --init_count() == 0)
    enet_deinitialize();
}

net_link_id link_of(const ENetPeer* peer) {
  return static_cast<net_link_id>(reinterpret_cast<uintptr_t>(peer->data));
}

net_endpoint endpoint_of(const ENetAddress& a) {
  char ip[64] = {};
  if (enet_address_get_host_ip(&a, ip, sizeof(ip)) != 0)
    ip[0] = '\0';
  return net_endpoint{ip, a.port};
}

} // namespace

udp_driver::udp_driver() {
  if (!acquire_enet())
    throw std::runtime_error("udp_driver: ENet failed to initialize");
}

udp_driver::~udp_driver() {
  if (host_) {
    for (auto& [id, l] : links_)
      if (l.peer)
        enet_peer_disconnect_now(l.peer, 0);
    enet_host_flush(host_);
    enet_host_destroy(host_);
  }
  release_enet();
}

bool udp_driver::ensure_host(const net_endpoint* bind) {
  if (host_)
    return bind == nullptr;
  ENetAddress address{};
  if (bind) {
    address.host = ENET_HOST_ANY;
    if (!bind->address.empty() && enet_address_set_host(&address, bind->address.c_str()) != 0)
      return false;
    address.port = bind->port;
  }
  host_ = enet_host_create(bind ? &address : nullptr, kMaxLinks, kChannels, 0, 0);
  return host_ != nullptr;
}

bool udp_driver::listen(const net_endpoint& local) {
  if (!ensure_host(&local)) {
    log_warning(kLogNet, "udp: cannot listen on " + local.to_string());
    return false;
  }
  return true;
}

net_link_id udp_driver::connect(const net_endpoint& remote) {
  if (!host_ && !ensure_host(nullptr))
    return 0;
  ENetAddress address{};
  if (enet_address_set_host(&address, remote.address.empty() ? "127.0.0.1" : remote.address.c_str()) != 0)
    return 0;
  address.port = remote.port;
  ENetPeer* peer = enet_host_connect(host_, &address, kChannels, 0);
  if (!peer)
    return 0;
  const net_link_id id = next_link_++;
  peer->data = reinterpret_cast<void*>(static_cast<uintptr_t>(id));
  links_[id].peer = peer;
  return id;
}

void udp_driver::close(net_link_id link) {
  auto it = links_.find(link);
  if (it == links_.end())
    return;
  if (it->second.peer) {
    it->second.peer->data = nullptr; // its disconnect event is not reported
    enet_peer_disconnect(it->second.peer, 0);
  }
  links_.erase(it);
}

bool udp_driver::send(net_link_id link, net_channel channel, std::span<const std::byte> payload) {
  auto it = links_.find(link);
  if (it == links_.end() || !it->second.peer || it->second.peer->state != ENET_PEER_STATE_CONNECTED)
    return false;
  const bool reliable = channel == net_channel::reliable;
  if (!reliable && payload.size() > max_unreliable_payload())
    return false;
  ENetPacket* packet = enet_packet_create(payload.data(), payload.size(),
      reliable ? ENET_PACKET_FLAG_RELIABLE : ENET_PACKET_FLAG_UNSEQUENCED);
  if (!packet)
    return false;
  if (enet_peer_send(it->second.peer, reliable ? 0 : 1, packet) != 0) {
    enet_packet_destroy(packet);
    return false;
  }
  it->second.bytes_sent += payload.size();
  return true;
}

void udp_driver::poll(std::vector<net_driver_event>& out) {
  if (!host_)
    return;
  ENetEvent ev;
  while (enet_host_service(host_, &ev, 0) > 0) {
    switch (ev.type) {
    case ENET_EVENT_TYPE_CONNECT: {
      net_link_id id = link_of(ev.peer);
      if (id == 0) {
        // An incoming link.
        id = next_link_++;
        ev.peer->data = reinterpret_cast<void*>(static_cast<uintptr_t>(id));
        links_[id].peer = ev.peer;
      }
      net_driver_event e;
      e.type = net_driver_event::kind::connected;
      e.link = id;
      e.remote = endpoint_of(ev.peer->address);
      out.push_back(std::move(e));
      break;
    }
    case ENET_EVENT_TYPE_DISCONNECT: {
      const net_link_id id = link_of(ev.peer);
      ev.peer->data = nullptr;
      if (id != 0 && links_.erase(id) != 0) {
        net_driver_event e;
        e.type = net_driver_event::kind::disconnected;
        e.link = id;
        out.push_back(std::move(e));
      }
      break;
    }
    case ENET_EVENT_TYPE_RECEIVE: {
      const net_link_id id = link_of(ev.peer);
      auto it = links_.find(id);
      if (it != links_.end()) {
        it->second.bytes_received += ev.packet->dataLength;
        net_driver_event e;
        e.type = net_driver_event::kind::received;
        e.link = id;
        e.channel = ev.channelID == 0 ? net_channel::reliable : net_channel::unreliable;
        const auto* bytes = reinterpret_cast<const std::byte*>(ev.packet->data);
        e.payload.assign(bytes, bytes + ev.packet->dataLength);
        out.push_back(std::move(e));
      }
      enet_packet_destroy(ev.packet);
      break;
    }
    default:
      break;
    }
  }
  enet_host_flush(host_);
}

net_link_stats udp_driver::stats(net_link_id link) const {
  net_link_stats s;
  auto it = links_.find(link);
  if (it == links_.end() || !it->second.peer)
    return s;
  s.rtt_ms = static_cast<float>(it->second.peer->roundTripTime);
  s.loss = static_cast<float>(it->second.peer->packetLoss) / static_cast<float>(ENET_PEER_PACKET_LOSS_SCALE);
  s.bytes_sent = it->second.bytes_sent;
  s.bytes_received = it->second.bytes_received;
  return s;
}

uint16_t udp_driver::local_port() const {
  return host_ ? host_->address.port : 0;
}

std::unique_ptr<net_driver> make_default_net_driver() {
  return std::make_unique<udp_driver>();
}

} // namespace bdg::genie
