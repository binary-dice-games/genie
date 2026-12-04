// MIT License © 2026 Binary Dice Games
/**
 * @file object_ref_field.hpp
 * @brief genie::object_ref_field -- an editor field referencing a scene
 *        object, assigned by dragging it from the Hierarchy (the object
 *        counterpart of the Inspector's asset slot).
 */
#pragma once

#include "src/editor/scene_path.hpp"

#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

#include <optional>

namespace bdg::genie {

class context;
class object;

/**
 * @brief State of one object reference field, shown by a `Selectable` the
 *        owning form creates. The form forwards that element's `"dropped"`
 *        events to `drop()`. The reference is by id, so it survives renames
 *        and resolves to null once the object is gone.
 */
class object_ref_field {
 public:
  /// @brief Turns @p slot (a `Selectable`) into this field's drop target.
  void bind(const wish::ui_element_ptr& slot);

  /// @brief The `__wish_id` of the bound element, for event routing.
  bison::key_t widget_id() const;

  /// @brief Assigns the object a Hierarchy drag @p payload names within
  ///        scene @p scene_name.
  /// @return `false` (reference unchanged) for any other payload or an
  ///         object that is not in that scene.
  bool drop(context& ctx, bison::key_t scene_name, const bison::dynamic& payload);

  /// @brief The referenced object, or null when unassigned or deleted; also
  ///        refreshes the shown name.
  object* resolve(context& ctx);

  /// @brief Unassigns the reference.
  void clear();

 private:
  void show(const std::string& text);

  wish::ui_element_ptr slot_;
  std::optional<object_ref> ref_;
};

} // namespace bdg::genie
