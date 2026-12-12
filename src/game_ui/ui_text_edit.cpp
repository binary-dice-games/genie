// MIT License © 2026 Binary Dice Games
/**
 * @file ui_text_edit.cpp
 * @brief The text input editing model (spec/44_game_ui/DESIGN.md section
 *        6.10).
 */
#include "src/game_ui/ui_text_edit.hpp"

#include <algorithm>
#include <vector>

namespace bdg::genie::ui {

namespace {

bool is_continuation(unsigned char c) {
  return (c & 0xC0) == 0x80;
}

/// Splits @p s into its code points' byte sequences.
std::vector<std::string> code_points(const std::string& s) {
  std::vector<std::string> out;
  for (std::size_t i = 0; i < s.size();) {
    std::size_t j = i + 1;
    while (j < s.size() && is_continuation(static_cast<unsigned char>(s[j])))
      ++j;
    out.push_back(s.substr(i, j - i));
    i = j;
  }
  return out;
}

bool is_ascii_letter(const std::string& cp) {
  return cp.size() == 1 && ((cp[0] >= 'a' && cp[0] <= 'z') || (cp[0] >= 'A' && cp[0] <= 'Z'));
}

bool is_digit(const std::string& cp) {
  return cp.size() == 1 && cp[0] >= '0' && cp[0] <= '9';
}

/// A letter for `name`: ASCII letters and every non-ASCII code point
/// (accented and non-Latin names).
bool is_name_letter(const std::string& cp) {
  return is_ascii_letter(cp) || static_cast<unsigned char>(cp[0]) >= 0x80;
}

std::string upper_ascii(std::string cp) {
  if (cp.size() == 1 && cp[0] >= 'a' && cp[0] <= 'z')
    cp[0] = static_cast<char>(cp[0] - 'a' + 'A');
  return cp;
}

/// Code point index of the start of the line holding @p index.
int line_begin(const std::vector<std::string>& cps, int index) {
  while (index > 0 && cps[static_cast<std::size_t>(index - 1)] != "\n")
    --index;
  return index;
}

int line_finish(const std::vector<std::string>& cps, int index) {
  const int n = static_cast<int>(cps.size());
  while (index < n && cps[static_cast<std::size_t>(index)] != "\n")
    ++index;
  return index;
}

} // namespace

int utf8_length(const std::string& s) {
  int n = 0;
  for (unsigned char c : s)
    if (!is_continuation(c))
      ++n;
  return n;
}

std::size_t utf8_offset(const std::string& s, int index) {
  if (index <= 0)
    return 0;
  int n = 0;
  for (std::size_t i = 0; i < s.size(); ++i) {
    if (!is_continuation(static_cast<unsigned char>(s[i]))) {
      if (n == index)
        return i;
      ++n;
    }
  }
  return s.size();
}

std::string utf8_substr(const std::string& s, int begin, int end) {
  const std::size_t b = utf8_offset(s, begin);
  const std::size_t e = utf8_offset(s, end);
  return e > b ? s.substr(b, e - b) : std::string{};
}

std::string display_text(const std::string& text, text_content_type type, const std::string& mask) {
  if (type != text_content_type::password)
    return text;
  std::string out;
  const int n = utf8_length(text);
  for (int i = 0; i < n; ++i)
    out += mask.empty() ? std::string{"*"} : mask;
  return out;
}

// ── text_edit ───────────────────────────────────────────────────────────────

std::string text_edit::selected() const {
  return utf8_substr(text, selection_begin(), selection_end());
}

void text_edit::clamp() {
  const int n = utf8_length(text);
  caret = std::clamp(caret, 0, n);
  anchor = std::clamp(anchor, 0, n);
}

void text_edit::set_caret(int index, bool extend) {
  caret = std::clamp(index, 0, utf8_length(text));
  if (!extend)
    anchor = caret;
}

void text_edit::select_all() {
  anchor = 0;
  caret = utf8_length(text);
}

void text_edit::move(int delta, bool extend) {
  if (!extend && has_selection()) {
    set_caret(delta < 0 ? selection_begin() : selection_end(), false);
    return;
  }
  set_caret(caret + delta, extend);
}

void text_edit::line_start(bool extend) {
  set_caret(line_begin(code_points(text), std::clamp(caret, 0, utf8_length(text))), extend);
}

void text_edit::line_end(bool extend) {
  set_caret(line_finish(code_points(text), std::clamp(caret, 0, utf8_length(text))), extend);
}

int text_edit::caret_line() const {
  const auto cps = code_points(text);
  int line = 0;
  for (int i = 0; i < caret && i < static_cast<int>(cps.size()); ++i)
    if (cps[static_cast<std::size_t>(i)] == "\n")
      ++line;
  return line;
}

int text_edit::caret_column() const {
  const auto cps = code_points(text);
  const int c = std::clamp(caret, 0, static_cast<int>(cps.size()));
  return c - line_begin(cps, c);
}

void text_edit::move_line(int delta, bool extend) {
  const auto cps = code_points(text);
  const int n = static_cast<int>(cps.size());
  const int column = caret_column();
  int start = line_begin(cps, std::clamp(caret, 0, n));
  if (delta < 0) {
    if (start == 0) {
      set_caret(0, extend);
      return;
    }
    start = line_begin(cps, start - 1);
  } else {
    const int finish = line_finish(cps, start);
    if (finish >= n) {
      set_caret(n, extend);
      return;
    }
    start = finish + 1;
  }
  set_caret(std::min(start + column, line_finish(cps, start)), extend);
}

bool text_edit::insert(const std::string& typed, text_content_type type, int max_length, bool multiline) {
  clamp();
  const int begin = selection_begin();
  const int end = selection_end();
  const std::string before = utf8_substr(text, 0, begin);
  const std::string after = utf8_substr(text, end, utf8_length(text));
  int length = utf8_length(before) + utf8_length(after);

  std::string accepted;
  int accepted_count = 0;
  std::string prev = before.empty() ? std::string{} : code_points(before).back();
  bool has_dot = (before + after).find('.') != std::string::npos;
  for (std::string cp : code_points(typed)) {
    if (max_length > 0 && length >= max_length)
      break;
    const unsigned char c0 = static_cast<unsigned char>(cp[0]);
    if (cp == "\r")
      continue;
    if (cp == "\n" && !(multiline && type == text_content_type::standard))
      continue;
    if (c0 < 0x20 && cp != "\n")
      continue;
    const int position = utf8_length(before) + accepted_count;
    switch (type) {
    case text_content_type::integer:
    case text_content_type::decimal:
      if (cp == "-") {
        if (position != 0 || (!after.empty() && after[0] == '-'))
          continue;
      } else if (cp == ".") {
        if (type != text_content_type::decimal || has_dot)
          continue;
        has_dot = true;
      } else if (!is_digit(cp)) {
        continue;
      }
      break;
    case text_content_type::alphanumeric:
      if (!is_ascii_letter(cp) && !is_digit(cp))
        continue;
      break;
    case text_content_type::name:
      if (cp == " " || cp == "'" || cp == "-") {
        if (prev.empty() || prev == " ")
          continue; // no leading or doubled separators
      } else if (!is_name_letter(cp)) {
        continue;
      } else if (prev.empty() || prev == " " || prev == "-") {
        cp = upper_ascii(cp);
      }
      break;
    default:
      break;
    }
    accepted += cp;
    prev = cp;
    ++accepted_count;
    ++length;
  }
  if (accepted.empty() && begin == end)
    return false;
  text = before + accepted + after;
  caret = anchor = begin + accepted_count;
  return true;
}

bool text_edit::erase_selection() {
  clamp();
  if (!has_selection())
    return false;
  const int begin = selection_begin();
  text = utf8_substr(text, 0, begin) + utf8_substr(text, selection_end(), utf8_length(text));
  caret = anchor = begin;
  return true;
}

bool text_edit::erase_back() {
  if (erase_selection())
    return true;
  if (caret <= 0)
    return false;
  anchor = caret - 1;
  return erase_selection();
}

bool text_edit::erase_forward() {
  if (erase_selection())
    return true;
  if (caret >= utf8_length(text))
    return false;
  anchor = caret + 1;
  return erase_selection();
}

} // namespace bdg::genie::ui
