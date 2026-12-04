# 39_networking — implementation plan

Design: [DESIGN.md](DESIGN.md). Follow the steps in order, update this plan
before diverging, and tag each step with its result when done. Every step ends
with its tests passing. Steps 1-10 need only the loopback driver; the UDP
driver arrives in step 11, so the whole replication model is tested
deterministically before real sockets are involved.

## Step 1 — Component, attributes and configuration

**Status: done.**

**Goal:** networked objects and replicated fields can be declared (DESIGN 7,
8.1, 13.2).

**Deliverables:** `src/net/net_attributes.hpp` (`Replicated`,
`Interpolated`); `src/scene/network_component.*` registered as
`"NetworkComponent"` (script alias `network`) with the fields of DESIGN 7;
`Replicated`/`Interpolated` added to the default fields of DESIGN 8.1;
`net.*` config defaults; a `replicated_fields(object)` helper resolving
defaults plus `include`/`exclude`; `src/net/CMakeLists` wiring and the
`GENIE_ENABLE_NET` option (no driver yet).

**Tests:** `src/net/tests/`: the component registers with its defaults and
round-trips through `scene::save()`/`load()`; `replicated_fields()` returns
the default set per class, honors `include` (all serialized fields of a class
without `Replicated`) and `exclude`; `Interpolated` on a non-float field is
rejected at registration.

## Step 2 — Driver interface and loopback driver

**Status: done.**

**Goal:** bytes move between in-process peers with controllable impairment
(DESIGN 5).

**Deliverables:** `src/net/net_driver.hpp`; `src/net/loopback_driver.*`
with a shared hub, reliable and unreliable channels, and seeded latency,
jitter, loss, duplication, reordering and per-link blocking; manual time
advance for tests.

**Tests:** reliable messages arrive once and in order under any impairment;
unreliable impairment statistics match the configured rates for a fixed seed;
payloads over `max_unreliable_payload()` are rejected; connect/disconnect
events on both ends; a blocked link never connects.

## Step 3 — Protocol encoding

**Status: done.** Deviation: object values carry a `u8` ownership epoch
(values from an earlier authority are dropped after a transfer) and field
identities are `component key, field key` pairs; see docs/networking.md.

**Goal:** every message of DESIGN 9.3/9.4 encodes and decodes (DESIGN 9.4).

**Deliverables:** `src/net/net_protocol.*`: varints, net ids, message kinds,
state packets with ack fields, bison field values; `kNetProtocolVersion`;
`docs/networking.md` with the "Wire format" section.

**Tests:** round trip of every message kind; truncated or oversized input is
rejected without reading out of bounds (fuzz-style loop over random bytes);
ack bitfield update and query over sequence wrap-around.

## Step 4 — Replicator core

**Status: done.** The manager logic is split between `network_manager.cpp`
(objects, spawns, authority) and `net_session.cpp` (peers, handshake,
routing); see DESIGN 17.

**Goal:** state of scene-file networked objects converges from an authority
to a receiver over a lossy link (DESIGN 6, 9.1, 9.2, 9.5).

**Deliverables:** `src/net/replicator.*`: net-id table (origin 0 only in this
step), per-field last-encoded value and change sequence, per-peer ack
tracking and pending sets, packet budget with oldest-pending-first order,
apply with change-sequence ordering and the non-authority write warning;
`network_manager` skeleton in `genie::context` with `receive()`/`send()` in
`update_session()` (DESIGN 13.1) and `debug_step(dt)`.

**Tests:** two sessions over loopback, a scene with networked objects:
changes made by a field write, through `as<T>()&`, through
`pose_component::set_position()` and through the script bridge all arrive;
convergence under 20 % loss, duplication and reordering (fixed seeds); an
unchanged field is not re-sent after it is acknowledged; a local write on
the receiver is overwritten and warned once; budget limits are respected.

## Step 5 — Network session and join snapshot

**Status: done.** The content hash covers every `.scene` file of the
project, not only the active one (DESIGN 17).

**Goal:** peers join, leave and late-join into the current state (DESIGN
10.1, 10.4, 10.5).

