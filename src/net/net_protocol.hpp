// MIT License © 2026 Binary Dice Games
/**
 * @file net_protocol.hpp
 * @brief Message encoding for genie networking
 *        (spec/39_networking/DESIGN.md sections 9.3-9.4; byte layout in
 *        docs/networking.md, "Wire format").
 *
 * Every datagram starts with `kNetProtocolVersion` and a `msg_kind` byte.
 * Integers are LEB128 varints, net ids `varint origin, varint serial`, keys
 * their 32-bit bison hashes (big-endian), field values bison's binary field
 * serialization. Decoding never reads out of bounds: a truncated, oversized
 * or malformed message makes `decode()` return false.
 */
#pragma once

#include "src/scene/network_component.hpp"

#include "src/bison/bison_object.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief Wire protocol version; bumped on any incompatible change.
inline constexpr uint8_t kNetProtocolVersion = 2;
/// @brief Largest accepted message (reliable channel), bytes.
inline constexpr size_t kNetMaxMessageBytes = 4u * 1024u * 1024u;

/// @brief Message kinds (DESIGN 9.3), one byte after the version.
enum class msg_kind : uint8_t {
  hello = 1,
  welcome,
  reject,
  peer_list,
  scene_load,
  scene_loaded,
  snapshot_begin,
  snapshot_end,
  spawn,
  spawned,
  destroy,
  component_added,
  component_removed,
  reparent,
  ownership_request,
  ownership_changed,
  rpc,
  time_ping,
  time_pong,
  bye,
  state,        ///< unreliable state packet (DESIGN 9.2)
  field_values, ///< reliable field values (join snapshot)
  link_hello,   ///< P2P: identifies a direct link's peer
  link_status,  ///< P2P: a peer's direct links, reported to the host
  input,        ///< unreliable input commands of a predicted object (spec 46)
  kind_count,
};

/// @brief Session topology (DESIGN 3).
enum class net_mode : uint8_t { client_server = 0, p2p = 1 };

// ── Byte writer / bounded reader ───────────────────────────────────────────

/// @brief Appends wire primitives to a byte vector.
class net_writer {
 public:
  void u8(uint8_t v) { buf_.push_back(static_cast<std::byte>(v)); }
  void u16(uint16_t v);
  void u32(uint32_t v);
  void varint(uint64_t v);
  void key(bison::key_t k) { u32(k.id); }
  void id(const net_id& id) {
    varint(id.origin);
    varint(id.serial);
  }
  void str(const std::string& s);
  void bytes(std::span<const std::byte> b); ///< varint length + bytes
  void raw(std::span<const std::byte> b) { buf_.insert(buf_.end(), b.begin(), b.end()); }
  /// @brief bison binary field serialization of @p f.
  void field(const bison::field& f);
  /// @brief A whole dynamic (instance), length-prefixed.
  void object(const bison::dynamic& d);

  size_t size() const { return buf_.size(); }
  std::vector<std::byte>& buffer() { return buf_; }
  std::vector<std::byte> release() { return std::move(buf_); }

 private:
  std::vector<std::byte> buf_;
};

/// @brief Reads wire primitives; every read is bounds-checked and a failed
///        read sets `ok()` false and returns a zero value.
class net_reader {
 public:
  explicit net_reader(std::span<const std::byte> data) : data_(data) {}
  uint8_t u8();
  uint16_t u16();
  uint32_t u32();
  uint64_t varint();
  bison::key_t key() { return bison::key_t{u32()}; }
  net_id id();
  std::string str();
  std::vector<std::byte> bytes();
  /// @brief A bison field value; nested dynamics at most @p depth deep.
  bool field(bison::field& out, int depth = 16);
  /// @brief A length-prefixed dynamic, instantiated as its registered class.
  bison::dynamic_ptr object();
  /// @brief A count that cannot exceed the remaining bytes divided by
  ///        @p min_item_bytes (guards allocations).
  size_t count(size_t min_item_bytes = 1);

  bool ok() const { return ok_; }
  bool at_end() const { return pos_ == data_.size(); }
  size_t remaining() const { return data_.size() - pos_; }
  void fail() { ok_ = false; }

 private:
  bool need(size_t n);
  bool read_dynamic_fields(bison::dynamic& out, int depth);

  std::span<const std::byte> data_;
  size_t pos_ = 0;
  bool ok_ = true;
};

// ── Messages ───────────────────────────────────────────────────────────────

/// @brief One replicated field value on the wire.
struct net_field_value {
  bison::key_t component{0U}; ///< 0 = the object itself; `kNetVarComponent` = a NetVar
  bison::key_t key{0U};
  uint32_t change_seq = 0;
  bison::field value;
};

