// MIT License © 2026 Binary Dice Games
/**
 * @file prediction.hpp
 * @brief Client-side prediction: the simulation interface, the host's input
 *        buffer and the owner's history
 *        (spec/46_network_prediction/DESIGN.md sections 3 and 4).
 *
 * Nothing here knows about links or objects' contents; `network_manager`
 * (net_prediction.cpp) drives it.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <span>
#include <vector>

namespace bdg::genie {

class object;

/// @brief One fixed simulation step.
struct sim_step {
  uint32_t tick = 0;      ///< the controlling app's tick number of this command
  float dt = 0.0f;        ///< seconds, always `1 / net.sim_rate`
  bool replaying = false; ///< re-running a step: repeat no side effect
  int64_t view_time = 0;  ///< host time the controlling player was seeing, ms
};

/**
 * @brief A component class whose objects can be predicted.
 *
 * Registered once per class with `network_manager::register_simulation()`.
 * The same `step()` runs offline, on the host, on the predicting client and
 * during replay.
 *
 * `step()` must depend only on the object's simulation state, the command,
 * `dt` and static scene geometry, and must move only its own object. Commands
 * may come from an untrusted peer: clamp them and refuse what the rules
 * forbid. An empty command means "no input".
 */
class predicted_simulation {
 public:
  virtual ~predicted_simulation() = default;
  /// @brief The component class that makes an object use this simulation.
  virtual bison::key_t component_class() const = 0;
  /// @brief Controlling app, once per frame: remember presses until a tick.
  virtual void latch_input(object&) {}
  /// @brief Controlling app: append this tick's input to @p command.
  virtual void sample_input(object&, std::vector<std::byte>& command) = 0;
  /// @brief Turn a command into its repeat: held input stays, presses go.
  virtual void clear_presses(std::vector<std::byte>& command) const = 0;
  virtual void step(object&, std::span<const std::byte> command, const sim_step& s) = 0;
  /// @brief Append everything `step()` reads and writes to @p state.
  virtual void save(const object&, std::vector<std::byte>& state) const = 0;
  virtual void load(object&, std::span<const std::byte> state) = 0;
  /// @brief Position error in world units; infinity when a discrete value
  ///        differs.
  virtual float error(std::span<const std::byte> a, std::span<const std::byte> b) const = 0;
  /// @brief Replicated fields the owner takes from state acks, not from the
  ///        replication stream.
  virtual bool owns_field(bison::key_t component, bison::key_t field) const = 0;
};

/// @brief Commands kept in one `input` message, and the largest command.
inline constexpr size_t kMaxInputCommands = 16;
inline constexpr size_t kMaxCommandBytes = 256;
/// @brief Largest predicted state sent to an owner.
inline constexpr size_t kMaxStateBytes = 1024;

/**
 * @brief Host side: one predicted object's incoming commands (DESIGN 4,
 *        steps 4-6).
 *
 * `take()` yields at most one command per host tick. A tick without one is
 * filled with the previous command (presses cleared by the caller), later
 * with a neutral one, and counted as debt: that many stale commands are
 * dropped when they arrive, so a client cannot gain time.
 */
class input_buffer {
 public:
  struct command {
    uint32_t tick = 0;
    int64_t view_time = 0;
    std::vector<std::byte> data;
  };
  enum class kind {
    waiting, ///< nothing ever received: step neutral, acknowledge nothing
    real,    ///< `value` is the client's command for `value.tick`
    repeat,  ///< `value` is the last command; clear its presses
    neutral, ///< starved: no input
  };
  struct result {
    kind type = kind::waiting;
    command value;
  };

  /// @brief Commands above the target that are kept before dropping.
  static constexpr size_t kSlack = 6;
  static constexpr size_t kMaxQueued = 30;

  /// @brief Store @p c unless its tick was already consumed or queued.
  void push(command c);
  /// @param target        Commands to hold before starting (jitter buffer).
  /// @param repeat_ticks  Starved ticks that repeat the last command.
  result take(size_t target, int repeat_ticks);

  size_t queued() const { return queue_.size(); }
  uint32_t debt() const { return debt_; }
  uint32_t dropped() const { return dropped_; }

 private:
  void drop_oldest();

  std::map<uint32_t, command> queue_;
  command last_;
  uint32_t consumed_ = 0; ///< highest tick consumed or dropped
  uint32_t debt_ = 0;
  uint32_t dropped_ = 0;
  int starved_ = 0;
  bool started_ = false;
};

/// @brief Owner side: unacknowledged commands and the states they led to.
class prediction_history {
 public:
  struct entry {
    uint32_t tick = 0;
    int64_t view_time = 0;
    std::vector<std::byte> command;
    std::vector<std::byte> state; ///< after stepping `command`
  };
  static constexpr size_t kCapacity = 128;

  void push(entry e);
  /// @brief The entry of @p tick, or null.
  const entry* find(uint32_t tick) const;
  /// @brief Forget every entry up to and including @p tick.
  void drop_through(uint32_t tick);
  std::deque<entry>& entries() { return entries_; }
  const std::deque<entry>& entries() const { return entries_; }
  void clear() { entries_.clear(); }

 private:
  std::deque<entry> entries_;
};

} // namespace bdg::genie
