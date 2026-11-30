// MIT License © 2026 Binary Dice Games
/**
 * @file history_kind.hpp
 * @brief genie::history_kind -- the icon category of an undo history entry
 *        (spec/29_undo_history/DESIGN.md section 4.2).
 */
#pragma once

namespace bdg::genie {

/// @brief Icon category of a history entry. Closed set; the History panel
///        maps each to an icon and MCP reports `history_kind_name()`.
enum class history_kind {
  other,
  create,
  remove,
  component,
  move,
  rotate,
  scale,
  hierarchy,
  property,
  prefab,
  group,
  sketch,
};

/// @brief Stable lower-case name of @p kind ("property", ...).
const char* history_kind_name(history_kind kind);

} // namespace bdg::genie
