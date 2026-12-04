// MIT License © 2026 Binary Dice Games
/// @file loopback_driver.cpp
/// @brief In-process net_driver with seeded impairment
///        (spec/39_networking/DESIGN.md section 5).
#include "src/net/loopback_driver.hpp"

#include <algorithm>
#include <chrono>

namespace bdg::genie {

namespace {

int64_t steady_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

} // namespace

// ── loopback_hub ───────────────────────────────────────────────────────────

loopback_hub::loopback_hub(bool manual_clock) : manual_(manual_clock), start_ms_(steady_ms()), rng_(1) {}

void loopback_hub::set_impairment(const loopback_impairment& imp) {
  std::lock_guard<std::mutex> lk(mtx_);
  imp_ = imp;
  rng_.seed(imp.seed);
}

double loopback_hub::now_locked() const {
  return manual_ ? static_cast<double>(manual_now_) : static_cast<double>(steady_ms() - start_ms_);
}

int64_t loopback_hub::now_ms() const {
  std::lock_guard<std::mutex> lk(mtx_);
  return static_cast<int64_t>(now_locked());
}

void loopback_hub::advance(int64_t ms) {
  std::lock_guard<std::mutex> lk(mtx_);
  if (manual_)
    manual_now_ += ms;
}

void loopback_hub::set_time(int64_t ms) {
  std::lock_guard<std::mutex> lk(mtx_);
  if (manual_)
    manual_now_ = ms;
}

std::function<int64_t()> loopback_hub::clock() {
  std::weak_ptr<loopback_hub> weak = shared_from_this();
  return [weak] {
    auto hub = weak.lock();
    return hub ? hub->now_ms() : int64_t{0};
  };
}

void loopback_hub::block(const std::string& a, const std::string& b) {
  std::lock_guard<std::mutex> lk(mtx_);
  blocked_.insert({std::min(a, b), std::max(a, b)});
}

void loopback_hub::unblock(const std::string& a, const std::string& b) {
  std::lock_guard<std::mutex> lk(mtx_);
  blocked_.erase({std::min(a, b), std::max(a, b)});
}

bool loopback_hub::blocked(const std::string& a, const std::string& b) const {
  return blocked_.count({std::min(a, b), std::max(a, b)}) != 0;
}

uint64_t loopback_hub::unreliable_sent() const {
  std::lock_guard<std::mutex> lk(mtx_);
  return unreliable_sent_;
}

uint64_t loopback_hub::unreliable_delivered() const {
  std::lock_guard<std::mutex> lk(mtx_);
  return unreliable_delivered_;
}

uint32_t loopback_hub::add_driver(const std::string& name) {
  std::lock_guard<std::mutex> lk(mtx_);
  const uint32_t id = next_driver_++;
  drivers_[id].name = name;
  return id;
}

void loopback_hub::remove_driver(uint32_t driver) {
  std::lock_guard<std::mutex> lk(mtx_);
  auto it = drivers_.find(driver);
  if (it == drivers_.end())
    return;
  const double now = now_locked();
  for (auto& [link, end] : it->second.links) {
    net_driver_event ev;
    ev.type = net_driver_event::kind::disconnected;
    ev.link = end.peer_link;
    enqueue(now + imp_.latency_ms, end.peer_driver, std::move(ev));
  }
  drivers_.erase(it);
  queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [&](const pending& p) { return p.driver == driver; }),
      queue_.end());
}

void loopback_hub::enqueue(double at, uint32_t driver, net_driver_event ev) {
  pending p;
  p.deliver_at = at;
  p.order = order_++;
  p.driver = driver;
  p.event = std::move(ev);
  queue_.push_back(std::move(p));
}

bool loopback_hub::listen(uint32_t driver, const net_endpoint& ep) {
  std::lock_guard<std::mutex> lk(mtx_);
  for (const auto& [id, d] : drivers_)
    if (d.listening.count(ep))
      return id == driver;
  drivers_[driver].listening.insert(ep);
  return true;
}

net_link_id loopback_hub::connect(uint32_t driver, const net_endpoint& remote) {
  std::lock_guard<std::mutex> lk(mtx_);
  auto& self = drivers_[driver];
  const net_link_id link = self.next_link++;
  link_end& end = self.links[link];
  end.driver = driver;
  const double now = now_locked();
  uint32_t target = 0;
  for (const auto& [id, d] : drivers_)
    if (id != driver && d.listening.count(remote))
      target = id;
  if (target == 0) {
    // Nobody listens there: the attempt fails after a round trip.
    self.links.erase(link);
    net_driver_event ev;
    ev.type = net_driver_event::kind::disconnected;
    ev.link = link;
    enqueue(now + 2.0 * imp_.latency_ms, driver, std::move(ev));
    return link;
  }
  auto& other = drivers_[target];
  if (blocked(self.name, other.name))
    return link; // never connects; the caller times out and closes it
  const net_link_id peer_link = other.next_link++;
  link_end& pend = other.links[peer_link];
  pend.driver = target;
  pend.peer_driver = driver;
  pend.peer_link = link;
  pend.open = true;
  end.peer_driver = target;
  end.peer_link = peer_link;
  end.open = true;
  net_driver_event accepted;
  accepted.type = net_driver_event::kind::connected;
  accepted.link = peer_link;
  if (!self.listening.empty())
    accepted.remote = *self.listening.begin();
  enqueue(now + imp_.latency_ms, target, std::move(accepted));
  net_driver_event established;
  established.type = net_driver_event::kind::connected;
  established.link = link;
  established.remote = remote;
  enqueue(now + 2.0 * imp_.latency_ms, driver, std::move(established));
  return link;
}

