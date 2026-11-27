// MIT License © 2026 Binary Dice Games
/**
 * @file script_component.hpp
 * @brief genie::script_component -- attaches script assets to an object,
 *        registered as "ScriptComponent" (spec/23_scripting/DESIGN.md
 *        section 6.2).
 */
#pragma once

#include "src/scene/component.hpp"

#include <cstdint>
#include <string>

namespace bdg::genie {

/**
 * @brief Ordered script slots of one object.
 *
 * An object holds at most one component per class, so Unity's "several
 * scripts per GameObject" is modeled as slots inside this one component.
 *
 * Fields:
 *  - `"slots"` (`dynamic_ptr`) -- slot `i` is the nested dynamic under key
 *    `"<i>"`, holding `"script"` (asset path), `"class_name"` (optional
 *    Behaviour subclass name), `"enabled"` (`bool`) and `"params"` (a nested
 *    dynamic of declared parameter values, persisted with the scene).
 *    Slots are the consecutive non-null entries `"0"`, `"1"`, ...: there is
 *    no separate count field, so replacing `"slots"` with an edited copy
 *    (`clone_slots()`) is one complete, undoable editor edit.
 *
 * Holds only data (genie's components-hold-data rule): live script
 * instances are owned by `script_manager`, keyed by object id and slot.
 */
class script_component : public component {
 public:
  explicit script_component(bison::dynamic&& base)
      : component(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{
        std::make_shared<script_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Number of slots.
  int32_t slot_count() const;

  /// @brief Deep copy of `"slots"` (for an undoable whole-field edit).
  bison::dynamic_ptr clone_slots() const;

  /// @brief Slot @p index, or null if out of range.
  bison::dynamic_ptr slot(int32_t index) const;

  /**
   * @brief Append a slot running @p script (asset path).
   * @param class_name Behaviour subclass; empty = the module's only one.
   * @return The new slot's index.
   */
  int32_t add_slot(
      const std::string& script,
      const std::string& class_name = {});

  /// @brief Remove slot @p index, shifting later slots down. No-op if out of
  /// range.
  void remove_slot(int32_t index);

  /// @brief Enable or disable slot @p index.
  void set_enabled(int32_t index, bool enabled);

  /// @brief Store parameter @p name of slot @p index (persisted with the
  /// scene).
  void set_param(int32_t index, bison::key_t name, bison::field value);
};

/// @brief Register `script_component` as `"ScriptComponent"` (parent
/// `"Component"`).
void register_script_component();

} // namespace bdg::genie
