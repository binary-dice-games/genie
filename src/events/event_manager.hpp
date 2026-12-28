// MIT License © 2026 Binary Dice Games
/**
 * @file event_manager.hpp
 * @brief genie::event_manager -- per-session pub/sub notification hub,
 *        registered as "__GenieEventManager" in the "genie" bison namespace.
 */
#pragma once

#include "src/events/event.hpp"

#include "src/bison/bison_object.hpp"
#include "src/bison/bison_sync.hpp"

#include <atomic>
#include <cstddef>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace bdg::genie {

class event_manager;
using event_manager_ptr = std::shared_ptr<event_manager>;

/// @brief A set of channels, used to filter which channels a `dispatch()`
///        call drains. `bison::key_t` has no `operator<`, only the
///        hash/equal functor pair `asset_manager`'s per-class collections
///        already rely on -- so this is an `unordered_set`, not a `std::set`.
using channel_set = std::unordered_set<bison::key_t, bison::key_t, bison::key_t>;

/**
 * @brief Per-session pub/sub notification hub decoupling publishers from
 * subscribers -- see spec/08_events/DESIGN.md.
 *
 * Registered as `"__GenieEventManager"` in the `"genie"` bison namespace.
 * One instance is created per session (mirrors `asset_manager`/
 * `scene_manager`) and reachable as `genie::context::event_manager` once
 * Step 8 lands.
 *
 * ## Identifying a source by id, not by pointer
 *
 * A channel+source subscription has to keep *something* identifying "that
 * one object" alive in the subscriber table for as long as the subscription
 * itself lives -- which can be arbitrarily long, unlike an `event`'s
 * `params`, which only lives for one queued event's lifetime. Storing a
 * `dynamic_ptr` there would either keep the source object alive forever
 * just because something once subscribed to its events (a silent leak), or,
 * with a raw pointer instead, risk comparing against a dangling pointer or
 * one a new, unrelated object has since been reallocated at. Both hazards
 * are exactly why spec/04_scene_graph/DESIGN.md's "Referencing assets from
 * the scene tree" section already
 * forbids a `dynamic_ptr` field where a lookup id will do -- this class
 * applies the same rule: `source_id` is a plain `bison::key_t` value, never
 * dereferenced by `event_manager`, only ever compared by value. If a
 * handler needs the object's actual data, the publisher includes it in
 * `params` for that specific event instead of the subscriber reaching back
 * through `source_id` to fetch it.
 *
 * ## Threading contract
 *
 * `send()` only enqueues and never blocks; safe to call from any thread.
 * `dispatch()` is caller-driven -- never invoked implicitly by `send()` --
 * and delivers matching queued events **synchronously, on whichever thread
 * calls it**. Neither `send()`/`subscribe()`/`unsubscribe()` nor a handler
 * invoked from `dispatch()` ever blocks on a lock already held by the
 * calling thread: both the pending-event queue and the subscriber table are
 * copied out from under their respective locks before any handler runs.
 */
class event_manager : public bison::dynamic {
 public:
  /// @brief Construct a new instance (no RMI methods to register on the
  ///        prototype -- see the class comment's "not exposed over RMI").
  static event_manager_ptr instantiate();

  /// @brief Construct from a bison base object.
  explicit event_manager(bison::dynamic&& base);

  /**
   * @brief Enqueue an event; returns immediately without invoking any
   *        handler on the calling thread.
   * @param channel    Channel this event is published on.
   * @param source_id  The publisher's own stable id (see class comment),
   *                    or a default-constructed `bison::key_t{}` for a
   *                    global event with no single owner.
   * @param params     Free-form payload, agreed by convention between the
   *                    publisher and its subscribers. May be `nullptr`.
   */
  void send(bison::key_t channel, bison::key_t source_id, bison::dynamic_ptr params);

  /// @brief Most events that wait for a dispatch(). Past it send() drops the
  ///        oldest half with a warning: they are on a channel that nothing
  ///        dispatches and would otherwise be kept for the whole session.
  static constexpr std::size_t kMaxPending = 65536;

  /// @brief Events waiting for a dispatch(); for tests and diagnostics.
  std::size_t pending_count() const;

  /// @brief Subscribe to every event sent to @p channel, regardless of
  ///        `source_id`.
  /// @return An id to pass to `unsubscribe()`.
  subscription_id subscribe(bison::key_t channel, event_handler handler);

  /// @brief Subscribe only to events on @p channel whose `source_id` equals
  ///        @p source_id (plain value equality, never object identity).
  /// @return An id to pass to `unsubscribe()`.
  subscription_id subscribe(bison::key_t channel, bison::key_t source_id, event_handler handler);

  /// @brief Stop delivering events to a previous `subscribe()` call.
  ///        No-op if @p id was already unsubscribed (or never valid) --
  ///        safe to call more than once, e.g. from a destructor that may
  ///        race with the object's own explicit cleanup.
  void unsubscribe(subscription_id id);

  /// @brief Whether @p id is subscribed. `dispatch()` calls a snapshot of the
  ///        handlers, so one can still start after its `unsubscribe()`: a
  ///        handler whose owner another thread may destroy checks this under
  ///        the lock that the owner is destroyed under.
  bool is_subscribed(subscription_id id) const;

  /**
   * @brief Drain and deliver queued events, synchronously, on the calling
   *        thread.
   * @param channels  If non-empty, only events whose `channel` is in this
   *                   set are drained and delivered -- events on any other
   *                   channel are left in the pending queue untouched, for
   *                   a later `dispatch()` call. If empty (the default),
   *                   every pending event, on every channel, is drained and
   *                   delivered.
   *
   * This is what lets one frame have several distinct dispatch *points*
   * instead of one dump-everything call -- e.g. genie's frame tick calls
   * `dispatch({"scene_will_render"_key})` before `render_viewport` draws
   * and `dispatch({"scene_rendered"_key})` right after, without either call
   * also draining an unrelated channel like a future `"before_physics"`.
   *
   * A handler that calls `send()` on the same channel from inside
   * `dispatch()` only sees its own event delivered on a *later* `dispatch()`
   * call for that channel -- the batch currently being delivered was
   * already taken out of the pending queue before any handler ran.
   */
  void dispatch(const channel_set& channels = {});

 private:
  struct subscriber {
    subscription_id id;
    std::optional<bison::key_t> source_filter; // std::nullopt == whole channel
    event_handler handler;
  };

  /// One channel's subscribers, never changed once published:
  /// `subscribe()`/`unsubscribe()` replace the list, so `dispatch()` holds on
  /// to it without copying a handler (spec/66 CPU-8).
  using subscriber_list = std::shared_ptr<const std::vector<subscriber>>;
  using subscriber_map = std::unordered_map<bison::key_t, subscriber_list, bison::key_t, bison::key_t>;

  subscription_id subscribe_impl(bison::key_t channel, std::optional<bison::key_t> source_filter,
                                  event_handler handler);

  bison::synchronized<std::vector<event>> pending_;

  bison::synchronized<subscriber_map> subscribers_;
  /// Reverse lookup so `unsubscribe(id)` doesn't need to scan every
  /// channel's subscriber list. Kept alongside `subscribers_` conceptually,
  /// but as its own lock -- unsubscribing never needs to touch the pending
  /// event queue, so there's no reason to share a mutex with it.
  bison::synchronized<std::unordered_map<subscription_id, bison::key_t>> channel_of_;

  std::atomic<subscription_id> next_id_{1};
};

/**
 * @brief Register `"__GenieEventManager"` in the `"genie"` bison namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_event_manager();

} // namespace bdg::genie
