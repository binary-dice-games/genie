# 46_network_prediction — implementation plan

Design: [DESIGN.md](DESIGN.md). Follow the steps in order, update this plan
before diverging, and tag each step with its result when done. Every step ends
with its tests passing over `loopback_driver`.

Starts after steps 1-8 of
[47_gameplay_characters](../47_gameplay_characters/PLAN.md), which provide
`src/net/sim_clock.hpp`. These steps use a small test simulation (a dot moving
between walls), not the character controller; that integration is step 9
there.

## Step 1 — Authority and interface

**Status: not started.**

**Goal:** objects can be declared predicted (DESIGN 3.1, 3.2).

**Deliverables:** `"Predicted"` in `NetworkComponent."authority"`;
`src/net/prediction.*` with `predicted_simulation`, `sim_step` and
registration in `network_manager`; the fixed clock driving registered
simulations offline and on the host; `is_authority`, `is_owner`, `is_remote`
and script roles for the new value.

**Tests:** role table of DESIGN 3.1 on host, owner and third peer; offline
stepping; a `Predicted` object without a simulation acts as `Server` and warns
once; existing networking tests unchanged.

## Step 2 — Protocol

**Status: not started.**

**Goal:** input and predicted state travel (DESIGN 4, 7).

**Deliverables:** the `input` message, the predicted-state block, raised
`kNetProtocolVersion`, `net.sim_rate` in the handshake, the `net.*` keys of
DESIGN 7; wire format in `docs/networking.md`.

**Tests:** round trips; truncated and random input rejected; mismatched
`sim_rate` or version refused with a reason.

## Step 3 — Host input buffer

**Status: not started.**

**Goal:** the host runs clients' input at a steady rate (DESIGN 4, steps 4-7).

**Deliverables:** per-object command buffer, jitter delay, repeat then
neutral, catch-up and drop limits; a check that the sender owns the object.

**Tests:** jitter, loss and reordering; starvation clears presses; a client
sending at 3 times the rate moves no further; input for another peer's object
is dropped and counted.

## Step 4 — Prediction and reconciliation

**Status: not started.**

**Goal:** the owner moves at once and converges on the host (DESIGN 4).

**Deliverables:** command and state history, redundant sending, ack handling,
rewind and replay, owned-field filtering in the replicator, ownership change
and scene load clearing history.

**Tests:** input shows on the next step at 200 ms latency; zero corrections on
an ideal link; convergence under latency, jitter and 10 % loss; a host-side
teleport corrects the owner; stale acks ignored; a replay emits no side
effect.

## Step 5 — Smooth correction

**Status: not started.**

**Goal:** small errors are not seen as jumps (DESIGN 4, step 10).

**Deliverables:** the draw-only visual offset on `pose_component`, decay over
`net.correction_ms`, snapping above `net.snap_distance`, interpolation between
the last two steps.

**Tests:** drawn position is continuous across a small correction and jumps on
a large one; simulation, collision and picking see the simulated position.

## Step 6 — Predicted spawns

**Status: not started.**

**Goal:** the shooter sees its projectile at once, and only one (DESIGN 5).

**Deliverables:** the spawn key in spawn messages, local copy registry, hand
over, 1 s expiry.

**Tests:** replaced exactly once; rejected by the host then expired; replay
does not create a second copy.

## Step 7 — Lag compensation

**Status: not started.**

**Goal:** hits are judged against what the shooter saw (DESIGN 6).

**Deliverables:** `src/net/lag_history.*`, `view_time` in commands,
`position_at()`, the clamp and the off setting.

**Tests:** hit on a moving target at its past position; limit respected; a
host-owned attacker is not rewound; history follows despawns.

## Step 8 — Statistics, scripts and measurements

**Status: not started.**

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