**Deliverables:** `src/net/net_session.*`: handshake (version, project id,
content hash), peer ids, `peer_list`, timeouts and `bye`; `scene_load` and
the loaded/snapshot sequence; destroyed scene-file object set;
`peer_joined`/`peer_left`/`session_ended` events; play-mode gating;
`network_manager` bison methods `host`, `connect`, `disconnect`, `state`,
`local_peer`, `peers`.

**Tests:** mismatched version or content hash is rejected with a reason; a
peer joining after changes receives the current values, not the scene file's;
a scene-file object destroyed on the host before a join is absent on the
joiner; a host scene change reaches every peer and re-snapshots; a non-host
scene load raises; host leaving ends the session on peers; timeout detection;
stopping play mode disconnects.

## Step 6 — Spawn, destroy, reparent and ownership

**Status: done.** Deviation: prefab instances are spawned as serialized
subtrees too (DESIGN 17).

**Goal:** runtime objects replicate (DESIGN 8.2, 9.3, 10.3).

**Deliverables:** runtime net-id allocation `(peer, serial)`; spawn messages
for prefab instances and serialized subtrees, with pre-order net ids;
`spawned` acks gating state; destroy, reparent, component added/removed;
permission rules of DESIGN 10.3 including host `owner=`; `on_owner_leave`;
`ownership_request`/`ownership_changed`, `set_owner`, `request_ownership()`.

