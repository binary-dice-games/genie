# Networking

Multiplayer replication for genie scenes. Design:
[spec/39_networking/DESIGN.md](../spec/39_networking/DESIGN.md).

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
