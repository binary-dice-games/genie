// MIT License © 2026 Binary Dice Games
/**
 * @file network_manager.hpp
 * @brief genie::network_manager -- the per-session multiplayer manager
 *        (spec/39_networking/DESIGN.md).
 *
 * One per genie session, reachable as `"__GenieNetworkManager"`. It owns a
 * `net_driver`, the peer table and a `replicator`, and runs twice a frame
 * while the simulation runs (DESIGN 13.1):
 *
 *  - `receive()` after input: drains the driver, runs the handshake, applies
 *    spawns, destroys and received values.
 *  - `send()` after scripts and physics: at `net.tick_rate`, compares the
 *    values this app is authority for and sends what each peer lacks.
 *
 * Offline (no session), every query answers as if this app were host and
 * owner of everything, so games run unchanged without a network.
 *
 * Threading: like the other managers, every call happens on the render
 * thread with the session lock held (RMI dispatch holds the same lock).
 */
#pragma once

#include "src/net/interpolator.hpp"
#include "src/net/lag_history.hpp"
#include "src/net/net_config.hpp"
#include "src/net/net_driver.hpp"
#include "src/net/net_protocol.hpp"
#include "src/net/net_session.hpp"
#include "src/net/prediction.hpp"
#include "src/net/replicator.hpp"
#include "src/net/sim_clock.hpp"
#include "src/math/transform2d.hpp"
#include "src/config/game_time.hpp"
#include "src/scene/network_component.hpp"

#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace bdg::genie {

class event_manager;
class layer;
class object;
class scene;
class scene_manager;

/// @brief What the network manager needs from the rest of the session.
struct net_services {
  std::shared_ptr<scene_manager> scenes;
  std::shared_ptr<event_manager> events; ///< may be null (no events)
  /// Milliseconds on a monotonic clock; default: `steady_clock`.
  std::function<int64_t()> clock;
  /// Creates the driver for `host()`/`connect()`; default: the UDP driver
  /// when built with `GENIE_ENABLE_NET`, otherwise null (host/connect fail).
  std::function<std::unique_ptr<net_driver>()> make_driver;
  /// Project identity checked in the handshake.
  std::string project_id;
  /// Content hash checked in the handshake (DESIGN 10.1); null or 0 skips
  /// the check. `genie::context` hashes the project's scene files.
  std::function<uint64_t()> content_hash;
  /// Settings; default: `net_settings::from_config()` at instantiation.
  std::optional<net_settings> settings;
  /// Time scale of the fixed simulation clock; may be null (1).
  game_time_ptr game_time;
};

/// @brief The peer an `"owner"` value names (0 and out of range: the host).
inline uint8_t peer_of_owner(int32_t owner) {
  return owner <= 0 || owner > 254 ? kHostPeer : static_cast<uint8_t>(owner);
}

/// @brief Per-peer statistics (`network_manager.stats()`).
struct net_peer_stats {
  uint8_t peer = 0;
  float rtt_ms = 0.0f;
  float loss = 0.0f;
  uint64_t bytes_out = 0;
  uint64_t bytes_in = 0;
  size_t pending_fields = 0;
  bool direct = false;
  // Prediction (spec/46_network_prediction).
  float corrections_per_s = 0.0f; ///< on a joiner, the host's entry: rewinds in the last second
  float mean_error = 0.0f;        ///< their average size (world units)
  int32_t input_buffer = 0;       ///< on the host: commands held for this peer
};

class network_manager;
using network_manager_ptr = std::shared_ptr<network_manager>;

class network_manager : public bison::dynamic {
 public:
  static network_manager_ptr instantiate(net_services services);

  network_manager(bison::dynamic&& base, net_services services);
  ~network_manager() override;

  // ── Session control (DESIGN 10.1) ────────────────────────────────────────

  /**
   * @brief Start a network session with this app as host (peer 1),
   *        replicating the active scene.
   * @param address  Listen address ("" = any).
   * @throws std::runtime_error when already in a session, there is no
   *         active scene, there is no driver, or listening fails.
   */
  void host(uint16_t port, net_mode mode, const std::string& address = {});

  /**
   * @brief Join the session hosted at @p address:@p port. Asynchronous:
   *        `state()` moves to `connecting`, `loading`, then `connected`.
   * @throws std::runtime_error when already in a session or there is no driver.
   */
  void connect(const std::string& address, uint16_t port);