**Tests:** prefab and subtree spawns arrive with matching replicated values
and nested net ids; state sent before the spawn ack is withheld; a non-host
spawning a Server-authority object fails; destroy by a non-authority is
rejected by the host; reparent and component add/remove replicate; owner
disconnect destroys or transfers per `on_owner_leave`; ownership transfer
moves authority (the new owner's writes win); a late joiner receives runtime
spawns in parent-before-child order.

## Step 7 — Authority and physics

**Status: done.** The `Network` performance row (spec 38) was added here,
with the tick-loop hooks.

**Goal:** remote bodies follow the replicated state (DESIGN 10.2).

**Deliverables:** `network_manager::is_remote(object)`; `physics_manager`
makes remote non-Static bodies kinematic, driven by the displayed pose and
replicated `velocity`; host-side validation of every received message
(DESIGN 14) with drop counters and disconnect on repeated violations.

**Tests:** a dynamic body on the receiver is kinematic and tracks the
authority's position; its authority still simulates it normally; triggers
fire on both apps; a forged state message for a field the sender is not
authority for is dropped and counted.

## Step 8 — Clock sync and interpolation

**Status: done.**

**Goal:** remote motion is smooth (DESIGN 11).

**Deliverables:** `src/net/interpolator.*`: ping/pong clock estimate with
lowest-RTT filtering, host time in state packets, sample buffers per
`Interpolated` field, interpolation, bounded extrapolation, snap threshold;
the manager writes displayed values through the pose setters; `interpolate`
option honored.

**Tests:** with an injected clock: estimated offset within 2 ms under
symmetric jitter; displayed position is the linear blend at `render_time`;
extrapolation stops at `max_extrapolation_ms`; a teleport snaps; rotation
takes the shortest arc; authority objects are never interpolated; over
loopback with 15 % loss, a constant-velocity object's displayed path has no
backward steps.

## Step 9 — Script roles and `genie.multiplayer`

**Status: done.** `genie.multiplayer.sender` exists (the local peer until
step 10 adds remote calls).

**Goal:** scripts run where their class says (DESIGN 12.1, 12.2).

**Deliverables:** `ServerBehaviour`/`OwnerBehaviour` in `genie_module.py`;
`script_manager` reconcile by role, recreation on role change;
`is_host`/`is_owner`/`is_authority`; `genie.multiplayer` (`active`,
`is_host`, `local_peer`, `peers`, `host`, `connect`, `disconnect`);
`owner=` on `instantiate`/`spawn`/`clone`; `docs/scripting.md` section.

**Tests:** host, owner and third peer each run exactly the expected
instances; ownership transfer destroys and creates `OwnerBehaviour`
instances with their callbacks; offline, all three classes run; non-host
`owner=` raises.

## Step 10 — Network variables and remote calls

**Status: done.** `@genie.rpc` is a plain decorator (no function
attributes needed); the class-level `rpc = (...)` tuple works too.

**Goal:** scripts share game state and ask the authority to act (DESIGN
12.3, 12.4).

**Deliverables:** `genie.NetVar`; schema extraction; `ScriptComponent`
`"net"` map (`Replicated`, compared per entry); `self.net`/`obj.net`
proxies; per-variable authority; `on_net_changed`; `get_script_state()`
includes `net`; `@genie.rpc` (or the tuple fallback, DESIGN 16);
`genie.send` forwarding; `genie.multiplayer.broadcast` and `sender`;
argument kind checks.

**Tests:** a host-authority NetVar on an Owner-authority object is writable
only on the host; writes elsewhere raise `PermissionError`; a joiner sees
current values; `on_net_changed` fires once per remote change; the
key-and-door example of DESIGN 12.4 opens the door on all apps;
non-`@rpc` methods are never forwarded; invalid argument kinds raise before
sending; `sender` is the caller's peer.

## Step 11 — UDP driver and peer-to-peer routing

**Status: done.** ENet v1.3.18. The driver has no I/O thread: `poll()`
services ENet once per frame. The default driver comes from
`make_default_net_driver()` (`no_udp_driver.cpp` without the option).

**Goal:** real network play, both topologies (DESIGN 3, 5, 9.6).

**Deliverables:** `extern/enet` submodule (pin a release, MIT);
`src/net/udp_driver.*` behind `GENIE_ENABLE_NET`; P2P mesh link setup from
`peer_list`, direct owner routing, host relay fallback; client-server relay
through the host; `docs/building.md` notes.

**Tests:** localhost two-app smoke test over UDP (connect, replicate,
disconnect); three-peer P2P over loopback: owner state reaches peers
directly; a blocked pair falls back to host relay and still converges;
client-server and P2P produce identical end states for the same script run.

## Step 12 — App integration, documentation and demo

**Goal:** a user can run a multiplayer game from the `genie` app (DESIGN
13.3).

**Deliverables:** `--net_host`, `--net_connect`, `--net_mode`, `--net_name`
in `app/app_options.*`; `stats` and `set_owner` bison methods;
`docs/networking.md` user guide; README "Further Documentation" row; a
two-player demo scene in `projects/demo` (each player an Owner avatar
spawned by the host, a host-authority door opened by a key pickup);
spec 38 `Network` row if spec 38's rows exist.

**Tests:** option parsing (conflicts, game mode only); two `genie`
processes on localhost with `--exit_after_frames` and `--screenshot`: the
client's screenshot shows the host's avatar at the replicated position.

**Status: done.** `tests/test_app_options.cpp` (`AppOptionsNetTest`),
`tests/test_demo_multiplayer.cpp` (two processes; the client's screenshot
shows the host's avatar and its own), `src/net/tests/test_net_demo.cpp`
(the demo script's key opens the door on every app, late joiners
included). Deviations: DESIGN 17.

## Step 13 — Measurements

**Goal:** know the cost before declaring it done (DESIGN 16).

**Deliverables:** a benchmark with 100, 500 and 2000 networked moving
objects: `send()` CPU time per net tick, bytes per second per peer, and
convergence time under 10 % loss; results recorded in DESIGN 16.

**Tests:** the benchmark runs in CI as a smoke run (small count) without
timing assertions.

**Status: done.** `src/net/tests/net_bench.cpp` (`genie_net_bench`);
results in DESIGN 16.1. The repository has no CI workflow: ctest runs the
smoke run (20 objects) with the other tests.

## Completion Criteria

- All step tests pass on Linux; native Windows and MSYS2 build with
  `GENIE_ENABLE_NET` on; the wasm build compiles with only the loopback
  driver.
- Two `genie` apps on localhost play the demo scene in both client-server
  and P2P mode: avatars move smoothly, the door opens on both, a third app
  joining late sees the current state.
- Offline play of the same project is unchanged.
- `docs/networking.md`, `docs/scripting.md`, README and `spec/INDEX.md` are
  current; DESIGN.md records any deviations.

**Status (Linux):** step tests pass; two and three `genie` apps join the
demo on localhost in client-server and P2P mode and show every player's
avatar, a late joiner included; offline play is unchanged; docs and INDEX
are current. The door opening (on every app and for late joiners) is
covered by the loopback test that runs the demo's script; walking needs
keyboard input, so smooth motion between real apps was not watched.
Native Windows, MSYS2 and the wasm build were not built in this
environment and remain to be verified.
