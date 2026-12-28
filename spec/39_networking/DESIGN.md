# 39_networking — multiplayer game-state replication (`src/net`)

Builds on [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md)
(managers own live state, components hold data, every capability a bison
field or method), [../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md)
(objects, stable ids, components), [../11_physics/DESIGN.md](../11_physics/DESIGN.md)
(pose sync from Box2D), [../23_scripting/DESIGN.md](../23_scripting/DESIGN.md)
(`Behaviour`, params, `genie.send`, tick order), [../24_prefabs/DESIGN.md](../24_prefabs/DESIGN.md)
(prefab instantiation) and [../35_async_loading/DESIGN.md](../35_async_loading/DESIGN.md)
(one active scene, async loads).
**Status: proposed.** Implementation steps: [PLAN.md](PLAN.md).

## 1. Purpose and scope

Several genie applications connect and keep the game state of one scene
synchronized, so every player sees the same world. Both a client-server and
a peer-to-peer topology are supported by one replication model (section 3).

In scope (v1):

- A `NetworkComponent` marking which objects are replicated, with two
  authority roles: **Server** (the host decides) and **Owner** (the app that
  spawned the object decides).
- A per-session `network_manager` that detects changes, sends them, applies
  remote changes, replicates spawn/destroy, and brings late joiners up to
  date.
- A pluggable `net_driver` interface. Drivers: **UDP** (ENet, the default)
  and **loopback** (in-process, with simulated loss/latency, for tests).
- Smooth display of remote motion: snapshot interpolation of fields marked
  `Interpolated` (pose position, rotation and scale).
- Scripting: `ServerBehaviour` and `OwnerBehaviour` base classes, network
  variables (`genie.NetVar`), remote calls (`@genie.rpc` through
  `genie.send`) and a `genie.multiplayer` module.
- `genie` app command-line options and bison methods to host, connect and
  disconnect.

Not in scope (v1), designed so they can be added later:

- Browser multiplayer: the wasm build only has the loopback driver
  (browsers cannot open UDP sockets; a WebRTC or WebSocket driver is a new
  `net_driver`, section 5).
- Host migration: if the host leaves, the network session ends.
- Client-side prediction and server reconciliation (designed in
  [../46_network_prediction/DESIGN.md](../46_network_prediction/DESIGN.md)).
- Encryption, authentication and NAT traversal / relay servers. v1 targets
  LAN and trusted direct connections (section 14).
- Value quantization and compression beyond varints (section 9.4).
- A renderer-less dedicated server mode (a dedicated host runs game mode
  with `SDL_VIDEODRIVER=offscreen`).
- Editor multi-client play mode, a network statistics panel and MCP tools.

## 2. Terms

| Term | Meaning |
|---|---|
| **App** | One running genie session taking part in a network session. |
| **Peer** | An app as seen by the others; identified by a `peer_id` (`uint8`, 1-254). |
| **Host** | The peer that created the network session (`peer_id` 1). Holds Server authority, admits peers, sends join snapshots. |
| **Network session** | The set of connected peers sharing one replicated scene. |
| **Networked object** | An object with a `NetworkComponent`. |
| **Authority** | The one peer allowed to change a replicated value. Others receive it. |
| **Owner** | The peer an object's Owner-authority values belong to. |
| **Net id** | Network-wide object identity (section 6). |
| **Net tick** | One send pass of `network_manager` (default 30 Hz), independent of the frame rate. |

## 3. Topology: one model with a host

Every network session has exactly one host, in both topologies:

| | Client-server | Peer-to-peer |
|---|---|---|
| Links | Every peer connects only to the host. | Every peer connects to the host and directly to every other peer (full mesh). |
| Server-authority values | Host → all. | Host → all. |
| Owner-authority values | Owner → host → others (host relays). | Owner → every peer directly. |
| Spawn/destroy of owner objects | Owner → host → others. | Owner → every peer directly. |
| Join snapshot | Host. | Host (it receives every owner's state too). |

A P2P peer that cannot open a direct link to another peer (the link handshake
times out) falls back to relaying through the host for that pair, so P2P
never fails where client-server would work. The mode is chosen by the host
when it creates the session and announced in the handshake.

**Why one model:** the Server authority role needs a referee even in P2P.
With a host in both topologies, the replication code, the script semantics
(`ServerBehaviour` runs on the host) and the join path are identical; the
topology only decides which links carry which messages (section 9.6).

A dedicated server is a host whose own player never spawns an avatar.

## 4. Architecture overview

```
 NetworkComponent (data, on objects)      ScriptComponent "net" map (NetVars)
          \                                     /
           v                                   v
  network_manager (per session, "__GenieNetworkManager")
    |- replicator: net-id table, per-field change detection, per-peer acks
    |- interpolator: sample buffers for Interpolated fields
    |- session: peers, handshake, clock sync, join snapshots, scene loads
    |- rpc router: genie.send forwarding, broadcasts
    `- net_driver (interface)
          |- udp_driver      (ENet; native builds)
          `- loopback_driver (in-process; tests, wasm)
```

- `NetworkComponent` holds only data (authority, owner, options). The
  manager owns every piece of live state, keyed by net id, like every other
  manager keys off `object::id()`.
- The manager is a session-scoped singleton created by
  `context::attach_managers()` and reachable over RMI like the
  others.
- The replicated wire payload uses bison's binary field serialization; the
  packet framing is genie's own (section 9).
- No bison or wish change is required.

## 5. `net_driver` interface (`src/net/net_driver.hpp`)

The driver moves bytes between peers; it knows nothing about objects.

```cpp
enum class net_channel : uint8_t {
  reliable,     // ordered, retransmitted until delivered
  unreliable,   // may be lost, duplicated or reordered; never fragmented
};

struct net_driver_event {
  enum class kind { connected, disconnected, received } type;
  net_link_id link;               // driver-local link handle
  net_channel channel;
  std::vector<std::byte> payload; // received only
};

class net_driver {
 public:
  virtual ~net_driver() = default;
  virtual bool listen(const net_endpoint& local) = 0;          // host side
  virtual net_link_id connect(const net_endpoint& remote) = 0; // async
  virtual void close(net_link_id link) = 0;
  virtual void send(net_link_id link, net_channel channel,
                    std::span<const std::byte> payload) = 0;
  /// Moves every pending event into @p out. Called on the render thread.
  virtual void poll(std::vector<net_driver_event>& out) = 0;
  virtual size_t max_unreliable_payload() const = 0;           // e.g. 1200
  virtual net_link_stats stats(net_link_id link) const = 0;    // rtt, loss, bytes
};
```

- Drivers may run their own I/O thread; events cross to the render thread
  through a `bison::synchronized` queue drained by `poll()`.
- `udp_driver` wraps ENet (vendored as `extern/enet`, MIT): one ENet host,
  channel 0 reliable, channel 1 unsequenced unreliable. Built when
  `GENIE_ENABLE_NET` is on (default on for native builds, off for wasm).
- `loopback_driver` connects drivers in one process through a shared
  in-memory hub. It simulates latency, jitter, loss, duplication and
  reordering on the unreliable channel from a seeded RNG, so tests are
  deterministic. It is always built.
- A future WebRTC/WebSocket driver implements the same interface; nothing
  else changes.

## 6. Identity

Object `"id"`s are 32-bit values seeded per process
(`bison::rmi::shared::generate_id()`), so two apps spawning independently can
produce the same id. Replication therefore never relies on `"id"` matching
across apps, except for objects loaded from the same scene file.

A **net id** is the pair `(origin, serial)`:

| Object | origin | serial |
|---|---|---|
| Loaded from the scene file | `0` | the object's `"id"` from the file (identical on every app) |
| Spawned at runtime | the spawning peer's `peer_id` | a per-peer counter, starting at 1, never reused in a network session |

`NetworkComponent."net_id"` stores it as a two-element `int32` vector field
(bison has no 64-bit integer type), read-only. A replica created on a
receiving app gets a fresh local `"id"` from `object::create()`; the
manager's `net id → object` table maps between the two. Object references
on the wire (parent, RPC arguments, NetVars holding objects) are always
encoded as net ids; a reference to a non-networked object is an error.

## 7. `NetworkComponent` (`src/scene/network_component.hpp`)

Registered `"NetworkComponent"`, script alias `network`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `authority` | `key_t` | `"Server"` | `"Server"` or `"Owner"`. |
| `owner` | `int32` | `0` | Owner `peer_id`; set by the manager at spawn or transfer; read-only for scripts. `0` = host (offline: the local app). |
| `net_id` | `int32[2]` | `[0, 0]` | Section 6; set by the manager; read-only. |
| `include` | `string` | `""` | Comma-separated component classes to replicate **in addition** to their defaults (all their `Replicated` fields, or every serialized field if the class marks none). |
| `exclude` | `string` | `""` | Comma-separated component classes not to replicate. |
| `interpolate` | `bool` | `true` | Interpolate `Interpolated` fields on non-authority apps (section 11). |
| `on_owner_leave` | `key_t` | `"Destroy"` | `"Destroy"` or `"TransferToHost"`: what happens to Owner-authority objects when their owner disconnects. |

Bison methods: `is_authority()`, `is_owner()`, `request_ownership()`
(section 10.3). All scriptable.

**Children.** A `NetworkComponent` covers its own object only: the object's
own fields (`name`, `visible`) and its components. A child that must stay in
sync needs its own `NetworkComponent`. Spawning a networked object still
sends its whole subtree (section 8.2), so non-networked children (a VFX
child, a collider) exist on every app; they are simply not kept in sync
afterwards.

**Editor.** Shown in the Inspector like any component; `net_id` and `owner`
are read-only. Adding it in edit mode to a scene object makes the object a
scene-file networked object (origin 0).

## 8. What is replicated

### 8.1 Field selection

Two genie attributes (`src/net/net_attributes.hpp`, beside
`src/scripting/script_attributes.hpp`):

- `Replicated` — on a field registration: replicate this field by default.
- `Interpolated` — implies `Replicated`; non-authority apps display the
  value through the interpolator (section 11). Allowed on `float` and float
  vector fields only.

Defaults set by this project:

| Class | Replicated fields |
|---|---|
| `Object` (base) | `name`, `visible` |
| `PoseComponent` | `position`, `rotation`, `scale` (Interpolated); `depth`, `sort_order` |
| `RigidbodyComponent` | `velocity` (used for extrapolation and for kinematic replicas, section 10.2) |
| `SpriteComponent` | `image`, `color` (the frame override is never replicated: each app's playback sets its own) |
| `AnimatedSpriteComponent` | `animation`, `playing`, `loop`, `frame_rate` |
| `AnimationComponent` (spec 37) | none: its playback state lives in `property_animation_manager`, started by `play()`; use a `broadcast` RPC to play on every app (section 16) |
| `TextComponent` | `text`, `color` |
| `ScriptComponent` | the `net` map only (section 12.3); never `slots`/`params` |

A component class with no `Replicated` field is not replicated unless named
in `include` (then every serialized field is). Components without a default
are therefore opt-in, which keeps editor metadata, sort settings and other
static data off the wire. Adding or removing a whole component on a
networked object at runtime is replicated as a reliable message (section 9.3).

Fields are compared and sent at field granularity: a vector field is one
unit (all its elements).

### 8.2 Spawn content

| How the object was created | Spawn message carries |
|---|---|
| `genie.scene.instantiate(prefab)` / `prefab_manager` | prefab path, name, parent net id, layer, plus the current value of every replicated field of every networked object in the instance |
| `genie.scene.spawn`, `genie.scene.clone`, RMI `instantiate` + link | the object's whole subtree, bison-serialized (as `scene::save()` writes an object) |

Every networked object inside a spawned subtree gets its own net id,
allocated in subtree pre-order and listed in the message, so receivers map
them without a round trip.

## 9. Replication

### 9.1 Change detection (snapshot compare)

bison has no field-change notification, and field writes do not go through
one place (`as<T>()` returns a reference; hot accessors cache a `field*`;
the script bridge writes directly), so write hooks would miss writes and
slow every field write in the engine. Instead, at each net tick the
authority compares:

- For each networked object it is authority for, for each replicated field,
  the manager keeps the **last encoded value** (the field's bison binary
  serialization) and a **change sequence** (the net tick it last changed).
- Encoding the current value and comparing bytes catches every write path
  (scripts, physics, animation, RMI, the editor).
- Cost: (replicated fields × networked objects owned by this app) encodes per
  net tick. A typical scene (a few hundred networked objects, ~8 fields
  each) is a few thousand small encodes at 30 Hz. Per-field `field*` caching,
  as in `ui_element`/`component` hot accessors, avoids repeated lookups.
- A later optimization may skip comparing fields whose class declares a
  revision counter; not needed for v1.

### 9.2 Unreliable state stream (latest value wins)

State updates go on the unreliable channel:

- Every state packet has a 16-bit packet sequence and carries the
  receiver's ack (latest received sequence plus a 32-bit bitfield of the
  previous ones).
- For each peer, the sender tracks per (object, field) the change sequence
  the peer has acknowledged. A field is **pending** for a peer while its
  change sequence is newer than the acknowledged one. Pending fields are
  sent every net tick until a packet containing their latest value is
  acknowledged. A lost packet therefore costs nothing extra: the next packet
  carries the newest value anyway.
- Each field value is sent with its change sequence; a receiver applies it
  only if it is newer than the one it last applied (handles reordering and
  duplicates).
- **Budget:** a packet never exceeds `max_unreliable_payload()`; at most
  `net.max_packets_per_tick` packets go to a peer per net tick. When pending
  data exceeds the budget, objects are served oldest-pending first, so
  every object progresses.
- **Spawn gating:** state for an object is sent to a peer only after that
  peer has acknowledged the object's spawn (the reliable channel's
  delivery, confirmed by the peer's `spawned` reply). Receivers drop state
  for unknown net ids.

### 9.3 Reliable messages

On the reliable channel, in order per link:

| Message | Sent by | Purpose |
|---|---|---|
| `hello` / `welcome` / `reject` | joiner / host | Handshake (section 10.1). |
| `peer_list` | host | Peers, their endpoints, the topology. |
| `scene_load` | host | Load a scene (section 10.4). |
| `snapshot_begin` / `snapshot_end` | host | Bracket a join snapshot. |
| `spawn` / `spawned` | authority / receiver | Section 8.2; `spawned` acknowledges. |
| `destroy` | authority | Remove the object and its subtree. |
| `component_added` / `component_removed` | authority | Whole-component changes on a networked object. |
| `reparent` | authority | New parent net id (or top level of a layer). |
| `ownership_request` / `ownership_changed` | any / host | Section 10.3. |
| `rpc` | any | Section 12.4. |
| `time_ping` / `time_pong` | any | Clock sync (section 11.1); sent unreliable in practice, listed for completeness. |
| `bye` | any | Graceful disconnect. |

Destroyed scene-file objects are remembered by the host (a set of origin-0
net ids) so a joiner removes them after loading the scene.

### 9.4 Wire format

- Every datagram starts with a 1-byte protocol version and a 1-byte message
  kind; integers are LEB128 varints; net ids are `varint origin, varint
  serial`; field keys are their 32-bit bison hashes; field values are bison's
  binary field serialization.
- State packet: `seq u16, ack u16, ack_bits u32, host_time varint (ms)`, then
  per object: `net_id, field_count`, then per field: `key u32, change_seq
  varint, value`.
- A field value too large for one datagram travels in a state packet of its own
  on the reliable channel. The next value of that field waits for the
  acknowledgement, so a large value that changes often is sent about once per
  round trip. An unacknowledged one is repeated after `kLargeResendTicks`.
- The full byte layout is specified in `docs/networking.md`'s "Wire format"
  section (PLAN step 3) and versioned by `kNetProtocolVersion`.
- No quantization in v1: floats travel as 32-bit values.

### 9.5 Applying remote values

On a non-authority app, the manager writes received values:

- `Interpolated` fields go to the interpolator (section 11), which writes the
  displayed value each frame.
- Other fields are written immediately at receive time, through the same
  setters other managers use where one exists (`pose_component::set_*`,
  so culling-index dirty tracking keeps working), otherwise as plain field
  writes.
- Before overwriting, the manager compares the local value with the value
  it last applied; a difference means local code wrote a replicated field it
  is not authority for. Development builds log one warning per (class,
  field) and the write is discarded (section 10.2).

### 9.6 Routing by topology

The replicator produces per-peer outgoing data; the session layer decides
links:

- Client-server: non-host peers send only to the host; the host forwards
  Owner-authority state, spawns and destroys of other peers (re-sent as its
  own pending data, with the original net id).
- P2P: an owner sends its own objects' state, spawns and destroys directly
  to every peer it has a direct link to, and through the host to the rest.
  Server-authority data always comes from the host.

## 10. Network session

### 10.1 Lifecycle

1. **Host:** `network_manager.host(port, mode)` starts listening. The local
   app becomes peer 1.
2. **Join:** a peer calls `connect(address, port)` and sends `hello`
   (protocol version, project id, content hash, display name). The content
   hash is the hash of the mounted package catalog (spec 36) or, unpackaged,
   of the active scene file; a mismatch is rejected with a reason.
3. **Welcome:** the host assigns a `peer_id`, sends `welcome`, `peer_list`
   and `scene_load` for the active scene. In P2P, existing peers open direct
   links to the newcomer.
4. **Snapshot:** once the joiner reports the scene loaded, the host sends
   `snapshot_begin`, a `destroy` for each removed scene-file object, a
   `spawn` for every runtime networked object (in parent-before-child
   order), `component_added`/`component_removed` for scene-file objects
   whose components differ from the file's, every replicated field's
   current value (reliable, in the
   snapshot), then `snapshot_end`. The joiner then receives the normal
   state stream. The snapshot is built from the host's live scene: there is
   no separate accumulated state.
5. **Events:** every app publishes `peer_joined`/`peer_left` on
   `event_manager` (params: `peer`, `name`), delivered at the end of
   `receive()` once the session state is settled.
6. **Leave:** on `bye` or a timeout (`net.timeout_ms`, default 5000), the
   host applies each of the peer's Owner objects' `on_owner_leave` and
   tells the others. If the host leaves, every peer's network session ends
   (`session_ended` event, reason `host_left`); objects stay as they are,
   now local.

### 10.2 Authority rules

- Only the authority's values are sent. On every other app, local writes to
  replicated fields are overwritten by the next received value and warned
  about in development builds (section 9.5).
- Server authority: authority is the host. Owner authority: authority is
  `owner`.
- **Physics:** `physics_manager` asks `network_manager::is_remote(object)`;
  a remote object's non-Static body becomes kinematic and is driven by the
  displayed pose, with the replicated velocity, so local contacts with it
  stay plausible. The authority simulates it normally. Collisions and
  triggers still fire locally on every app; gameplay decisions belong in
  `ServerBehaviour`/`OwnerBehaviour` scripts (section 12.1).
- Known limitation (no prediction in v1): an Owner-authority player pushing
  a Server-authority crate sees the crate react only after a round trip.

### 10.3 Spawning, destroying and ownership

| Action | Host | Other peers |
|---|---|---|
| Spawn Server-authority object | allowed | error (`PermissionError` in scripts); ask the host with an RPC |
| Spawn Owner-authority object | allowed; `owner=` may name any peer (e.g. spawn each joining player's avatar) | allowed; owner is always itself |
| Destroy | any object | only objects it is authority for |
| Spawn non-networked object | local only | local only |

Ownership transfer: `NetworkComponent.request_ownership()` sends
`ownership_request` to the host; a `ServerBehaviour` on the object may
answer through `on_ownership_request(peer) -> bool` (default: grant if the
object has Owner authority). The host broadcasts `ownership_changed`; apps
then recreate the object's `OwnerBehaviour` instances (section 12.1). The
host can also call `set_owner(peer)` directly.

### 10.4 Scenes

Only the host changes the replicated scene. `genie.scene.load()` on the host
broadcasts `scene_load`; every peer loads it asynchronously (spec 35) and
receives a join snapshot when done (section 10.1 step 4), so a scene change
reuses the join path. On a non-host peer, loading a scene while connected
raises an error; additive or non-active scenes are local only.

### 10.5 Play mode and offline play

The network session exists only while the simulation runs (play mode or
game mode). Stopping play mode disconnects. With no network session, the
app behaves as host and owner of everything: all script classes run and all
spawns succeed, so the same game works offline and in the editor unchanged.

## 11. Smooth display (interpolation)

### 11.1 Clock

Peers estimate the host clock from `time_ping`/`time_pong` exchanges (once
per second, plus five at join): offset = `host_time - (send + rtt / 2)`,
filtered by keeping the sample with the lowest RTT of the last 16. State
packets carry the host time at which their values were sampled.

### 11.2 Snapshot interpolation

For each remote object with `interpolate` on, for each `Interpolated` field,
the interpolator keeps a short buffer of `(host_time, value)` samples.
Every frame it displays the value at `render_time = host_now -
net.interp_delay_ms` (default 100):

- Between two samples: linear interpolation (rotation: shortest arc).
- Past the newest sample: hold. Only changed values are sent, so silence
  usually means the object stopped; extrapolating overshoots a stop or turn
  and then jumps back. `net.max_extrapolation_ms` (default 0) opts into
  linear extrapolation from the last two samples, for games whose objects
  move steadily over lossy links.
- A jump larger than `net.snap_distance` (default 256 world units) or a
  rotation jump over 90° between consecutive samples snaps instead of
  interpolating (teleports, respawns).

The buffer lives in `network_manager`, keyed by (net id, field), not in
`pose_component` (components hold data only). The manager writes the
displayed value through `pose_component::set_position()`/`set_rotation()`/
`set_scale()` like `physics_manager` does, so scripts, the renderer and the
culling index see one current pose. Objects the local app is authority for
are never interpolated.

Generalizing beyond pose is just marking another float or float vector
field `Interpolated`.

## 12. Scripting

### 12.1 Behaviour classes

| Base class | Instances exist on |
|---|---|
| `genie.Behaviour` (existing) | every app |
| `genie.ServerBehaviour` | the host only |
| `genie.OwnerBehaviour` | the object's owner only |

Rules:

- `script_manager` decides per slot when reconciling instances. When the
  role changes (ownership transfer, host disconnected), instances are
  destroyed (`on_disable`/`on_destroy`) and created (`on_create`/`on_start`)
  as on enable/disable. Instance state is not carried over: state that must
  survive goes in NetVars.
- Non-networked object: `ServerBehaviour` runs on the host,
  `OwnerBehaviour` runs on every app (each app owns its local objects).
- Offline (section 10.5): all three run.
- Checks for edge cases: `self.is_host`, `self.is_owner`,
  `self.is_authority` (the object's authority).

### 12.2 `genie.multiplayer`

`genie.net` is already the gated HTTP API (spec 23 section 9.4), so the
multiplayer API is a separate module attribute:

| Python | Meaning |
|---|---|
| `active` | a network session exists |
| `is_host`, `local_peer` | role and own `peer_id` (offline: `True`, `1`) |
| `peers()` | list of `{id, name, rtt_ms}` |
| `host(port, mode="client_server")`, `connect(address, port)`, `disconnect()` | session control (also bison methods on `network_manager`) |
| `sender` | inside an RPC: the calling peer; otherwise the local peer |
| `broadcast(target, name, *args)` | RPC on every app (section 12.4) |

`genie.scene.instantiate`/`spawn`/`clone` gain an optional `owner=` (host
only). Scripts subscribe to `peer_joined`/`peer_left`/`session_ended` like
any channel.

### 12.3 Network variables

Declared like params, with a marker default:

```python
class Player(genie.OwnerBehaviour):
    speed: float = 120.0                     # param (persisted, not replicated)
    has_key: bool = genie.NetVar(False)      # network variable

class Door(genie.ServerBehaviour):
    is_open: bool = genie.NetVar(False)

    def on_tick(self):
        player = genie.scene.find("Player")
        if player and player.net.has_key and not self.is_open:
            self.net.is_open = True
```

- Storage: one `"net"` map field on `ScriptComponent` (object level), so it
  replicates through the normal pipeline (`ScriptComponent`'s only
  `Replicated` field, compared per entry). Names are shared by the
  object's slots; two slots declaring the same name is an instance-creation
  error.
- Kinds: the param kinds (`bool`, `int`, `float`, `str`, `vec2`, `vec3`) plus
  object references (encoded as net ids, section 6).
- Access: `self.net.<name>` in the declaring script; `obj.net.<name>` from
  any script holding a `Ref` to the object. Reads work everywhere.
- **Per-variable authority**, from the declaring class: `ServerBehaviour` →
  host; `OwnerBehaviour` → owner; `Behaviour` → the object's
  `NetworkComponent.authority`. Writing elsewhere raises `PermissionError`.
  This lets an Owner-authority player carry a host-authority `health`.
- Initial values come from the declarations, applied when the variable is
  first absent from the map (so a joiner receives the current values, not
  the defaults).
- Change callback: `on_net_changed(name, old, new)` on every local instance
  of the object's scripts, after a remote value is applied.
- `script_manager.get_script_state()` includes the `net` map, so RMI, the C
  ABI and MCP can read it.

### 12.4 Remote calls

Remote calls extend `genie.send` (spec 23 section 9.5) instead of adding a
second messaging API:

```python
class Door(genie.ServerBehaviour):
    @genie.rpc
    def try_open(self, key_id: int):
        if self.validate(genie.multiplayer.sender, key_id):
            self.net.is_open = True

class Player(genie.OwnerBehaviour):
    def on_enter(self, other):
        if other.has_tag("door"):
            genie.send(other, "try_open", key_id=self.key_id)   # forwarded to the host
```

- `genie.send(target, name, ...)` delivers to local instances as today. If
  `target` is networked and a class on it that defines `name` as an
  `@genie.rpc` method has no local instance, the call is forwarded:
  `ServerBehaviour` → host, `OwnerBehaviour` → owner. Methods without
  `@genie.rpc` are never callable remotely (deny by default).
- `genie.multiplayer.broadcast(target, name, ...)` calls `@genie.rpc`
  methods on every app's instances (e.g. play a hit effect). Allowed from
  the host or the target's authority.
- Arguments: the NetVar kinds, keyword or positional; anything else raises
  before sending. Calls are reliable and ordered per link, queued like
  `genie.send`, and run at the receiver's next script dispatch point.
- `genie.multiplayer.sender` identifies the caller; host-side RPCs are
  expected to validate it (section 14).

## 13. Integration

### 13.1 Tick order

```
input_manager.tick()
network_manager.receive()   # drain driver; handshake, spawns, destroys, RPCs queued;
                            # apply non-interpolated fields; write interpolated values
script_manager.tick()
coroutine_manager.tick()
animation / particle / video
physics_manager.tick()      # remote bodies kinematic
nav / audio
script_manager.late_tick()
event_manager.dispatch(script channels)
network_manager.send()      # at net.tick_rate: compare, build and send packets
```

Receiving before scripts means scripts see this frame's remote state and
received RPCs; sending last means everything this frame changed (scripts,
physics, animation) goes out in the same frame. Both run only while the
simulation runs and a session is active, so `send()` itself delivers the
`session_ended` event of a session that timed out.

### 13.2 Configuration (`genie::config`, `net.*`)

| Key | Default |
|---|---|
| `net.tick_rate` | `30` |
| `net.interp_delay_ms` | `100` |
| `net.max_extrapolation_ms` | `0` |
| `net.snap_distance` | `256` |
| `net.timeout_ms` | `5000` |
| `net.max_packets_per_tick` | `4` |
| `net.max_peers` | `16` |
| `net.port` | `27015` |

### 13.3 Bison API, app and tools

- `network_manager` bison methods (RMI, scripts): `host`,
  `connect`, `disconnect`, `state`, `local_peer`, `peers`, `stats` (per
  peer: RTT, loss, bytes/s in and out, pending fields), `set_owner`.
- `genie` app options: `--net_host[=port]`, `--net_connect=address[:port]`,
  `--net_mode=client_server|p2p`, `--net_name=<display name>`; game mode
  only. Two app instances on one machine are the manual test setup.
- Performance panel (spec 38): a `Network` system row for `receive`/`send`
  CPU time, added once both exist.

### 13.4 Code layout

```
src/net/
  net_driver.hpp            interface, endpoints, events
  loopback_driver.*         in-process hub with impairment simulation
  udp_driver.*              ENet (GENIE_ENABLE_NET)
  net_attributes.hpp        Replicated, Interpolated
  net_protocol.*            message encoding, versions
  replicator.*              net-id table, compare, per-peer acks, apply
  interpolator.*            clock sync, sample buffers
  net_session.*             peers, handshake, join snapshots, routing
  network_manager.*         the manager; bison methods
  tests/
src/scene/network_component.*
extern/enet                 (submodule)
docs/networking.md          user guide + wire format
```

## 14. Security and trust (v1)

- v1 assumes a LAN or trusted peers: no encryption or authentication. The
  handshake checks the protocol version and content hash only.
- Owner authority trusts the owner by design; anything that matters
  competitively (health, score, pickups) should be host-authority NetVars
  changed by validating `@genie.rpc` methods.
- The host validates structure on every received message: net ids must
  exist, the sender must be authority for every field it sends and for every
  object it destroys, spawn content must name registered classes, message
  sizes are bounded. Invalid messages are dropped and counted; repeated
  violations disconnect the peer.
- Scripts never get socket access; the sandbox (spec 23 section 5) is
  unchanged. RPC arguments are restricted to plain kinds.
- Later: DTLS via the mbedTLS already in bison, a join token, and relay
  servers for NAT traversal.

## 15. Testing strategy

- **Unit:** protocol encode/decode round trips; ack bitfield handling;
  change detection over every write path (field write, `as<T>()&`, setter,
  script bridge); interpolation math with an injected clock.
- **Two-session integration over `loopback_driver`:** two `network_manager`s
  in one process, stepped with `debug_step(dt)`: state convergence, spawn/
  destroy, late join, ownership transfer, owner leave, scene change, RPC
  forwarding, NetVar authority errors; repeated under 20 % loss, jitter,
  duplication and reordering with fixed seeds.
- **Three-peer P2P:** mesh routing and host relay fallback (a blocked link
  in the loopback hub).
- **UDP:** a localhost two-app smoke test (skipped when `GENIE_ENABLE_NET`
  is off).
- **Visual:** two `genie` processes on localhost with `--screenshot`,
  comparing a remote avatar's position.

## 16. Risks and open questions

- **Compare cost** on scenes with thousands of networked objects; mitigated
  later by revision counters (section 9.1) and relevance filtering (not
  sending far-away objects), which is not in v1. Measured (below): `send()`
  stays under 1 ms per tick to about 100 moving objects, but reaches
  ~7 ms at 2000 (about a fifth of a core at 30 ticks/s).
- **Bandwidth cap:** a peer gets at most `net.max_packets_per_tick` x
  1200 bytes per tick (about 140 KB/s at the defaults). From roughly 300
  objects moving every tick, updates are rationed (latest value wins,
  oldest pending first), so each object is updated less often and
  convergence after the last move grows (891 ms at 2000 objects with
  10 % loss). Raise `net.max_packets_per_tick` on a LAN, or move fewer
  objects every tick.

### 16.1 Measurements

`src/net/tests/net_bench.cpp` (`GENIE_NET_BENCH_OBJECTS=100,500,2000
build/src/net/tests/genie_net_bench`): one host and one joiner on the
loopback hub, every object moving every net tick for 90 ticks; then 90
more ticks with 10 % loss and 30 ms latency, and the simulated time from
the last move until the joiner holds every final position. Release build,
4-core Linux container, default `net.*` settings:

| Objects | `send()` median ms | `send()` p95 ms | Host -> joiner bytes/s | Converge @10 % loss ms |
|---:|---:|---:|---:|---:|
| 100 | 0.344 | 0.384 | 82 869 | 33 |
| 500 | 2.043 | 3.641 | 139 020 | 231 |
| 2000 | 7.239 | 10.263 | 137 838 | 891 |

ctest runs the same binary with 20 objects as a smoke run (no timing
assertions).
- **Spawn-heavy gameplay** (bullets): each spawn is a reliable message. Fast
  projectiles should be local, non-networked objects created by a
  `broadcast` RPC, with hits decided by the host.
- **Physics divergence** between kinematic replicas and authority bodies is
  visible on contact-heavy scenes until prediction exists.
- **ENet** maintenance status: it is small and stable; the driver boundary
  limits the cost of replacing it.
- **Manager-held playback state** (`AnimationComponent`, audio sources,
  particle emitters) is not field state, so snapshot compare cannot see it.
  v1 replicates it through `broadcast` RPCs; a later step may add
  read-only replicated "current clip/time" fields written by those managers.
- **PocketPy decorator support** for `@genie.rpc` must be verified (plain
  function attributes); fallback: a class-level `rpc = ("try_open",)` tuple.

## 17. Implementation notes (deviations)

- **Spawns always carry the serialized subtree**, prefab instances included
  (8.2). A receiver then needs no prefab lookup, and an instance whose
  fields were changed before its first send arrives as it is.
- **Content hash** (10.1): an FNV-1a hash of the relative path and bytes of
  every `.scene` file in the project (read through the vfs, so packaged
  games hash their mounted scenes). Hashing every scene, not only the active
  one, lets a host change scenes without a second check. 0 means "no
  scenes", which matches only another 0.
- **Code split** (13.4): `network_manager.cpp` holds objects, spawns,
  ownership and display; `net_session.cpp` holds peers, the handshake, join
  snapshots, routing, links, pings and timeouts. Both implement the one
  `network_manager` class.
- **Authority cache**: each tracked object caches its `owner_authority` and
  `owner`, refreshed on scan, track and ownership changes, because the
  object (and its `NetworkComponent`) may already be gone when a destroy is
  routed.
- **Scene switch guard**: `scene_manager::set_switch_guard()` refuses a
  scene load or switch on a non-host peer (10.4); the loader reports the
  refusal as a failed load.
- **Host-created objects for other owners** (`owner=`, 12.2): the host
  spawns them on every peer, the owner included, although the owner is
  their authority. A receiver marks the sender as already having a spawned
  object, so the authority never spawns it back. `set_owner()` on an object
  created this frame (not tracked yet) writes the owner to its
  `NetworkComponent`, so the first spawn carries it.
- **Script roles** come from `script_services::network`, a getter for the
  session's `network_manager` (read at each use). Slots whose class does not
  run on this app have no instance and no status row.
- **Event params** of `peer_joined`/`peer_left`/`session_ended` use
  readable keys, so scripts read `event['params']['peer']`.
- **NetVars** (12.3): the script runtime keeps, per object, each NetVar's
  kind and declaring role (rebuilt at every reconcile, also for classes
  with no instance here) and answers the manager's
  `set_netvar_role()` query; the replicator then uses the host or the owner
  as that entry's authority. A received NetVar creates the `"net"` map when
  the object's scripts have not run yet. Object NetVars hold
  `[origin, serial]` (offline: `[0, local id]`). The `self.net` proxy is a
  native type (PocketPy has no `__setattr__`).
- **`on_net_changed`** compares the map with what scripts last saw at the
  start of each script tick, so it also catches RMI writes; a script's own
  writes never trigger it.
- **Remote calls** (12.4): `network_manager::send_rpc()` routes through the
  host unless a direct P2P link exists; the host checks the sender, relays,
  and lets only the host or the target's authority broadcast. Object
  arguments travel as `{"__net_ref__": [origin, serial]}` and arrive as
  objects (None when gone). The runtime installs its hooks on the session's
  network manager at each tick, so a replaced manager is picked up.
- **UDP driver** (5): single-threaded; `poll()` services the ENet host,
  so retransmissions and keep-alives run at the frame rate (enough for a
  game loop; an I/O thread can be added behind the same interface). A
  joiner that advertises a listen port but no address is reached at the
  address its link to the host came from.
- **Session events** are queued while messages are handled and dispatched
  at the end of `receive()` (or of `disconnect()`): nothing else drains
  those channels in the frame loop, and a script handler that spawns
  (`peer_joined` -> avatar) must not re-enter the manager mid-message.
- **Join snapshot and file objects:** hosting records each scene-file
  object's component classes; the snapshot sends the difference, so a late
  joiner also sees a collider removed or a component added before it
  joined. A scene-file object reparented before the join is not corrected
  (v1).
- **App options** (13.3): any `--net_*` flag implies `--mode=game` rather
  than requiring it (an explicit `--mode=editor` is an error). gflags has
  no optional values, so `main()` rewrites a bare `--net_host` into
  `--net_host=0` (0 = `net.port`). `--net_mode` is host-only; `--net_name`
  needs a session. The client half (`app_client`) hosts or connects after
  its scene (or background load) is ready; `host`/`connect` gained a
  `name` parameter. `genie::client::find_manager()` gained
  `"network_manager"`.
- **Demo:** `scenes/multiplayer.scene` with
  `scripts/demos/multiplayer.py` and `prefabs/avatar.prefab`. The pack has
  no key sprite: a gem is the key. Avatars need no NetVar: the
  `AnimatedSpriteComponent` animation already replicates from the owner; the
  door uses an `is_open` NetVar so every app shows its state, and only the
  host writes its animation and removes its collider. The demo is not in
  the hub menu (that needs the hub scene regenerated); open it with
  `--scene`.