  /// @brief Where this app accepts direct P2P links when it joins
  ///        (default: none; the host relays for it).
  void set_listen_endpoint(const net_endpoint& ep) { listen_endpoint_ = ep; }

  /// @brief Leave the session (sends `bye`). Idempotent.
  void disconnect(const std::string& reason = "disconnected");

  net_state state() const { return state_; }
  bool active() const { return state_ != net_state::offline; }
  bool is_host() const { return state_ == net_state::offline || state_ == net_state::hosting; }
  /// @brief This app's peer id (offline: 1).
  uint8_t local_peer() const { return local_peer_; }
  net_mode mode() const { return mode_; }
  /// @brief Every peer of the session including this one, ascending.
  std::vector<uint8_t> peer_ids() const;
  /// @brief Display name of @p peer ("" if unknown).
  std::string peer_name(uint8_t peer) const;
  void set_display_name(std::string name) { display_name_ = std::move(name); }

  // ── Frame hooks (DESIGN 13.1) ─────────────────────────────────────────────

  /// @brief Drain the driver and apply what arrived.
  void receive();
  /// @brief Compare and send, at most `tick_rate` times per second.
  void send();
  /// @brief In place of both while the scene is still loading: pings the
  ///        peers, so they do not drop this one. What they send is kept for
  ///        the next receive().
  void keep_alive();
  /// @brief `receive()` + `send()` regardless of the tick rate (tests), with
  ///        `simulate(sim_dt)` between them.
  void debug_step(double sim_dt = 0.0);
  /// @brief Write interpolated values for this frame (after `receive()`).
  void update_display();

  // ── Prediction (spec/46_network_prediction) ─────────────────────────────

  /// @brief Make objects carrying @p sim's component class run at the fixed
  ///        `net.sim_rate`, predicted when their authority says so. One per
  ///        class; a later one replaces it.
  void register_simulation(std::shared_ptr<predicted_simulation> sim);
  /// @brief The simulation of @p obj, or null.
  predicted_simulation* find_simulation(const object& obj) const;
  /// @brief Run the fixed steps due since the last call (the frame loop, in
  ///        play mode, after `receive()`). Also offline.
  void simulate();
  /// @brief Run the fixed steps due after @p dt more seconds.
  void simulate(double dt);
  /// @brief Forget elapsed time; the next `simulate()` advances @p first_dt.
  void reset_sim_clock(float first_dt = 0.0f);
  /// @brief Whether this app runs @p obj ahead of the host.
  bool predicts(const object& obj) const;
  /// @brief How long a predicted spawn waits for the host's object.
  static constexpr int64_t kSpawnConfirmMs = 1000;

  /**
   * @brief Call from `predicted_simulation::step()` right after creating an
   *        object, so the shooter sees it at once and only once (DESIGN 5).
   *
   * On the predicting client @p spawned loses its `NetworkComponent` and
   * stays as a local copy until the host's object arrives, which replaces it
   * smoothly, or `kSpawnConfirmMs` passes. On the host the spawn is tagged
   * with the command that made it. A copy made while replaying is removed.
   * Offline, and outside `step()`, this does nothing.
   *
   * @param spawned  Already attached to the scene.
   * @param index    Tells apart several objects made by one step.
   */
  void predict_spawn(object& spawned, uint8_t index = 0);
  /// @brief Keep @p obj's recent positions for lag-compensated hit tests
  ///        (DESIGN 6). Forgotten when it leaves the scene.
  void track_hit_target(const object& obj);
  /// @brief World position of @p obj at host time @p host_ms, never further
  ///        back than `net.lag_compensation_ms`; its current position when it
  ///        is not a hit target. A simulation passes `sim_step::view_time`.
  vec2 position_at(const object& obj, int64_t host_ms) const;
  /// @brief Times a predicted object was rewound and replayed (statistics).
  uint64_t corrections() const { return corrections_; }
  /// @brief Rewinds of the last second, and their average size.
  float corrections_per_s() const;
  float mean_correction_error() const;
  /// @brief Host: commands held for every peer's objects.
  size_t buffered_commands() const;
  /// @brief Commands the host holds for @p obj, and its debt (tests, stats).
  const input_buffer* input_of(const object& obj) const;

  // ── Authority (DESIGN 10.2) ───────────────────────────────────────────────

