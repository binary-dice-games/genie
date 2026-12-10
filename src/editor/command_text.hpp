// MIT License © 2026 Binary Dice Games
/**
 * @file command_text.hpp
 * @brief Short display text for editor history labels: field values, field
 *        and class names, object names (spec/29_undo_history/DESIGN.md
 *        sections 5.2 and 5.3).
 *
 * Shared by the editor commands' `describe()`, the History panel and MCP,
 * so every place formats a value the same way. None of these throw.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace bdg::genie {

/// Longest label a command builds (the History panel shows the uncut text in
/// a tooltip only when a label had to be cut).
inline constexpr std::size_t kMaxLabel = 96;

/// Longest quoted string value inside a label.
inline constexpr std::size_t kMaxValueText = 32;

/**
 * @brief Short display text of one field value.
 *
 * Floats with up to 3 decimals and no trailing zeros (`96`, `0.5`), numeric
 * vectors as tuples (`(120, 48)`), bools as `on`/`off`, keys by their
 * registered name, strings quoted and cut to `kMaxValueText` (an atlas
 * reference `"atlas.png#hero"` shows only `"hero"`), objects and other
 * values as `{...}`. Unknown or empty: `-`.
 */
std::string format_value(const bison::field& f);

/// @brief Formats one float the way `format_value()` does.
std::string format_number(float v);

/// @brief `"move_speed"` -> `"Move Speed"`.
std::string humanize_key(std::string_view key);

/**
 * @brief Cuts @p s to at most @p max bytes, ending in `"..."` when cut.
 *        Never splits a UTF-8 sequence.
 */
std::string ellipsize(std::string s, std::size_t max);

/// @brief The registered name of @p k, or `#<id>` when none is registered.
std::string key_text(bison::key_t k);

/**
 * @brief An object's name for a label: its `"name"` field, or @p fallback
 *        (e.g. its collection key) when the name is empty.
 */
std::string object_label(const bison::dynamic& obj, const std::string& fallback = "object");

/// @brief A class's `DisplayName` in @p ns without a trailing `" Component"`
///        (`"Rigidbody Component"` -> `"Rigidbody"`).
std::string class_label(bison::key_t ns, bison::key_t klass);

/**
 * @brief A field's display name: the `DisplayName` attribute of @p field_key
 *        on @p owner (its own field, else its class prototype's), or the
 *        humanized key.
 */
std::string field_label(const bison::dynamic& owner, bison::key_t field_key);

/// @brief `"textures/hero.atlas"` -> `"hero.atlas"`.
std::string file_name_of(const std::string& path);

/// @brief `"\"" + s + "\""`.
std::string quoted(const std::string& s);

} // namespace bdg::genie
