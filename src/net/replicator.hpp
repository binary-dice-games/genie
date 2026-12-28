// MIT License © 2026 Binary Dice Games
/**
 * @file replicator.hpp
 * @brief genie::replicator -- net-id table, change detection, per-peer
 *        acknowledgement and apply (spec/39_networking/DESIGN.md sections
 *        6, 9.1, 9.2 and 9.5).
 *
 * The replicator knows objects and fields, not links or sessions: the
 * `network_manager` asks it to scan the replicated scene, compare the
 * values this app is authority for, build state packets for one peer, and
 * apply received values. Who is authority and who provides an object to
 * which peer are decided by the manager through `replicator_policy`.
 *
 * Change detection is snapshot compare (DESIGN 9.1): each tracked field
 * keeps the bison binary encoding of the last value seen, and a change
 * sequence (the authority's net tick of that value). Comparing encodings
 * catches every write path (scripts, physics, RMI, the editor, direct
 * `as<T>()&` writes) without write hooks.
 */
#pragma once

#include "src/net/net_protocol.hpp"
#include "src/scene/network_component.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace bdg::genie {

class layer;
class object;
class scene;

/// @brief Packs a field identity into one map key.
inline uint64_t field_slot(bison::key_t component, bison::key_t key) {
  return (static_cast<uint64_t>(component.id) << 32) | key.id;
}

/// @brief One tracked field of a tracked object.
struct tracked_field {
  replicated_field_ref ref; ///< ref.component: component entry key, 0 = object, kNetVarComponent = NetVar
  std::vector<std::byte> last; ///< encoding of the latest known value
  uint32_t change_seq = 0;     ///< authority-space sequence of `last`
  uint8_t role = 0;            ///< NetVar: 0 the object's authority, 1 the host, 2 the owner (refreshed by the manager)
  bool warned = false;         ///< local non-authority write already reported
};

/// @brief One networked object known to this app.
struct tracked_object {
  net_id id;
  uint32_t local_id = 0;
  object* obj = nullptr;          ///< valid after the latest scan only
  network_component* net = nullptr;
  std::vector<tracked_field> fields;
  uint64_t signature = 0;         ///< component/NetVar layout the field list was built for
  uint8_t epoch = 0;              ///< ownership epoch (DESIGN 10.3)
  bool owner_authority = false;   ///< `net`'s authority as of the latest scan (valid once `net` is gone)
  int32_t owner = 0;              ///< `net`'s owner as of the latest scan
  bool predicted = false;         ///< `net`'s authority is Predicted (spec/46)
  net_id spawn_root;              ///< runtime: the spawn message that created it; scene file: invalid
  bool runtime = false;
  bool seen = false;              ///< found by the latest scan
  // Structure last reported (authority side, PLAN step 6).
  const void* last_parent = nullptr;
  const void* last_layer = nullptr;
  std::vector<uint32_t> component_keys;
};

/// @brief Replication state toward one remote peer.
/// @brief Net ticks before an unacknowledged large value is sent again.
inline constexpr uint32_t kLargeResendTicks = 30;

struct peer_replication {
  enum class status : uint8_t { unknown, spawn_sent, ready };
  struct object_entry {
    status st = status::unknown;
    std::unordered_map<uint64_t, uint32_t> acked; ///< field slot -> acknowledged change seq
    std::unordered_map<uint64_t, uint32_t> at_spawn; ///< seqs the spawn message carried
    uint32_t pending_since = 0; ///< net tick the object became pending (oldest first)
    std::unordered_map<uint64_t, uint32_t> large_sent; ///< slot -> tick an unacknowledged large value was sent
  };
  struct sent_field {
    net_id id;
    uint64_t slot = 0;
    uint32_t change_seq = 0;
  };

  uint8_t peer = 0;
  bool ready = false;          ///< the peer has the scene (snapshot done)
  uint16_t next_seq = 1;       ///< 0 is never used: ack 0 means "nothing received"
  ack_window received;         ///< its state packets we received
  std::map<uint16_t, std::vector<sent_field>> in_flight;
  std::unordered_map<net_id, object_entry, net_id_hash> objects;
  uint64_t bytes_out = 0;
  uint64_t bytes_in = 0;
};

/// @brief Decisions the replicator delegates to the manager.
struct replicator_policy {
  uint8_t local_peer = 1;
  /// Peer allowed to change field @p f of @p o.
  std::function<uint8_t(const tracked_object& o, const tracked_field& f)> field_authority;
  /// Whether this app sends field @p f of @p o to @p peer (its authority
  /// with a direct link, or the host relaying).
  std::function<bool(const tracked_object& o, const tracked_field& f, uint8_t peer)> provides;
};

/// @brief Result of `replicator::scan()`.
struct scan_result {
  std::vector<net_id> appeared;   ///< newly tracked runtime objects (spawn roots first)
  std::vector<tracked_object> vanished; ///< tracked objects no longer in the scene
  std::vector<object*> rejected;  ///< new objects this app may not spawn (removed by the manager)
};

/// @brief Counters for `network_manager::stats()`.
struct replicator_counters {
  uint64_t fields_sent = 0;
  uint64_t fields_applied = 0;
  uint64_t fields_dropped = 0;
  uint64_t local_write_warnings = 0;
};