  /// @brief Whether this app is authority for @p obj's own values.
  ///        Non-networked objects and offline play: true.
  bool is_authority(const object& obj) const;
  /// @brief Whether this app owns @p obj (Owner authority), or hosts a
  ///        Server-authority object. Offline: true.
  bool is_owner(const object& obj) const;
  /// @brief A networked object this app is not authority for (its body is
  ///        kinematic, driven by the replicated pose).
  bool is_remote(const object& obj) const;
  /// @brief Ask the host to make this app @p obj's owner.
  void request_ownership(const object& obj);
  /// @brief Host only: make @p peer the owner of @p obj. An object not
  ///        tracked yet (created this frame) gets the owner on its
  ///        `NetworkComponent`, so its spawn carries it.
  /// @throws std::runtime_error on a non-host, an object without a
  ///         `NetworkComponent` or an unknown peer.
  void set_owner(const object& obj, uint8_t peer);
  /// @brief Net id of @p obj, or an invalid id.
  net_id id_of(const object& obj) const;
  /// @brief The peer owning @p obj: its owner for Owner authority, else the
  ///        host (offline: the local peer).
  uint8_t owner_peer(const object& obj) const;
  /// @brief The local object for @p id, or null.
  object* object_of(const net_id& id) const;

  // ── Scripts (DESIGN 12.3, 12.4) ───────────────────────────────────────────

  /// @brief Answers a NetVar's role: 0 the object's authority, 1 the host,
  ///        2 the owner (from the declaring script class).
  using netvar_role_fn = std::function<uint8_t(const object& obj, bison::key_t name)>;
  /// @brief Receives a remote call addressed to this app.
  using rpc_handler = std::function<void(object& target, const std::string& name, bison::dynamic_ptr args,
      uint8_t sender)>;
  void set_netvar_role(netvar_role_fn fn) { netvar_role_ = std::move(fn); }
  void set_rpc_handler(rpc_handler fn) { rpc_handler_ = std::move(fn); }

  /**
   * @brief Send a remote call of @p name on @p target to peer @p dest, or to
   *        every other app when @p dest is 0. Reliable and ordered; routed
   *        through the host when there is no direct link.
   * @param args  Positional ("0".."n-1") and keyword entries, already
   *              checked by the caller (scripts).
   * @throws std::runtime_error offline, or for an object that is not
   *         networked.
   */
  void send_rpc(const object& target, const std::string& name, bison::dynamic_ptr args, uint8_t dest);

  // ── Statistics ────────────────────────────────────────────────────────────

  std::vector<net_peer_stats> stats();
  replicator_counters counters() const { return repl_.counters(); }
  /// @brief The host clock estimate (joiners).
  const net_clock& clock() const { return clock_; }
  /// @brief The interpolator (tests).
  const interpolator& interp() const { return interp_; }
  uint64_t dropped_messages() const { return dropped_messages_; }

  /// @brief Host time estimate in ms (the host: its own clock).
  int64_t host_time() const;
  /// @brief Settings in use.
  const net_settings& settings() const { return settings_; }
  net_settings& settings() { return settings_; }

  /// @brief The replicator (tests and tools).
  replicator& repl() { return repl_; }
  /// @brief The scene this session replicates, or null.
  std::shared_ptr<scene> net_scene() const { return scene_.lock(); }

 private:
  class host_adapter;
  friend class host_adapter;

  // net_session.cpp: session, handshake, joins.
  void on_connected(const net_driver_event& ev);
  void on_disconnected(net_link_id link);
  void on_message(net_link_id link, net_channel channel, std::span<const std::byte> data);
  void dispatch(uint8_t from, msg_kind kind, std::span<const std::byte> data);
  void handle_hello(net_link_id link, std::span<const std::byte> data);
  void start_scene_for(net_peer& p);
  void send_snapshot(net_peer& p);
  void broadcast_peer_list();
  void apply_peer_list(const msg_peer_list& m);
  void load_scene(const msg_scene_load& m);
  void drop_peer(uint8_t peer, const std::string& reason);
  void end_session(const std::string& reason, bool notify);
  void check_timeouts();
  void check_host_scene();
  void update_links();
  /// Queues a session event (peer_joined, peer_left, session_ended);
  /// flush_events() delivers it once the manager's state is settled.
  void publish(const char* channel, uint8_t peer, const std::string& text = {});
  /// Dispatches the channels publish() queued (end of receive() and of
  /// disconnect()), so subscribers never re-enter mid-message.
  void flush_events();
  void record_scene_ids(const scene& sc);
  void report_links();
  void violation(uint8_t peer, const std::string& what);

