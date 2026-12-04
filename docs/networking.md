# Networking

Multiplayer for genie scenes: one app hosts, others join, and the objects
with a `NetworkComponent` stay in step on every app. Design:
[spec/39_networking/DESIGN.md](../spec/39_networking/DESIGN.md).

## Quick start: the demo

The demo project's `scenes/multiplayer.scene` is a two-player room: the
host spawns an avatar for every player, each player walks their own, and
the gem (the key) opens the door for everybody.

```sh
genie --scene=scenes/multiplayer.scene --net_host                        # app 1
genie --scene=scenes/multiplayer.scene --net_connect=127.0.0.1           # app 2
genie --scene=scenes/multiplayer.scene --net_connect=192.168.1.20:4000   # another machine
```

Both apps open the same project. UDP needs a build with `GENIE_ENABLE_NET`
(on by default on desktop; [building.md](building.md)). The same scene
plays offline without any flag.

## Hosting and joining

| Flag | Meaning |
|---|---|
| `--net_host[=port]` | Host on this UDP port (default: config `net.port`, 27015). |
| `--net_connect=address[:port]` | Join the host there (IPv6: `[::1]:27015`). |
| `--net_mode=client_server\|p2p` | Host only; joiners use the host's mode. |
| `--net_name=<name>` | Display name shown to the other players. |

Every `--net_*` flag implies `--mode=game`; with `--mode=editor` it is an
error. The app hosts or joins once its scene is loaded; a joiner then loads
the host's active scene and receives its current state.

From code, the `network_manager` (`find_manager("network_manager")` over
RMI, the C ABI or Python) has `host` (`port`, `mode`, `address`, `name`),
`connect` (`address`, `port`, `name`), `disconnect`, `state`, `local_peer`,
`peers`, `stats` (per peer: RTT, loss, bytes in/out, pending fields, direct
link) and `set_owner` (`object`, `peer`).

The host must run the same project content: a joiner whose package catalog
(or, unpackaged, project files) differs is rejected with a reason.

## Topologies

Both modes have one host, which runs `ServerBehaviour` scripts and decides
Server-authority values.

- **client_server:** every player links only to the host, which relays
  owners' values to the others.
- **p2p:** players also link to each other directly, so owner values skip
  the host. A pair that cannot link directly falls back to the host relay.

## What is shared

An object is networked when it has a `NetworkComponent`:

| Field | Meaning |
|---|---|
| `authority` | `Server`: the host decides its values. `Owner`: its owner does (avatars, anything a player drives). |
| `owner` | The owner's peer id; set by the host (`owner=` on spawn, `set_owner`, ownership requests). |
| `include` / `exclude` | Component classes to replicate beyond, or instead of, the defaults. |
| `interpolate` | Show remote motion smoothly (default on). |
| `on_owner_leave` | `Destroy` (default) or `TransferToHost` when the owner disconnects. |

Replicated by default: the object's `name` and `visible`; the pose
(position, rotation and scale interpolated); a rigidbody's velocity;
`AnimatedMeshComponent` animation, playing, loop, frame rate and colour;
`MaterialComponent` material; `TextComponent` text and colour; script
network variables. Adding or removing a component, reparenting, spawning
and destroying are replicated too.

Only the authority's writes count: on other apps a write to a replicated
field is overwritten by the next received value (and logged as a warning).
A remote object's physics body is kinematic, driven by the received pose.

## Scripting

