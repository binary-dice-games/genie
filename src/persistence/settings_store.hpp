// MIT License © 2026 Binary Dice Games
/**
 * @file settings_store.hpp
 * @brief genie::settings_store -- the player's settings (volumes, language,
 *        UI scale...), registered as "__GenieSettingsStore"
 *        (spec/44_game_ui/DESIGN.md section 8.2).
 *
 * `genie.storage` belongs to the script VM, which writes it whole, so the
 * engine cannot write keys into it. Player settings live here instead: a
 * flat map of keys (`"audio.music_volume"`) to `bool`, `int32_t`, `float`
 * or `std::string` values, persisted as `settings.json` next to the save
 * slots (player data, so JSON, not a baked resource). UI bindings
 * (`settings:<key>`), the `SetSetting` UI action and `genie.settings` read
 * and write it; the engine applies its well-known keys (`audio.*_volume`,
 * `locale.language`, `ui.scale`) through the applier, always on the frame
 * thread (apply_pending()).
 *
 * Thread-safe: every method may be called from the RMI and frame threads.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

class settings_store;
using settings_store_ptr = std::shared_ptr<settings_store>;

class settings_store : public bison::dynamic {
 public:
  /// @brief Receives a changed key and its new value (apply_pending()).
  using applier = std::function<void(const std::string& key, const bison::field& value)>;
  /// @brief The value of an unset key, or nullopt (set_default_provider()).
  using default_provider = std::function<std::optional<bison::field>(const std::string& key)>;

  /// @brief Create a store backed by @p file (not read yet; see load()).
  ///        An empty path keeps the settings in memory only.
  static settings_store_ptr instantiate(std::filesystem::path file);

  settings_store(bison::dynamic&& base, std::filesystem::path file);
  ~settings_store() override;

  /// @brief Read the file (a missing or malformed file leaves the store
  ///        empty and logs a warning for the malformed case). Every loaded
  ///        key is queued for apply_pending().
  void load();

  /**
   * @brief The value of @p key: the stored one, else the default provider's
   *        (the engine's current state for a well-known key), else nullopt.
   */
  std::optional<bison::field> get(const std::string& key) const;

  /// @brief Whether @p key holds a stored (player-set or loaded) value.
  bool has(const std::string& key) const;

  /**
   * @brief Set @p key. Values are normalized to `bool`, `int32_t`, `float`
   *        or `std::string` (other numeric types convert; anything else is
   *        rejected).
   * @return True when the stored value changed (the key is then queued for
   *         the applier and the file is written after a short delay).
   * @throws std::invalid_argument for an empty key or an unsupported type.
   */
  bool set(const std::string& key, const bison::field& value);

  /// @brief Every key, sorted.
  std::vector<std::string> keys() const;

  /// @brief Bumped by every change (bindings poll it to skip unchanged frames).
  std::uint64_t version() const;

  /// @brief Install the engine's applier (genie::context does).
  void set_applier(applier fn);

  /**
   * @brief Install the source of unset keys' values (genie::context
   *        reports the engine's current state for the well-known keys, so
   *        an options menu shows the language, volumes and window in use).
   *        Defaults are never stored, written or applied; keys() lists
   *        stored keys only. Called without the store's lock held.
   */
  void set_default_provider(default_provider fn);

  /**
   * @brief Run the applier for every key changed since the last call, then
   *        write the file if the last change is older than @p write_delay.
   *        Called once per frame by update_session().
   */
  void apply_pending(std::chrono::milliseconds write_delay = std::chrono::milliseconds(500));

  /// @brief Write the file now if anything changed since the last write.
  /// @return False when the write failed (logged).
  bool flush();

  /// @brief The backing file (empty: memory only).
  const std::filesystem::path& file() const { return file_; }

 private:
  mutable std::mutex mtx_;
  std::filesystem::path file_;
  std::map<std::string, bison::field> values_;
  std::vector<std::string> pending_;
  applier applier_;
  default_provider default_provider_;
  std::uint64_t version_ = 0;
  bool dirty_ = false;
  std::chrono::steady_clock::time_point changed_at_{};
};

/// @brief Register "__GenieSettingsStore" and its script methods
///        (`get`, `set`, `keys`). Safe to call more than once.
void register_settings_store();

} // namespace bdg::genie