  // network_manager.cpp: replication.
  replicator_policy policy() const;
  uint8_t object_authority(const tracked_object& o) const;
  uint8_t field_authority(const tracked_object& o, const tracked_field& f) const;
  bool provides_object(const tracked_object& o, uint8_t peer) const;
  bool provides_spawn(const tracked_object& o, uint8_t peer) const;
  bool provides_field(const tracked_object& o, const tracked_field& f, uint8_t peer) const;
  bool linked_directly(uint8_t a, uint8_t b) const;
  void scan();
  void handle_vanished(std::vector<tracked_object>& vanished);
  void send_structure();
  void send_spawns();
  msg_spawn make_spawn(const tracked_object& root) const;
  /// Remembers each scene-file object's component classes (host).
  void record_file_components(const scene& file);
  /// Join snapshot: component_added/removed for scene-file objects whose
  /// components differ from the file's.
  void send_component_diffs(uint8_t peer);
  void handle_spawn(uint8_t from, std::span<const std::byte> data);
  void handle_spawned(uint8_t from, const msg_object_ref& m);
  void handle_destroy(uint8_t from, const net_id& id);
  void handle_reparent(uint8_t from, const msg_reparent& m);
  void handle_component_added(uint8_t from, const msg_component_added& m);
  void handle_component_removed(uint8_t from, const msg_component_removed& m);
  void handle_ownership_request(uint8_t from, const net_id& id);
  void handle_ownership_changed(uint8_t from, const msg_ownership_changed& m);
  void handle_state(uint8_t from, std::span<const std::byte> data);
  void handle_field_values(uint8_t from, const msg_field_values& m);
  void handle_rpc(uint8_t from, const msg_rpc& m);
  void change_owner(tracked_object& o, uint8_t peer);
  void apply_owner_leave(uint8_t peer);
  void remove_local(object& obj);
  bool place(object& obj, const net_parent_ref& where, bison::dynamic_ptr holder);
  net_parent_ref where_of(const object& obj) const;
  void send_state_packets();
  void send_pings();
  void handle_ping(uint8_t from, const msg_time_ping& m);
  void handle_pong(const msg_time_pong& m);

  // net_prediction.cpp: prediction.
  struct predicted_object {
    input_buffer input;            ///< host: the remote owner's commands
    uint32_t ack_tick = 0;         ///< host: last real command simulated
    std::vector<std::byte> ack_state;
    prediction_history history;    ///< owner: unacknowledged commands
    uint32_t acked = 0;            ///< owner: latest state ack applied
  };
  /// Whether this app predicts @p o (joiner, owner, simulation known).
  bool predicting(const tracked_object& o) const;
  /// The owner `msg_spawn`/`msg_ownership_changed` carry for @p o.
  uint8_t wire_owner(const tracked_object& o) const;
  /// A field the owner @p peer takes from state acks, not from the stream.
  bool owned_by_prediction(const tracked_object& o, bison::key_t component, bison::key_t field) const;
  void simulate_step(const std::vector<std::pair<object*, predicted_simulation*>>& objects, float dt,
      std::vector<net_id>& predicted_now);
  void send_input(const net_id& id);
  void send_predicted_states();
  void handle_input(uint8_t from, const msg_input& m);
  void handle_predicted_state(const net_predicted_state& s);
  void warn_unsimulated();
  /// The object with local id @p id, found by walking @p sc (the scene's id
  /// index can name objects that are gone).
  static object* find_live(const scene& sc, uint32_t id);
  void hand_over_spawn(object& replica, vec2 from);
  /// Removes the local copy of @p key, returning where it was.
  std::optional<vec2> take_local_spawn(const net_spawn_key& key);
  void expire_local_spawns();
  void record_hit_targets();
  void forget_prediction_objects();
  // Drawing: interpolation between the last two steps and smoothed
  // corrections, as a pose draw offset.
  struct draw_state {
    vec2 step_delta{0.0f, 0.0f};  ///< motion of the latest step
    vec2 correction{0.0f, 0.0f};  ///< offset left by corrections, at its start
    float correction_left = 0.0f; ///< seconds until it is gone
    uint32_t tick = 0;            ///< latest step
    bool handover = false;        ///< a replica taking over from a local copy
  };
  /// The command being stepped, for predict_spawn().
  struct step_context {
    bool inside = false;
    bool predicting = false; ///< a joiner running ahead of the host
    bool replaying = false;
    bool confirmed = false;  ///< a remote owner's real command
    uint8_t owner = 0;
    uint32_t tick = 0;
  };
  struct local_spawn {
    net_spawn_key key;
    uint32_t local_id = 0;
    int64_t expires_ms = 0;
  };
  vec2 correction_offset(const draw_state& d) const;
  void smooth_correction(const object& obj, vec2 error);
  void update_draw_offsets(double dt, bool stepped);
  void clear_draw_offsets();
  std::shared_ptr<scene> simulated_scene() const;