`ServerBehaviour` runs on the host, `OwnerBehaviour` on the owner,
`Behaviour` everywhere; offline all three run. Network variables
(`genie.NetVar`), remote calls (`@genie.rpc`, `genie.send`,
`genie.multiplayer.broadcast`), `genie.multiplayer` and the `peer_joined`,
`peer_left` and `session_ended` events are described in
[scripting.md](scripting.md#multiplayer). The demo's
`projects/demo/assets/scripts/demos/multiplayer.py` uses each of them.

## Configuration

`genie::config` keys (project settings or `--config`):

| Key | Default | Meaning |
|---|---|---|
| `net.port` | `27015` | Default host/connect port. |
| `net.tick_rate` | `30` | State packets per second. |
| `net.interp_delay_ms` | `100` | How far behind remote objects are shown. |
| `net.max_extrapolation_ms` | `0` | How long motion continues past the last received value. Above 0, sudden stops and turns overshoot and jump back. |
| `net.snap_distance` | `256` | A jump larger than this teleports instead of blending. |
| `net.timeout_ms` | `5000` | Silence before a peer counts as gone. |
| `net.max_packets_per_tick` | `4` | Unreliable packets per peer per tick. |
| `net.max_peers` | `16` | Players per session, host included. |

## Measuring

`network_manager.stats` reports per-peer RTT, loss, bytes and pending
fields at runtime. `genie_net_bench` (`GENIE_NET_BENCH_OBJECTS=100,500,2000`)
measures the host's `send()` cost, bandwidth and convergence under loss;
results are in the design's section 16.1. A peer's bandwidth is capped at
`net.max_packets_per_tick` x 1200 bytes per tick.

## Limits (v1)

- No encryption or authentication: play on a LAN or with trusted peers.
  Owner authority trusts the owner; keep scores and pickups in host-side
  NetVars changed by validating RPCs.
- No client-side prediction: a player pushing a Server-authority object
  sees it react after a round trip.
- No NAT traversal: the host's port must be reachable.

## Wire format

Version `kNetProtocolVersion` = 1 (`src/net/net_protocol.hpp`). Every
message is one driver payload:

```
u8 version        kNetProtocolVersion
u8 kind           msg_kind
...body           depends on kind
```

Primitives:

| Name | Encoding |
|---|---|
| `u8`, `u16`, `u32` | big-endian fixed width |
| `varint` | unsigned LEB128 (7 bits per byte, low group first, high bit = more) |
| `str`, `bytes` | `varint length`, then the bytes |
| `key` | `u32`: the bison key hash |
| `net_id` | `varint origin, varint serial` (origin 0 = scene-file object, serial = its `"id"`; otherwise the spawning peer and its counter) |
| `field` | bison's binary field serialization: `u8 tag` (the `bison::field` alternative index), then the value big-endian; vectors and strings are `varint count` + elements; a `dynamic_ptr` is `u8 present`, then `varint field_count` and `key, field` pairs |
| `object` | `bytes` holding a bison dynamic's field list (`varint count`, `key, field` pairs), instantiated by its `__class__`/`__namespace__` fields |
| `values` | `net_id, u8 epoch, varint field_count`, then per field `key component, key field, varint change_seq, field value`. `component` 0 is the object itself, `0x80000001` a `ScriptComponent` NetVar (field = variable name), otherwise the component's class key |
| `where` | `u8 has_parent`, then `net_id parent` or `key layer`, then `key entry` (the key in the parent's `children` or the layer's `objects`) |

Messages (`R` = reliable channel, `U` = unreliable):

| Kind | # | Ch | Body |
|---|---|---|---|
| `hello` | 1 | R | `str project_id, varint content_hash, str name, str listen_address, varint listen_port` |
| `welcome` | 2 | R | `u8 peer_id, u8 mode (0 client-server, 1 p2p), varint host_time_ms` |
| `reject` | 3 | R | `str reason` |
| `peer_list` | 4 | R | `u8 mode, varint count`, per peer `u8 id, str name, str address, varint port` |
| `scene_load` | 5 | R | `varint load_id, str path, str name` |
| `scene_loaded` | 6 | R | `varint load_id` |
| `snapshot_begin` / `snapshot_end` | 7 / 8 | R | `varint load_id` |
| `spawn` | 9 | R | `net_id id, u8 owner, where, varint n, n x net_id (networked objects of the subtree, pre-order), object subtree` |
| `spawned` | 10 | R | `net_id` |
| `destroy` | 11 | R | `net_id` |
| `component_added` | 12 | R | `net_id, key entry, object component` |
| `component_removed` | 13 | R | `net_id, key entry` |
| `reparent` | 14 | R | `net_id, where` |
| `ownership_request` | 15 | R | `net_id` |
| `ownership_changed` | 16 | R | `net_id, u8 owner, u8 epoch` |
| `rpc` | 17 | R | `net_id target, u8 dest (0 = broadcast), u8 sender, str name, object args` |
| `time_ping` | 18 | U | `varint client_time_ms` |
| `time_pong` | 19 | U | `varint client_time_ms, varint host_time_ms` |
| `bye` | 20 | R | `str reason` |
| `state` | 21 | U | `u16 seq, u16 ack, u32 ack_bits, varint host_time_ms, varint n, n x values` |
| `field_values` | 22 | R | `varint n, n x values` (join snapshot) |
| `link_hello` | 23 | R | `u8 peer_id` (P2P direct link) |
| `link_status` | 24 | R | `varint n, n x u8 peer` (P2P: direct links, to the host) |

State packets: `seq` starts at 1 and skips 0 on wrap-around, so `ack = 0`
with `ack_bits = 0` means "nothing received yet". `ack` is the newest
sequence received from the other side, bit `i` of `ack_bits` acknowledges
`ack - 1 - i`. A packet never exceeds the driver's
`max_unreliable_payload()`.

Decoders reject a wrong version or kind, trailing bytes, truncated input and
any count larger than the bytes left; nested dynamics are limited to 16
levels; messages are limited to 4 MiB.