class replicator {
 public:
  replicator() = default;

  /// @brief Forget every object and peer (scene change, session end).
  void clear();
  /// @brief Forget objects only, keeping peers (scene change).
  void clear_objects();

  /// @brief Record the ids of every object in @p sc as the scene file's.
  void record_scene_file(const scene& sc);
  /// @brief Whether @p local_id came from the scene file.
  bool scene_file_object(uint32_t local_id) const { return scene_file_ids_.count(local_id) != 0; }
  const std::unordered_set<uint32_t>& scene_file_ids() const { return scene_file_ids_; }

  /**
   * @brief Find every networked object of @p sc, tracking new ones and
   *        reporting vanished ones.
   * @param may_spawn  Called for each new runtime spawn root; false rejects it.
   */
  scan_result scan(scene& sc, const replicator_policy& policy,
      const std::function<bool(object& obj, network_component& nc)>& may_spawn);

  /// @brief Track an object created from a received spawn (no scan needed).
  tracked_object& track(object& obj, network_component& nc, const net_id& id, bool runtime, const net_id& root);
  /// @brief Stop tracking @p id (its object was removed by the manager).
  void forget(const net_id& id);

  tracked_object* find(const net_id& id);
  tracked_object* find_local(uint32_t local_id);
  std::unordered_map<net_id, tracked_object, net_id_hash>& objects() { return objects_; }

  /// @brief Re-encode every field this app is authority for; stamp changes
  ///        with @p tick. Returns the number of changed fields.
  size_t compare(const replicator_policy& policy, uint32_t tick);

  /// @brief Current values of every field of @p o (join snapshot, spawn).
  net_object_values current_values(const tracked_object& o) const;

  peer_replication& peer(uint8_t id);
  peer_replication* find_peer(uint8_t id);
  void remove_peer(uint8_t id);
  std::map<uint8_t, peer_replication>& peers() { return peers_; }

  /// @brief Mark @p o ready on @p p with every field acknowledged at the
  ///        given values (snapshot sent, or spawn acknowledged).
  void mark_ready(peer_replication& p, const tracked_object& o, const std::unordered_map<uint64_t, uint32_t>* at = nullptr);
  /// @brief Number of pending fields toward @p p.
  size_t pending_fields(const peer_replication& p, const replicator_policy& policy);

  /**
   * @brief Build up to @p max_packets state packets for @p p, at most
   *        @p max_payload bytes each, oldest-pending objects first.
   *
   * A value that does not fit in @p max_payload gets a packet of its own,
   * marked `reliable` and not counted in @p max_packets. The next one of the
   * same field waits for its acknowledgement (or `kLargeResendTicks`).
   * @param ack_only_if_empty  With nothing pending, still build one empty
   *        packet (it carries our acknowledgements).
   */
  std::vector<msg_state> build_packets(peer_replication& p, const replicator_policy& policy, uint32_t tick,
      uint64_t host_time, size_t max_payload, int max_packets, bool ack_only_if_empty = false);

  /// @brief Acknowledge the packets an incoming (ack, ack_bits) names.
  void on_ack(peer_replication& p, uint16_t ack, uint32_t ack_bits);

  /**
   * @brief Apply received values from @p sender.
   * @param accept      false drops the object's values (not authority, ...).
   * @param interpolate Receives `Interpolated` field values instead of a
   *                    direct write; returns true when it took the value.
   * @return false when an object was unknown or carried a newer ownership
   *         epoch than ours (the packet must not be acked: its values are
   *         sent again once we caught up).
   */
  bool apply(const std::vector<net_object_values>& objects, uint64_t host_time,
      const std::function<bool(const tracked_object& o, const net_field_value& f)>& accept,
      const std::function<bool(tracked_object& o, tracked_field& f, const bison::field& value, uint64_t host_time)>&
          interpolate,
      bool snapshot);

  /// @brief Reset @p o's per-field sequences and every peer's acks for it
  ///        (ownership transfer: a new authority sequence space).
  void reset_sequences(tracked_object& o);

  replicator_counters& counters() { return counters_; }
  const replicator_counters& counters() const { return counters_; }

  // ── Field access (shared with the manager and interpolator) ─────────────

  /// @brief The dynamic holding field @p ref of @p obj (object, component
  ///        or NetVar map), or null.
  static bison::dynamic* holder(object& obj, const replicated_field_ref& ref);
  /// @brief Encoding of the current value (monostate when absent).
  static std::vector<std::byte> encode_current(object& obj, const replicated_field_ref& ref);
  /// @brief Write @p value through the pose setters where they exist.
  static void write_value(object& obj, const replicated_field_ref& ref, const bison::field& value);

 private:
  void refresh_fields(tracked_object& o);
  static uint64_t layout_signature(const object& obj);

  std::unordered_map<net_id, tracked_object, net_id_hash> objects_;
  std::unordered_map<uint32_t, net_id> by_local_;
  std::unordered_set<uint32_t> scene_file_ids_;
  std::map<uint8_t, peer_replication> peers_;
  uint32_t next_serial_ = 1;
  replicator_counters counters_;

 public:
  /// @brief Next runtime serial for this app (never reused in a session).
  uint32_t allocate_serial() { return next_serial_++; }
};

} // namespace bdg::genie