void loopback_hub::close(uint32_t driver, net_link_id link) {
  std::lock_guard<std::mutex> lk(mtx_);
  auto dit = drivers_.find(driver);
  if (dit == drivers_.end())
    return;
  auto it = dit->second.links.find(link);
  if (it == dit->second.links.end())
    return;
  const link_end end = it->second;
  dit->second.links.erase(it);
  if (end.peer_driver != 0) {
    net_driver_event ev;
    ev.type = net_driver_event::kind::disconnected;
    ev.link = end.peer_link;
    enqueue(now_locked() + imp_.latency_ms, end.peer_driver, std::move(ev));
  }
}

bool loopback_hub::send(uint32_t driver, net_link_id link, net_channel channel, std::span<const std::byte> payload) {
  std::lock_guard<std::mutex> lk(mtx_);
  if (channel == net_channel::unreliable && payload.size() > 1200)
    return false;
  auto dit = drivers_.find(driver);
  if (dit == drivers_.end())
    return false;
  auto it = dit->second.links.find(link);
  if (it == dit->second.links.end() || !it->second.open || it->second.peer_driver == 0)
    return false;
  link_end& end = it->second;
  end.bytes_sent += payload.size();
  const double now = now_locked();
  net_driver_event ev;
  ev.type = net_driver_event::kind::received;
  ev.link = end.peer_link;
  ev.channel = channel;
  ev.payload.assign(payload.begin(), payload.end());
  if (channel == net_channel::reliable) {
    const double at = std::max(now + imp_.latency_ms, end.last_reliable_at);
    end.last_reliable_at = at;
    enqueue(at, end.peer_driver, std::move(ev));
    return true;
  }
  ++unreliable_sent_;
  std::uniform_real_distribution<double> unit(0.0, 1.0);
  if (unit(rng_) < imp_.loss)
    return true;
  auto delay = [&] {
    double d = imp_.latency_ms + unit(rng_) * imp_.jitter_ms;
    if (unit(rng_) < imp_.reorder)
      d += (1.0 + 2.0 * unit(rng_)) * std::max(imp_.latency_ms, 1.0);
    return d;
  };
  if (unit(rng_) < imp_.duplicate)
    enqueue(now + delay(), end.peer_driver, ev);
  enqueue(now + delay(), end.peer_driver, std::move(ev));
  return true;
}

void loopback_hub::poll(uint32_t driver, std::vector<net_driver_event>& out) {
  std::lock_guard<std::mutex> lk(mtx_);
  const double now = now_locked();
  std::vector<pending> due;
  for (auto it = queue_.begin(); it != queue_.end();) {
    if (it->driver == driver && it->deliver_at <= now) {
      due.push_back(std::move(*it));
      it = queue_.erase(it);
    } else {
      ++it;
    }
  }
  std::sort(due.begin(), due.end(), [](const pending& a, const pending& b) {
    return a.deliver_at != b.deliver_at ? a.deliver_at < b.deliver_at : a.order < b.order;
  });
  auto dit = drivers_.find(driver);
  if (dit == drivers_.end())
    return;
  auto& links = dit->second.links;
  for (auto& p : due) {
    auto lit = links.find(p.event.link);
    switch (p.event.type) {
      case net_driver_event::kind::received:
        if (lit == links.end())
          continue; // closed meanwhile
        lit->second.bytes_received += p.event.payload.size();
        if (p.event.channel == net_channel::unreliable)
          ++unreliable_delivered_;
        break;
      case net_driver_event::kind::connected:
        if (lit == links.end())
          continue;
        break;
      case net_driver_event::kind::disconnected:
        if (lit != links.end())
          links.erase(lit);
        break;
    }
    out.push_back(std::move(p.event));
  }
}

net_link_stats loopback_hub::stats(uint32_t driver, net_link_id link) const {
  std::lock_guard<std::mutex> lk(mtx_);
  net_link_stats s;
  auto dit = drivers_.find(driver);
  if (dit == drivers_.end())
    return s;
  auto it = dit->second.links.find(link);
  if (it == dit->second.links.end())
    return s;
  s.rtt_ms = static_cast<float>(2.0 * imp_.latency_ms);
  s.loss = static_cast<float>(imp_.loss);
  s.bytes_sent = it->second.bytes_sent;
  s.bytes_received = it->second.bytes_received;
  return s;
}

// ── loopback_driver ────────────────────────────────────────────────────────

loopback_driver::loopback_driver(loopback_hub_ptr hub, std::string name) : hub_(std::move(hub)), name_(std::move(name)) {
  id_ = hub_->add_driver(name_);
}

loopback_driver::~loopback_driver() {
  hub_->remove_driver(id_);
}

bool loopback_driver::listen(const net_endpoint& local) {
  return hub_->listen(id_, local);
}

net_link_id loopback_driver::connect(const net_endpoint& remote) {
  return hub_->connect(id_, remote);
}

void loopback_driver::close(net_link_id link) {
  hub_->close(id_, link);
}

bool loopback_driver::send(net_link_id link, net_channel channel, std::span<const std::byte> payload) {
  return hub_->send(id_, link, channel, payload);
}

void loopback_driver::poll(std::vector<net_driver_event>& out) {
  hub_->poll(id_, out);
}

net_link_stats loopback_driver::stats(net_link_id link) const {
  return hub_->stats(id_, link);
}

} // namespace bdg::genie