/// @brief Component key marking a ScriptComponent `net` map entry.
inline constexpr bison::hash_t kNetVarComponent = 0x80000001u;

/// @brief One object's field values.
struct net_object_values {
  net_id id;
  uint8_t epoch = 0; ///< ownership epoch; values from another epoch are dropped
  std::vector<net_field_value> fields;
};

struct msg_hello {
  std::string project_id;
  uint64_t content_hash = 0;
  std::string name;
  std::string listen_address; ///< P2P: where this peer accepts links
  uint16_t listen_port = 0;
  uint32_t sim_rate = 0;      ///< `net.sim_rate` x 1000; must match the host's
};
struct msg_welcome {
  uint8_t peer_id = 0;
  net_mode mode = net_mode::client_server;
  uint64_t host_time = 0;
};
struct msg_reject {
  std::string reason;
};
struct net_peer_entry {
  uint8_t peer_id = 0;
  std::string name;
  std::string address;
  uint16_t port = 0;
};
struct msg_peer_list {
  net_mode mode = net_mode::client_server;
  std::vector<net_peer_entry> peers;
};
struct msg_scene_load {
  uint32_t load_id = 0;
  std::string path;
  std::string name;
};
/// @brief scene_loaded, snapshot_begin and snapshot_end share this body.
struct msg_load_ref {
  uint32_t load_id = 0;
};
struct net_parent_ref {
  bool has_parent = false;
  net_id parent;              ///< valid when has_parent
  bison::key_t layer{0U};     ///< top-level layer when !has_parent
  bison::key_t entry{0U};     ///< key in the parent's collection
};
/// @brief Names a predicted spawn (spec 46 section 5): the command that
///        caused it. `tick` 0 = not predicted.
struct net_spawn_key {
  uint8_t owner = 0;
  uint32_t tick = 0;
  uint8_t index = 0;
  bool valid() const { return tick != 0; }
  bool operator==(const net_spawn_key& o) const { return owner == o.owner && tick == o.tick && index == o.index; }
};
struct msg_spawn {
  net_id id;
  uint8_t owner = 0;
  net_parent_ref where;
  std::vector<net_id> subtree_ids; ///< networked objects of the subtree, pre-order
  bison::dynamic_ptr subtree;      ///< the serialized object
  net_spawn_key key;               ///< predicted spawns only
};
/// @brief spawned, destroy and ownership_request share this body.
struct msg_object_ref {
  net_id id;
};
struct msg_component_added {
  net_id id;
  bison::key_t entry{0U};
  bison::dynamic_ptr component;
};
struct msg_component_removed {
  net_id id;
  bison::key_t entry{0U};
};
struct msg_reparent {
  net_id id;
  net_parent_ref where;
};
struct msg_ownership_changed {
  net_id id;
  uint8_t owner = 0;
  uint8_t epoch = 0; ///< the object's new ownership epoch
};
struct msg_rpc {
  net_id target;
  uint8_t dest = 0;   ///< destination peer; 0 = broadcast
  uint8_t sender = 0; ///< calling peer
  std::string name;
  bison::dynamic_ptr args; ///< positional "0".."n-1" plus keyword entries
};
struct msg_time_ping {
  uint64_t client_time = 0;
};
struct msg_time_pong {
  uint64_t client_time = 0;
  uint64_t host_time = 0;
};
struct msg_bye {
  std::string reason;
};
/// @brief The host's simulation state of a predicted object, for its owner.
struct net_predicted_state {
  net_id id;
  uint8_t epoch = 0; ///< ownership epoch
  uint32_t tick = 0; ///< the last command of the owner that was simulated
  std::vector<std::byte> state;
};
struct msg_input_command {
  uint32_t tick = 0;
  uint64_t view_time = 0; ///< host time on the sender's screen, ms
  std::vector<std::byte> data;
};
/// @brief Unacknowledged commands for one predicted object.
struct msg_input {
  net_id id;
  std::vector<msg_input_command> commands;
};
struct msg_state {
  uint16_t seq = 0;
  uint16_t ack = 0;
  uint32_t ack_bits = 0;
  uint64_t host_time = 0;
  std::vector<net_object_values> objects;
  std::vector<net_predicted_state> predicted; ///< host -> owner only
  /// Not encoded: larger than a datagram, to be sent on the reliable channel.
  bool reliable = false;
};
struct msg_field_values {
  std::vector<net_object_values> objects;
};
struct msg_link_hello {
  uint8_t peer_id = 0;
};
struct msg_link_status {
  std::vector<uint8_t> direct;
};

