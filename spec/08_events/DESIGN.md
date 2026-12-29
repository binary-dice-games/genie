# 08_events — pub/sub event system (`src/events`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for the overall architecture.

**Goal:** decouple publishers from subscribers via channel-based pub/sub —
e.g. a `Viewport` notifying interested objects that its scene is about to
render, without either side knowing about the other. `event_manager` is a
session-scoped singleton, reachable as `genie::context::event_manager`
(`spec/05_server/DESIGN.md`).

## Core types (`event.hpp`)

- `bison::key_t channel` identifies a channel (e.g. `"scene_will_render"_key`).
  There is no central channel registry — a channel exists purely by
  convention between whoever calls `send()` and whoever `subscribe()`s, the
  same way bison method names aren't centrally registered either.
- `struct event { bison::key_t channel; bison::key_t source_id; dynamic_ptr params; };`
  `params` is a free-form payload `dynamic`, with its field layout agreed by
  convention between that specific publisher and its subscribers.
- `using event_handler = std::function<void(const event&)>;`
- `using subscription_id = uint64_t;` — opaque handle returned by
  `subscribe()`, passed back to `unsubscribe()`.

### Identifying a source by id, not by pointer

`source_id` is a plain `bison::key_t` value — not owning, not
dereferenceable, cheap to compare — never a `dynamic_ptr`/raw pointer to the
publishing object. A channel+source subscription has to keep *something*
identifying "that one object" alive in the subscriber table for as long as
the subscription lives, which can be arbitrarily long; a stored `dynamic_ptr`
would keep the source alive forever just because something once subscribed
to it (a silent leak), while a raw pointer risks comparing against a
dangling pointer or a false-positive match against a reallocated object.
This is the same rule `spec/04_scene_graph/DESIGN.md`'s "Referencing assets from the
scene tree" applies to `sprite_component::"image"`: store a lookup
id, resolve lazily only when actually needed. `event_manager` never stores
or resolves an actual object; it only ever compares `source_id` values. If a
subscriber's handler needs the object's data, the publisher includes it in
`params` for that specific event (bounded lifetime) instead.

## `class event_manager : public bison::dynamic` (`event_manager.hpp/.cpp`)

Session-scoped singleton, empty-fields prototype (like `asset_manager`/
`scene_manager`), registered `"__GenieEventManager"`.

- `void send(channel, source_id, dynamic_ptr params)` — enqueues the event
  onto a pending queue (`bison::synchronized<std::vector<event>>`) and
  returns immediately; **never blocks and never invokes a handler on the
  calling thread.** Safe to call from any thread — e.g. `asset_manager`'s
  background loader publishing `"asset_loaded"`, or `render_viewport`
  publishing `"scene_will_render"` from the render thread.
- `subscription_id subscribe(channel, event_handler)` — receives every event
  sent to `channel`, regardless of `source_id`.
- `subscription_id subscribe(channel, source_id, event_handler)` — receives
  only events on `channel` whose `source_id` equals this one (plain value
  equality, never object identity).
- `void unsubscribe(subscription_id)` — no-op if already unsubscribed; must
  be safe to call twice (see Lifetime below).
- `void dispatch(const channel_set& channels = {})` — under the pending
  queue's lock, **partitions** it into events whose `channel` is in
  `channels` (or, when empty, every event) and everything else; the matched
  subset is taken out for delivery and the remainder is left in the queue
  untouched. Handler invocation happens **outside the lock**, so a handler
  is free to call `send()`/`subscribe()`/`unsubscribe()` without
  deadlocking. For each matched event, invokes every subscriber on that
  channel whose source filter is null or matches, **synchronously, on the
  calling thread** — there is no dispatch thread of its own. Never called
  implicitly by `send()`.

  The `channels` filter is what lets one frame have several distinct
  dispatch *points* instead of one dump-everything call: genie's frame tick
  calls `dispatch({"scene_will_render"_key})` right before `render_viewport`
  draws and `dispatch({"scene_rendered"_key})` right after — each call only
  drains and delivers its own channel(s); events on any other channel wait
  in the queue until a matching `dispatch()` call comes along. Calling
  `dispatch()` with no argument drains and delivers everything at once.

  **Every channel needs a dispatch point.** An event nothing dispatches stays
  queued. As a safety net `send()` keeps at most `kMaxPending` events: past it
  the oldest half is dropped with a warning that names the oldest one's
  channel.

Subscriber storage is a second, independent lock
(`bison::synchronized<std::unordered_map<hash_t, std::vector<subscriber>>>`
keyed by channel id), kept separate from the pending-event queue's lock so
subscribing/unsubscribing never blocks a concurrent `send()` and vice versa.
`struct subscriber { subscription_id id; std::optional<key_t> source_filter;
event_handler handler; };` — `source_filter == nullopt` means "whole
channel" (`std::optional` rather than a sentinel value, since every
`bison::key_t` value, including a default-constructed one, is a legitimate
id some publisher might use).

**Not reachable through the bison field/method ABI.** `event_handler` is a
`std::function`; neither it nor a live C++ subscription can cross the
bison-ABI boundary the host application uses (see the root
[DESIGN.md](../01_core_architecture/DESIGN.md#architectural-decisions)'s API-surface
decision). `subscribe()` is therefore a pure C++ API for genie-internal code
(other managers, components), not something the host application calls
directly — a host application instead reacts to genie state through
whatever bison fields/methods the subscribing component itself exposes. A
future addition could expose a bison-callable "poll pending events on this
channel" method if a concrete use case needs the host application to
observe a channel directly, without needing a C++ callback at all.

**Lifetime.** A subscriber's `handler` closure often captures `this` of the
subscribing object. Subscribers **must** call `unsubscribe()` in their
destructor — `event_manager` has no way to know a captured `this` has been
destroyed, and invoking a dangling handler is a use-after-free.

Unsubscribing does not recall a handler `dispatch()` has already taken in its
snapshot. Where another thread may destroy the subscriber (the editor's forms:
events come from the server's pump thread, destruction from a client's
request), the handler takes the session lock and checks `is_subscribed()`
before it touches the subscriber. `subscribe_locked()`
(`src/editor/editor_ui_util.hpp`) does both; editor forms always use it.

## Example

```cpp
// Publisher (e.g. render_viewport), once per frame, before drawing.
s.event_manager->send("scene_will_render"_key, scene_id, scene_dp);

// Subscriber interested in every scene's render:
auto sub = s.event_manager->subscribe(
    "scene_will_render"_key,
    [](const event& e) { /* ... */ });

// Subscriber interested in one specific scene only, identified by id:
auto sub2 = s.event_manager->subscribe(
    "scene_will_render"_key, scene_id,
    [](const event& e) { /* ... */ });

// Frame tick: dispatch only the render-related channels at each point,
// leaving e.g. "before_physics" events queued for the physics step.
s.event_manager->dispatch({"scene_will_render"_key});
// ... render_viewport draws ...
s.event_manager->dispatch({"scene_rendered"_key});
```

## Testing

`genie_events_tests` (GoogleTest) covers: subscribe/unsubscribe correctness,
per-channel and per-(channel, source) filtering, that `dispatch()` only
drains matched channels leaving others queued, and that handlers may safely
call `send()`/`subscribe()`/`unsubscribe()` from within a dispatch.
