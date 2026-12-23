// MIT License © 2026 Binary Dice Games
/// @file event_manager.cpp
/// @brief Registers and implements the pub/sub notification hub.
#include "src/events/event_manager.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

// ── event_manager ─────────────────────────────────────────────────────────────

event_manager_ptr event_manager::instantiate() {
  return std::make_shared<event_manager>(dynamic::instantiate("genie"_key, "__GenieEventManager"_key));
}

event_manager::event_manager(dynamic&& base) : dynamic(std::move(base)) {}

void event_manager::send(key_t channel, key_t source_id, dynamic_ptr params) {
  pending_.wlock()->push_back(event{channel, source_id, std::move(params)});
}

subscription_id event_manager::subscribe(key_t channel, event_handler handler) {
  return subscribe_impl(channel, std::nullopt, std::move(handler));
}

subscription_id event_manager::subscribe(key_t channel, key_t source_id, event_handler handler) {
  return subscribe_impl(channel, source_id, std::move(handler));
}

subscription_id event_manager::subscribe_impl(key_t channel, std::optional<key_t> source_filter,
                                                event_handler handler) {
  subscription_id id = next_id_.fetch_add(1, std::memory_order_relaxed);
  (*subscribers_.wlock())[channel].push_back(subscriber{id, source_filter, std::move(handler)});
  (*channel_of_.wlock())[id] = channel;
  return id;
}

void event_manager::unsubscribe(subscription_id id) {
  key_t channel;
  {
    auto lk = channel_of_.wlock();
    auto it = lk->find(id);
    if (it == lk->end())
      return; // Already unsubscribed (or never valid) -- no-op.
    channel = it->second;
    lk->erase(it);
  }

  auto lk = subscribers_.wlock();
  auto it = lk->find(channel);
  if (it == lk->end())
    return;
  std::erase_if(it->second, [id](const subscriber& s) { return s.id == id; });
}

bool event_manager::is_subscribed(subscription_id id) const {
  auto lk = channel_of_.rlock();
  return lk->find(id) != lk->end();
}

void event_manager::dispatch(const channel_set& channels) {
  std::vector<event> matched;
  {
    auto lk = pending_.wlock();
    if (channels.empty()) {
      matched = std::move(*lk);
      lk->clear();
    } else {
      // stable_partition keeps FIFO order within both the kept (not
      // selected) and matched groups.
      auto mid = std::stable_partition(
          lk->begin(), lk->end(), [&](const event& e) { return channels.find(e.channel) == channels.end(); });
      matched.assign(std::make_move_iterator(mid), std::make_move_iterator(lk->end()));
      lk->erase(mid, lk->end());
    }
  }
  if (matched.empty())
    return;

  // Snapshot the subscriber table outside the pending-event lock, then
  // release this lock too before invoking any handler -- so a handler is
  // free to call send()/subscribe()/unsubscribe() (which each take one of
  // these two locks) without deadlocking on a lock this thread already
  // holds.
  subscriber_map snapshot;
  {
    auto lk = subscribers_.rlock();
    snapshot = *lk;
  }

  for (const auto& e : matched) {
    auto it = snapshot.find(e.channel);
    if (it == snapshot.end())
      continue;
    for (const auto& sub : it->second) {
      if (!sub.source_filter.has_value() || sub.source_filter->id == e.source_id.id)
        sub.handler(e);
    }
  }
}

// ── registration ──────────────────────────────────────────────────────────────

void register_event_manager() {
  auto proto = dynamic_ptr{"__GenieEventManager"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Event Manager"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-session pub/sub notification hub. send() enqueues an event; dispatch() "
                        "drains and delivers queued events synchronously, on whichever thread calls "
                        "it, optionally restricted to a specific set of channels. Not exposed over "
                        "RMI -- see event_manager's class comment."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