/// @brief Version and kind of @p data, or nullopt if too short / unknown.
std::optional<msg_kind> peek_kind(std::span<const std::byte> data);

/// @name Encoding: each returns a complete datagram (version, kind, body).
/// @{
std::vector<std::byte> encode(const msg_hello& m);
std::vector<std::byte> encode(const msg_welcome& m);
std::vector<std::byte> encode(const msg_reject& m);
std::vector<std::byte> encode(const msg_peer_list& m);
std::vector<std::byte> encode(const msg_scene_load& m);
std::vector<std::byte> encode(msg_kind kind, const msg_load_ref& m);
std::vector<std::byte> encode(const msg_spawn& m);
std::vector<std::byte> encode(msg_kind kind, const msg_object_ref& m);
std::vector<std::byte> encode(const msg_component_added& m);
std::vector<std::byte> encode(const msg_component_removed& m);
std::vector<std::byte> encode(const msg_reparent& m);
std::vector<std::byte> encode(const msg_ownership_changed& m);
std::vector<std::byte> encode(const msg_rpc& m);
std::vector<std::byte> encode(const msg_time_ping& m);
std::vector<std::byte> encode(const msg_time_pong& m);
std::vector<std::byte> encode(const msg_bye& m);
std::vector<std::byte> encode(const msg_state& m);
std::vector<std::byte> encode(const msg_field_values& m);
std::vector<std::byte> encode(const msg_link_hello& m);
std::vector<std::byte> encode(const msg_link_status& m);
std::vector<std::byte> encode(const msg_input& m);
/// @}

/// @name Decoding: false on a wrong kind/version or malformed body.
/// @{
bool decode(std::span<const std::byte> data, msg_hello& m);
bool decode(std::span<const std::byte> data, msg_welcome& m);
bool decode(std::span<const std::byte> data, msg_reject& m);
bool decode(std::span<const std::byte> data, msg_peer_list& m);
bool decode(std::span<const std::byte> data, msg_scene_load& m);
bool decode(std::span<const std::byte> data, msg_kind kind, msg_load_ref& m);
bool decode(std::span<const std::byte> data, msg_spawn& m);
bool decode(std::span<const std::byte> data, msg_kind kind, msg_object_ref& m);
bool decode(std::span<const std::byte> data, msg_component_added& m);
bool decode(std::span<const std::byte> data, msg_component_removed& m);
bool decode(std::span<const std::byte> data, msg_reparent& m);
bool decode(std::span<const std::byte> data, msg_ownership_changed& m);
bool decode(std::span<const std::byte> data, msg_rpc& m);
bool decode(std::span<const std::byte> data, msg_time_ping& m);
bool decode(std::span<const std::byte> data, msg_time_pong& m);
bool decode(std::span<const std::byte> data, msg_bye& m);
bool decode(std::span<const std::byte> data, msg_state& m);
bool decode(std::span<const std::byte> data, msg_field_values& m);
bool decode(std::span<const std::byte> data, msg_link_hello& m);
bool decode(std::span<const std::byte> data, msg_link_status& m);
bool decode(std::span<const std::byte> data, msg_input& m);
/// @}

/// @brief Encoded size of one object's values in a state packet.
size_t encoded_size(const net_object_values& v);
/// @brief Upper bound of one predicted state's size in a state packet.
inline size_t encoded_size(const net_predicted_state& s) {
  return s.state.size() + 20;
}

// ── Sequence numbers and acks (DESIGN 9.2) ─────────────────────────────────

/// @brief True when 16-bit sequence @p a is newer than @p b (wrap-around).
inline bool seq_newer(uint16_t a, uint16_t b) {
  return a != b && static_cast<uint16_t>(a - b) < 0x8000u;
}

/**
 * @brief Received-sequence window: the latest sequence plus a bitfield of
 *        the 32 before it (bit i = latest - 1 - i received).
 */
class ack_window {
 public:
  /// @brief Record @p seq as received.
  void receive(uint16_t seq);
  /// @brief Whether @p seq is known received (within the window).
  bool contains(uint16_t seq) const;
  uint16_t latest() const { return latest_; }
  uint32_t bits() const { return bits_; }
  bool any() const { return any_; }

  /// @brief The sequences an (ack, ack_bits) pair acknowledges.
  static std::vector<uint16_t> acknowledged(uint16_t ack, uint32_t ack_bits);

 private:
  uint16_t latest_ = 0;
  uint32_t bits_ = 0;
  bool any_ = false;
};

} // namespace bdg::genie
