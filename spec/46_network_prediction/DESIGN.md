# 46_network_prediction — client-side prediction and reconciliation

Status: being implemented; steps and results in [PLAN.md](PLAN.md).

Builds on [../39_networking/DESIGN.md](../39_networking/DESIGN.md) (hosts,
authority, net ids, state packets, interpolation). Its first user is
[../47_gameplay_characters/DESIGN.md](../47_gameplay_characters/DESIGN.md).

## 1. Purpose and scope

Spec 39 has two authorities: `Server` (correct, but the player's own input
takes a round trip to show) and `Owner` (instant, but the client is trusted).
This adds a third, `Predicted`: the **host decides**, the owner **runs the same
simulation ahead of it**, and is corrected only when the two diverge.

In scope: the `Predicted` authority, a generic interface for predicted
simulations, a fixed simulation tick, input commands, state acknowledgement,
replay, correction smoothing, predicted spawns, and lag compensation for hit
tests.

Not in scope: predicting Box2D dynamic bodies, predicting script logic,
predicting objects the local peer does not own, rollback of the whole world,
cross-platform float determinism (reconciliation absorbs drift).

Owns `src/net/prediction.*` and `src/net/lag_history.*`; changes
`src/net` (manager, protocol, replicator), `src/scene/network_component`,
`src/scene/pose_component`. No bison or wish change.

## 2. Design goals

1. The owner sees its input on the next frame, whatever the latency.
2. The host's result is final. A client can only send input, never state.
3. No visible effect while the prediction is right; a small error is smoothed,
   a large one snaps.
4. One code path: offline, host and client all call the same `step()`.
5. Generic: nothing in `src/net` knows about characters.

## 3. Key abstractions

### 3.1 `Predicted` authority

`NetworkComponent."authority"` gains `"Predicted"`.

| Question | Answer |
|---|---|
| Who is authority for replicated fields | The host. |
| `owner` | The peer whose input drives the object and who predicts it. |
| `is_authority()` / `is_owner()` | Host / owner peer. |
| Script roles | `ServerBehaviour` on the host, `OwnerBehaviour` on the owner, as today. |
| Offline or owned by the host | `step()` runs once per tick; nothing is replayed. |

A `Predicted` object with no registered simulation behaves as `Server` and
logs one warning.

### 3.2 `predicted_simulation`

The interface a component class implements to be predictable, registered with
`network_manager` once per class:

```cpp
struct sim_step { uint32_t tick; float dt; bool replaying; int64_t view_time; };

class predicted_simulation {
 public:
  virtual ~predicted_simulation() = default;
  /// The component class that makes an object use this simulation.
  virtual bison::key_t component_class() const = 0;
  /// Controlling app, once per frame: remember presses until the next tick.
  virtual void latch_input(object&) {}
  /// Controlling app: this tick's input, encoded. Empty means neutral.
  virtual void sample_input(object&, std::vector<std::byte>& command) = 0;
  /// Turn a command into its repeat: held input stays, presses are dropped.
  virtual void clear_presses(std::vector<std::byte>& command) const = 0;
  virtual void step(object&, std::span<const std::byte> command, const sim_step&) = 0;
  /// Everything step() reads and writes.
  virtual void save(const object&, std::vector<std::byte>& state) const = 0;
  virtual void load(object&, std::span<const std::byte> state) = 0;
  /// Position error in world units; infinity when a discrete value differs.
  virtual float error(std::span<const std::byte> a, std::span<const std::byte> b) const = 0;
  /// Replicated fields the owner takes from state acks, not from the stream.
  virtual bool owns_field(bison::key_t component, bison::key_t field) const = 0;
};
```

Contract for `step()`:

- It depends only on the state, the command, `dt` and the scene's static
  geometry. Anything else (another character's position, a host-only
  decision) is allowed to differ; reconciliation fixes it.
- With `replaying` set it must not repeat side effects: no events, sounds,
  particles, spawns or damage.
- It must not move anything but its own object.
- Commands come from an untrusted peer: clamp axes to length 1 and ignore
  abilities whose cost, cooldown or lock state forbids them.

### 3.3 Fixed simulation tick

Predicted simulations run at `net.sim_rate` (default 60 Hz) with a fixed `dt`,
on every app, offline included, at most 5 steps per frame. Button presses are
latched between ticks so a press is never lost on a frame with no tick.
Display interpolates between the last two ticks. Pause and time scale apply to
the accumulator; in a network session time scale is fixed at 1.

## 4. Data flow

**Owner, each tick**

1. `sample_input()`, tag it with the tick number and the host time of the
   remote state currently on screen (`view_time`).
2. `step()`; store command and `save()` result in a ring of 128 ticks.
3. Send every unacknowledged command (at most the last 16) on the unreliable
   channel, so one lost packet costs nothing.

