// MIT License © 2026 Binary Dice Games
/**
 * @file object_path.hpp
 * @brief genie::ObjectPath -- field attribute marking a `std::string` field as
 *        a path to another scene object, so the Inspector shows a drop target
 *        for it instead of a free-text row.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <string>

namespace bdg::genie {

/**
 * Marks a string field as holding an object path, relative to the object
 * that owns the component (see `resolve_ui_path()`). The Inspector builds a
 * slot that accepts an object dragged from the Hierarchy and stores its path.
 * Pair it with `Hidden` so no plain text row is shown.
 */
class ObjectPath : public bison::attribute {
 public:
  /// @param component Component class the referenced object must have (e.g.
  ///        "TextComponent"), or empty to accept any object.
  explicit ObjectPath(std::string component = {}) : component_(std::move(component)) {}

  const std::string& component() const { return component_; }

 private:
  std::string component_;
};

} // namespace bdg::genie
