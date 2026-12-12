// MIT License © 2026 Binary Dice Games
/**
 * @file ui_bindings.hpp
 * @brief Value bindings: widget fields that follow (and write back) a
 *        data source without scripts (spec/44_game_ui/DESIGN.md
 *        section 8.2).
 *
 * Any component of a UI element may carry a string field
 * `"<field>_binding"` holding `"{{source}}"` (braces optional). Each frame
 * ui_manager::update_bindings() reads the source: a changed source value is
 * written to `<field>` (converted to its type, without running any action
 * list), and on two-way sources a change of `<field>` made by the player
 * (the widget) is written back to the source. A binding that cannot
 * resolve leaves the field's literal value and logs once.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace bdg::genie {

class object;
class scene;
class settings_store;

/// @brief A parsed binding source.
struct ui_binding_source {
  enum class kind { settings, storage, global, scene, self, loading, engine };
  kind type = kind::settings;
  std::string key;       ///< settings/storage key, loading/engine name
  std::string path;      ///< object path (global/scene/self)
  std::string component; ///< component class (global/scene/self)
  std::string field;     ///< field name (global/scene/self)

  /// @brief Whether a widget change is written back (settings, global,
  ///        scene, self).
  bool two_way() const;
};

/**
 * @brief Parse `"settings:audio.music_volume"`, `"{{ scene:/World/Boss.
 *        HealthComponent.hp }}"`, ...
 *
 * Object sources split `<path>.<component>.<field>` at the last two dots;
 * `scene:` and `global:` paths are absolute (`/<layer>/<object>/...`),
 * `self:` paths are relative to the widget.
 *
 * @return nullopt for an unknown prefix or a malformed object source.
 */
std::optional<ui_binding_source> parse_ui_binding(const std::string& text);

/// @brief Where binding sources come from; null members fail their sources.
struct ui_binding_services {
  std::shared_ptr<settings_store> settings;
  /// `storage:` -- a `genie.storage` value.
  std::function<std::optional<bison::field>(const std::string& key)> storage;
  /// `global:` -- the persistent global scene (spec/43_persistence).
  std::function<scene*()> global_scene;
  /// `loading:progress` -- the current scene load, nullopt when idle.
  std::function<std::optional<float>()> loading_progress;
  /// `engine:<name>` other than `fps` (computed by the UI), e.g. `language`.
  std::function<std::optional<bison::field>(const std::string& name)> engine;
};

/// @brief The bindings of one scene's UI and their last values.
class ui_binding_set {
 public:
  /**
   * @brief Synchronize every binding found on the components of
   *        @p elements (objects of @p sc).
   * @param fps  The current frame rate (`engine:fps`).
   * @return The number of fields written (widget or source).
   */
  int update(scene& sc, const std::vector<object*>& elements, const ui_binding_services& services, float fps);

 private:
  struct state {
    std::string text; ///< the binding string the source was parsed from
    std::optional<ui_binding_source> source;
    std::optional<bison::field> last_source;
    bison::field last_target;
    bool warned = false;
    bool has_target = false; ///< last_target holds a widget value (unset settings)
    uint64_t seen = 0;
  };
  std::map<std::pair<const void*, uint32_t>, state> states_;
  uint64_t frame_ = 0;
};

} // namespace bdg::genie
