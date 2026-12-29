// MIT License © 2026 Binary Dice Games
/**
 * @file nested_data.hpp
 * @brief The attribute of component fields that hold plain nested data
 *        (lists and dicts of values), which tools may read and write as JSON
 *        (spec/22_mcp_server/DESIGN.md section 5.3).
 *
 * Fields holding engine structures (tilemap chunks, child objects, assets)
 * do not carry it.
 */
#pragma once

#include "src/bison/bison_object.hpp"

namespace bdg::genie {

/// @brief Marks a `dynamic_ptr` field as plain nested data and says how its
///        entries are keyed.
class NestedData : public bison::attribute {
 public:
  enum class shape {
    list, ///< Entries keyed by the numbers 0..n-1.
    named_list, ///< Entries keyed by the names "0".."n-1" (script slots, effects).
    dict, ///< Entries keyed by name.
  };

  /// @param vectors  Every number is stored as a float vector, as shader
  ///                 parameters are (`0.5` is `[0.5]`).
  explicit NestedData(shape s, bool vectors = false) : shape_(s), vectors_(vectors) {}

  shape get_shape() const {
    return shape_;
  }
  bool vectors() const {
    return vectors_;
  }

 private:
  shape shape_;
  bool vectors_;
};

} // namespace bdg::genie