**Host, each tick**

4. Take one command per object from that peer's buffer. The buffer holds
   `net.input_buffer_ticks` (default 2) to absorb jitter.
5. No command: repeat the last one with `clear_presses()` for up to
   `net.input_repeat_ms` (100), then use a neutral command. Each such step is
   counted as *debt*.
6. Never more than one command per tick, so a sped-up client gains nothing.
   While there is debt, commands beyond the jitter buffer are stale and are
   dropped; so is anything more than 6 above the buffer.
7. `step()`, then send the owner `(net id, last command tick, state)` every
   net tick, in a state packet of its own. Other peers receive ordinary replicated fields and
   interpolate them (spec 39 section 11).

**Owner, on a state ack**

8. Ignore acks older than the last applied one.
9. `error(predicted[tick], host_state)`. Within tolerance: discard history up
   to `tick`.
10. Otherwise `load(host_state)`, replay every later command with
    `replaying = true`, and keep the difference between the old and new
    display position as a **visual offset** that decays to zero over
    `net.correction_ms`. Above `net.snap_distance` (spec 39), no smoothing.

The offset is a runtime value on `pose_component` used only for drawing.
Collision and game logic always see the simulated position.

A teleport, knockback or stun applied on the host (by combat, a script or a
respawn) needs no special message: it shows up as a mismatch in step 9.

## 5. Predicted spawns

A predicted ability may create a cosmetic object (a muzzle flash, an arrow);
its `step()` then calls `predict_spawn(object, index)`.
The owner keeps it as a local copy (no `NetworkComponent`) with the key
`(owner, command tick, index)`; the
host's authoritative spawn carries the same key, and the owner then replaces
its local copy, continuing from the local position with the smoothing of
section 4. A local copy not confirmed within 1 s is removed.

## 6. Lag compensation

A client aims at remote objects as they were `interp_delay + rtt / 2` ago.
The host keeps 500 ms of world positions for objects registered with
`track_hit_target()` and answers `position_at(object, host_time)`. A hit test made while
stepping a remote peer's command uses that command's `view_time`, clamped to
`net.lag_compensation_ms` (default 200; 0 turns it off) in the past. Only hit
tests are rewound, never movement.

## 7. Public API contract

| Addition | Kind | Meaning |
|---|---|---|
| `NetworkComponent."authority" = "Predicted"` | field value | Section 3.1. |
| `network_manager.stats()` | method | Adds per peer: `corrections_per_s`, `mean_error`, `input_buffer`. |
| `genie.multiplayer.predicted(obj)` | script | True on an app that predicts `obj`. |
| `network_manager::register_simulation()` | C++ | Section 3.2. |
| `network_manager::predict_spawn()` | C++ | Section 5; only meaningful inside `step()`. |
| `network_manager::track_hit_target()`, `position_at()` | C++ | Section 6. |

Configuration (`genie::config`):

| Key | Default |
|---|---|
| `net.sim_rate` | `60` |
| `net.input_buffer_ticks` | `2` |
| `net.input_repeat_ms` | `100` |
| `net.prediction_tolerance` | `2.0` world units |
| `net.correction_ms` | `100` |
| `net.lag_compensation_ms` | `200` |
| `net.debug_latency_ms` / `net.debug_loss` | `0` (testing: `delayed_driver` wraps the session's driver) |

Protocol: a new `input` message (unreliable) and a predicted-state block in the
state packet; `kNetProtocolVersion` is raised and the host rejects a different
`net.sim_rate` in the handshake.

## 8. Design decisions

- **D1. Host authoritative with input commands.** Rejected: owner-authority
  movement (trusts the client); delaying input on every peer (lockstep).
- **D2. Replay one object, not the world.** Box2D cannot be rewound cheaply,
  and re-simulating everything costs frames. So a predicted simulation uses
  its own collision queries (spec 47 section 6), not dynamic bodies.
- **D3. Generic interface.** A later platformer or vehicle reuses it.
  Rejected: prediction code inside the player controller.
- **D4. Scripts are not predicted.** Python state cannot be saved and restored.
  Scripts affect predicted objects on the host and arrive as corrections.

## 9. Constraints and invariants

- All of it runs on the render thread with the session lock held.
- Nothing received from a peer is applied as state by the host.
- Every value `step()` changes is in `save()`; a missing one shows as
  permanent corrections.
- Native and loopback drivers behave the same; wasm has loopback only.

## 10. Testing

Over `loopback_driver` with fixed seeds: zero corrections on an ideal link;
convergence under 100 ms latency, jitter and 10 % loss; a host-side knockback
corrects the client; a forged fast or over-long command gains nothing; replay
emits no events; a predicted spawn is replaced once; lag-compensated hits on a
moving target.
