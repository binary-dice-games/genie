# 46_network_prediction — implementation plan

Design: [DESIGN.md](DESIGN.md). Follow the steps in order, update this plan
before diverging, and tag each step with its result when done. Every step ends
with its tests passing over `loopback_driver`.

Independent of [47_gameplay_characters](../47_gameplay_characters/PLAN.md):
these steps use a small test simulation (a dot moving between walls), not the
character controller; that integration is step 9 there.

## Step 1 — Authority and interface

**Status: done.** `game_time` reaches the clock through `net_services`. The
one-time warning is logged but not asserted.

**Goal:** objects can be declared predicted (DESIGN 3.1, 3.2).

**Deliverables:** `"Predicted"` in `NetworkComponent."authority"`;
`src/net/prediction.*` with `predicted_simulation`, `sim_step` and
registration in `network_manager`; `src/net/sim_clock.hpp` (fixed
`net.sim_rate`, at most 5 steps, time scale); the fixed clock driving registered
simulations offline and on the host; `is_authority`, `is_owner`, `is_remote`
and script roles for the new value.

**Tests:** role table of DESIGN 3.1 on host, owner and third peer; offline
stepping; a `Predicted` object without a simulation acts as `Server` and warns
once; existing networking tests unchanged.

## Step 2 — Protocol

**Status: done.** Wire version 2; `input` is message 25.

**Goal:** input and predicted state travel (DESIGN 4, 7).

**Deliverables:** the `input` message, the predicted-state block, raised
`kNetProtocolVersion`, `net.sim_rate` in the handshake, the `net.*` keys of
DESIGN 7; wire format in `docs/networking.md`.

**Tests:** round trips; truncated and random input rejected; mismatched
`sim_rate` or version refused with a reason.

## Step 3 — Host input buffer

**Status: done.** Predicted states go in state packets of their own.

**Goal:** the host runs clients' input at a steady rate (DESIGN 4, steps 4-7).

**Deliverables:** per-object command buffer, jitter delay, repeat then
neutral, debt and drop limits; a check that the sender owns the object.

**Tests:** jitter, loss and reordering; starvation clears presses; a client
sending at 3 times the rate moves no further; input for another peer's object
is dropped and counted.

## Step 4 — Prediction and reconciliation

**Status: done.** Stale acks are only exercised through reordering, without a
test of their own.

**Goal:** the owner moves at once and converges on the host (DESIGN 4).

**Deliverables:** command and state history, redundant sending, ack handling,
rewind and replay, owned-field filtering in the replicator, ownership change
and scene load clearing history.

**Tests:** input shows on the next step at 200 ms latency; zero corrections on
an ideal link; convergence under latency, jitter and 10 % loss; a host-side
teleport corrects the owner; stale acks ignored; a replay emits no side
effect.

## Step 5 — Smooth correction

**Status: done.** The offset lives on `pose_component` and
`object::draw_transform()` applies it; rendering, culling, lights, shadows and
the game camera use it. Not checked on screen yet.

**Goal:** small errors are not seen as jumps (DESIGN 4, step 10).

**Deliverables:** the draw-only visual offset on `pose_component`, decay over
`net.correction_ms`, snapping above `net.snap_distance`, interpolation between
the last two steps.

**Tests:** drawn position is continuous across a small correction and jumps on
a large one; simulation, collision and picking see the simulated position.

## Step 6 — Predicted spawns

**Status: done.** `network_manager::predict_spawn()`, called from `step()`;
the key is three new fields of the spawn message.

**Goal:** the shooter sees its projectile at once, and only one (DESIGN 5).

**Deliverables:** the spawn key in spawn messages, local copy registry, hand
over, 1 s expiry.

**Tests:** replaced exactly once; rejected by the host then expired; replay
does not create a second copy.

## Step 7 — Lag compensation

**Status: done.** `track_hit_target()` and `position_at()`; history is
recorded once per frame in `simulate()`.

**Goal:** hits are judged against what the shooter saw (DESIGN 6).

**Deliverables:** `src/net/lag_history.*`, `view_time` in commands,
`position_at()`, the clamp and the off setting.

**Tests:** hit on a moving target at its past position; limit respected; a
host-owned attacker is not rewound; history follows despawns.

## Step 8 — Statistics, scripts and measurements

**Status: done.** The panel rows are not covered by a test and were not checked
on screen. Measured with `genie_net_bench` (Release, MSVC, loopback): one
predicted object at a 200 ms round trip costs a median 3.7 us per `simulate()`
on the client, and 6.1 us for a `receive()` that rewinds and replays. The
replication table with the changes in:

| Objects | send() median ms | send() p95 ms | Host -> joiner bytes/s | Converge @10% loss ms |
|---:|---:|---:|---:|---:|
| 100 | 0.322 | 0.568 | 82990 | 33 |
| 500 | 1.540 | 2.579 | 139081 | 231 |
| 2000 | 8.880 | 10.580 | 137444 | 891 |

**Goal:** prediction can be observed and its cost is known (DESIGN 7).

**Deliverables:** `corrections_per_s`, `mean_error`, `input_buffer` in
`stats()`; `genie.multiplayer.predicted`; a row in the performance panel;
`docs/networking.md` updated, including removing the "no prediction" limit; a
prediction case in `net_bench`, results recorded here.

**Tests:** counters match a forced correction; script query on each role.

## Completion Criteria

- A predicted object responds on the next step and matches the host within
  `net.prediction_tolerance` once input stops, under 150 ms latency and 10 %
  loss.
- A modified client cannot move faster or further than the host allows.
- All spec 39 tests still pass; `docs/networking.md` is current.
