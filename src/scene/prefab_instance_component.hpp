// MIT License © 2026 Binary Dice Games
/**
 * @file prefab_instance_component.hpp
 * @brief genie::prefab_instance_component -- the link from a prefab
 *        instance's root object to its `.prefab` asset, plus the instance's
 *        override marks. Registered as "PrefabInstanceComponent".
 *
 * See spec/24_prefabs/DESIGN.md sections 3 and 6. Holds data only; no
 * manager ticks it. `prefab_manager` reads and writes it.
 */
#pragma once

#include "src/scene/component.hpp"

#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace bdg::genie {

class object;

/**
 * @brief One override mark (spec/24_prefabs/DESIGN.md section 3).
 *
 * `path` addresses a node relative to its outermost instance root (empty =
 * the root itself, section 6.1). `component` is a component class key, or 0
 * for the object's own fields. `field` is 0 for added/removed component
 * records.
 */
struct override_record {
  std::vector<bison::key_t> path;
  bison::key_t component{};
  bison::key_t field{};

  bool operator==(const override_record& o) const;
};

/// @brief The three record lists a `PrefabInstanceComponent` keeps.
enum class override_kind { field, added_component, removed_component };

/**
 * @brief Link to a prefab plus override marks, on an instance's root object.
 *
 * Fields:
 *  - `"prefab"` (string): sandbox path of the `.prefab` file.
 *  - `"synced_revision"` (string): expanded revision last synced from
 *    (spec/24_prefabs/DESIGN.md section 6.5); a string so the full 64-bit
 *    hash fits.
 *  - `"synced_nodes"` (string): the `"prefab_node"` ids this instance
 *    owned at its last sync, space-separated (spec/24_prefabs/DESIGN.md
 *    section 6.1).
 *  - `"overrides"`, `"added_components"`, `"removed_components"` (string):
 *    one record per line, `"<path> <component> <field>"`. `<path>` is the
 *    node ids joined by `/` (`.` for the root); `<component>` is a class
 *    name or `-` for the object's own fields; `<field>` is omitted for
 *    component records. Keys print as registered names or `#xxxxxxxx`.
 *    Strings keep the marks readable in `.prefab` JSON and in the Inspector.
 */
class prefab_instance_component : public component {
 public:
  explicit prefab_instance_component(bison::dynamic&& base)
      : component(std::move(base)) {}

  /// @brief Keeps the concrete type through `clone_ptr()` (see `component`).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{
        std::make_shared<prefab_instance_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief The `"prefab"` path.
  std::string prefab_path() const;

  /// @brief Parsed records of one list (malformed lines are skipped).
  std::vector<override_record> records(override_kind kind) const;

  /// @brief Replace one list.
  void set_records(
      override_kind kind,
      const std::vector<override_record>& records);

  /// @brief Whether @p r is in the list.
  bool has_record(override_kind kind, const override_record& r) const;

  /// @brief Add @p r unless present. @return Whether it was added.
  bool add_record(override_kind kind, const override_record& r);

  /// @brief Remove @p r if present. @return Whether it was removed.
  bool remove_record(override_kind kind, const override_record& r);

  /// @brief The `"synced_nodes"` ids (hash values).
  std::unordered_set<bison::hash_t> synced_nodes() const;

  /// @brief Replace `"synced_nodes"` (written sorted, so it is deterministic).
  void set_synced_nodes(const std::unordered_set<bison::hash_t>& ids);
};

/// @brief Format a record as one list line.
std::string format_override_record(const override_record& r, bool with_field);

/// @brief Parse one list line. @return nullopt if malformed.
std::optional<override_record> parse_override_record(
    const std::string& line,
    bool with_field);

/// @brief The instance component on @p obj, or null.
prefab_instance_component* find_prefab_instance(const object& obj);

void register_prefab_instance_component();

} // namespace bdg::genie