  // Links.
  net_peer* find_peer(uint8_t id);
  const net_peer* find_peer(uint8_t id) const;
  net_peer* peer_by_link(net_link_id link);
  /// @brief Send @p bytes to @p peer: directly, or through the host.
  void send_to(uint8_t peer, net_channel channel, const std::vector<std::byte>& bytes);
  /// @brief Send to every ready peer except @p except.
  void send_all(net_channel channel, const std::vector<std::byte>& bytes, uint8_t except = 0);
  int64_t now() const;
  /// The session's driver, worsened when the `net.debug_*` settings ask.
  std::unique_ptr<net_driver> make_session_driver() const;

  net_services svc_;
  std::shared_ptr<int> guard_token_ = std::make_shared<int>(0);
  net_settings settings_;
  std::shared_ptr<host_adapter> adapter_;
  std::unique_ptr<net_driver> driver_;
  std::vector<net_driver_event> held_events_; ///< polled by keep_alive(), for receive()
  net_state state_ = net_state::offline;
  net_mode mode_ = net_mode::client_server;
  uint8_t local_peer_ = kHostPeer;
  std::string display_name_;
  net_endpoint listen_endpoint_;
  std::vector<bison::key_t> published_channels_;
  /// Scene-file object id -> its component class keys, sorted.
  std::unordered_map<uint32_t, std::vector<uint32_t>> file_components_;
  net_link_id host_link_ = 0;          ///< joiner: the link to the host
  std::map<uint8_t, net_peer> peers_;  ///< remote peers
  std::unordered_map<net_link_id, uint8_t> link_peers_; ///< identified links
  std::map<net_link_id, int64_t> pending_links_; ///< host: connected, no hello yet (since)
  std::map<net_link_id, net_endpoint> link_remote_; ///< pending links: the remote endpoint
  uint8_t next_peer_id_ = 2;
  std::weak_ptr<scene> scene_;
  bison::key_t scene_name_{0U};
  uint32_t load_id_ = 0;
  bool in_snapshot_ = false;
  bool applying_ = false;              ///< the manager itself changes the scene
  replicator repl_;
  netvar_role_fn netvar_role_;
  rpc_handler rpc_handler_;
  uint32_t tick_ = 0;
  int64_t last_send_ms_ = 0;
  int64_t last_ping_ms_ = 0;
  int64_t connect_started_ms_ = 0;
  int64_t hello_sent_ms_ = 0;
  std::set<uint8_t> reported_direct_;  ///< P2P joiner: direct links last told the host
  int pings_sent_ = 0;
  net_clock clock_;                    ///< joiner: host clock estimate
  interpolator interp_;
  uint64_t dropped_messages_ = 0;
  std::vector<std::shared_ptr<predicted_simulation>> simulations_;
  std::unordered_map<net_id, predicted_object, net_id_hash> predicted_;
  std::unordered_set<uint32_t> warned_unsimulated_; ///< local object ids
  sim_clock sim_clock_;
  uint32_t sim_tick_ = 0;
  int64_t sim_last_ms_ = -1;
  double sim_first_dt_ = 0.0;
  uint64_t corrections_ = 0;
  std::deque<std::pair<int64_t, float>> recent_corrections_; ///< (time, size), the last second
  std::unordered_map<uint32_t, draw_state> draw_; ///< by local object id
  step_context stepping_;
  std::vector<local_spawn> local_spawns_;                    ///< client
  std::unordered_map<uint32_t, net_spawn_key> spawn_keys_;   ///< host, by local id
  std::unordered_set<uint32_t> hit_targets_;                 ///< local ids
  lag_history lag_;
};

/**
 * @brief The default handshake content hash: every `.scene` file under
 *        @p resource_dir (relative path and bytes, in path order), so two
 *        apps only join when their scenes are identical. 0 when there are
 *        none (the check is skipped).
 */
uint64_t project_content_hash(const std::filesystem::path& resource_dir);

/// @brief Register `"__GenieNetworkManager"` in the `"genie"` namespace.
void register_network_manager();

} // namespace bdg::genie
