// MIT License © 2026 Binary Dice Games
/**
 * @file ui_text_edit.hpp
 * @brief The editing model of `UiTextInputComponent`
 *        (spec/44_game_ui/DESIGN.md section 6.10): UTF-8 text with a caret
 *        and a selection counted in code points, content-type filtering,
 *        length limits and password masking -- pure, without UI or input.
 */
#pragma once

#include <cstddef>
#include <string>

namespace bdg::genie::ui {

/// @brief `"content_type"` of a text input.
enum class text_content_type { standard, integer, decimal, alphanumeric, name, password };

/// @brief The number of code points of UTF-8 @p s.
int utf8_length(const std::string& s);

/// @brief The byte offset of code point @p index in @p s (clamped to the
///        string's ends).
std::size_t utf8_offset(const std::string& s, int index);

/// @brief Code points [@p begin, @p end) of @p s.
std::string utf8_substr(const std::string& s, int begin, int end);

/**
 * @brief What the text input shows for @p text: @p mask repeated once per
 *        code point for `password`, the text itself otherwise.
 */
std::string display_text(const std::string& text, text_content_type type, const std::string& mask);

/**
 * @brief A text being edited: the caret and the selection anchor are code
 *        point indices; the selection is between them.
 */
struct text_edit {
  std::string text;
  int caret = 0;
  int anchor = 0;

  bool has_selection() const { return caret != anchor; }
  int selection_begin() const { return caret < anchor ? caret : anchor; }
  int selection_end() const { return caret < anchor ? anchor : caret; }
  std::string selected() const;

  /// @brief Clamp caret and anchor into the text (after an outside write).
  void clamp();
  /// @brief Put the caret at @p index; keeps the anchor when @p extend
  ///        (Shift), else collapses the selection.
  void set_caret(int index, bool extend);
  void select_all();
  /// @brief Left/right by @p delta code points; without @p extend a
  ///        selection collapses to its edge instead.
  void move(int delta, bool extend);
  /// @brief Home/End: the start or end of the caret's line.
  void line_start(bool extend);
  void line_end(bool extend);
  /// @brief Up/down a line (multi-line), keeping the column.
  void move_line(int delta, bool extend);
  /// @brief The caret's line (0-based) and column in code points.
  int caret_line() const;
  int caret_column() const;

  /**
   * @brief Replace the selection with @p typed, filtered for @p type
   *        (DESIGN 6.10): `integer` takes digits and a leading `-`,
   *        `decimal` also one `.`, `alphanumeric` ASCII letters and digits,
   *        `name` letters, spaces, `'` and `-` with each word capitalized.
   *        Control characters are dropped, newlines too unless
   *        @p multiline. Stops at @p max_length code points (0: no limit).
   * @return Whether the text changed.
   */
  bool insert(const std::string& typed, text_content_type type, int max_length, bool multiline);

  /// @brief Backspace / Delete: the selection, else one code point.
  bool erase_back();
  bool erase_forward();
  /// @brief Delete the selection (Ctrl+X after copying it).
  bool erase_selection();
};

} // namespace bdg::genie::ui
