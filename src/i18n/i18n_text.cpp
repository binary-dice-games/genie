// MIT License © 2026 Binary Dice Games
/// @file i18n_text.cpp
#include "src/i18n/i18n_text.hpp"

#include <i18n/translations.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <unordered_set>

namespace bdg::genie::i18n {

namespace {

std::string_view trim(std::string_view s) {
  const size_t b = s.find_first_not_of(" \t\r");
  if (b == std::string_view::npos)
    return {};
  const size_t e = s.find_last_not_of(" \t\r");
  return s.substr(b, e - b + 1);
}

// ── UTF-8 ────────────────────────────────────────────────────────────────────

/// Decodes the code point at @p i (advancing it); invalid bytes read as
/// themselves.
uint32_t next_code_point(std::string_view s, size_t& i) {
  const auto c = static_cast<unsigned char>(s[i]);
  const int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
  if (extra == 0 || i + static_cast<size_t>(extra) >= s.size()) {
    ++i;
    return c;
  }
  uint32_t cp = extra == 0 ? c : extra == 1 ? (c & 0x1Fu) : extra == 2 ? (c & 0x0Fu) : (c & 0x07u);
  size_t j = i + 1;
  for (int k = 0; k < extra; ++k, ++j) {
    if (j >= s.size() || (static_cast<unsigned char>(s[j]) & 0xC0u) != 0x80u) {
      ++i;
      return c;
    }
    cp = (cp << 6) | (static_cast<unsigned char>(s[j]) & 0x3Fu);
  }
  i = j;
  return cp;
}

void append_utf8(std::string& out, uint32_t cp) {
  if (cp < 0x80) {
    out += static_cast<char>(cp);
  } else if (cp < 0x800) {
    out += static_cast<char>(0xC0 | (cp >> 6));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += static_cast<char>(0xE0 | (cp >> 12));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (cp >> 18));
    out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  }
}

uint32_t upper_code_point(uint32_t cp) {
  if (cp >= 'a' && cp <= 'z')
    return cp - 0x20;
  if (cp >= 0xE0 && cp <= 0xFE && cp != 0xF7)
    return cp - 0x20;
  if (cp == 0xFF)
    return 0x178;
  if ((cp >= 0x100 && cp <= 0x137) || (cp >= 0x14A && cp <= 0x177))
    return (cp & 1u) ? cp - 1 : cp;
  if ((cp >= 0x139 && cp <= 0x148) || (cp >= 0x179 && cp <= 0x17E))
    return (cp & 1u) ? cp : cp - 1;
  if (cp == 0x3C2)
    return 0x3A3;
  if (cp >= 0x3B1 && cp <= 0x3C9)
    return cp - 0x20;
  if (cp >= 0x430 && cp <= 0x44F)
    return cp - 0x20;
  if (cp >= 0x450 && cp <= 0x45F)
    return cp - 0x50;
  return cp;
}

// ── Pseudo-localization ──────────────────────────────────────────────────────

constexpr uint32_t kPseudoLower[26] = {0x227, 0x180, 0x188, 0x1E13, 0x1E17, 0x192, 0x260, 0x127, 0x12B,
    0x135, 0x137, 0x140, 0x1E3F, 0x19E, 0x1FF, 0x1A5, 0x24B, 0x159, 0x15F, 0x167, 0x16D, 0x1E7D, 0x1E87,
    0x1E8B, 0x1E8F, 0x1E91};
constexpr uint32_t kPseudoUpper[26] = {0x226, 0x181, 0x187, 0x1E12, 0x1E16, 0x191, 0x193, 0x126, 0x12A,
    0x134, 0x136, 0x13F, 0x1E3E, 0x220, 0x1FE, 0x1A4, 0x24A, 0x158, 0x15E, 0x166, 0x16C, 0x1E7C, 0x1E86,
    0x1E8A, 0x1E8E, 0x1E90};

// ── Numbers ──────────────────────────────────────────────────────────────────

struct number_symbols {
  const char* group;
  const char* decimal;
  int min_grouping; ///< Group only numbers with more integer digits than 3 + this - 1.
  bool percent_space;
};

number_symbols symbols_for(std::string_view language) {
  const std::string base = base_language(language);
  static const char* kNbsp = " ";
  static const char* kNarrowNbsp = " ";
  if (base == "de" || base == "it" || base == "nl" || base == "da" || base == "tr" || base == "id" ||
      base == "el")
    return {".", ",", 1, base == "de" || base == "da"};
  if (base == "es" || base == "pt")
    return {".", ",", base == "es" ? 2 : 1, false};
  if (base == "fr")
    return {kNarrowNbsp, ",", 1, true};
  if (base == "ru" || base == "uk" || base == "cs" || base == "sk" || base == "sv" || base == "nb" ||
      base == "fi")
    return {kNbsp, ",", 1, base == "ru" || base == "uk" || base == "cs" || base == "sk" || base == "sv" ||
                               base == "nb" || base == "fi"};
  if (base == "pl")
    return {kNbsp, ",", 2, false};
  return {",", ".", 1, false};
}

bool parse_number(const std::string& s, double& out, int& decimals) {
  if (s.empty())
    return false;
  char* end = nullptr;
  out = std::strtod(s.c_str(), &end);
  if (end == s.c_str() || *end != '\0' || !std::isfinite(out))
    return false;
  const size_t dot = s.find('.');
  decimals = dot == std::string::npos ? 0 : static_cast<int>(s.size() - dot - 1);
  if (s.find_first_of("eE") != std::string::npos)
    decimals = 0;
  return true;
}

} // namespace

// ── .lang files ──────────────────────────────────────────────────────────────

std::vector<std::pair<std::string, std::string>> parse_lang_entries(
    std::string_view text, std::vector<std::string>* duplicates) {
  // Keys are found with the same rules as wish::parse_translations(); the
  // values come from wish itself, so escapes and trimming match wish exactly.
  const wish::translation_map map = wish::parse_translations(text);
  std::vector<std::pair<std::string, std::string>> out;
  std::unordered_set<std::string> seen;
  size_t pos = 0;
  while (pos <= text.size()) {
    size_t nl = text.find('\n', pos);
    if (nl == std::string_view::npos)
      nl = text.size();
    const std::string_view line = trim(text.substr(pos, nl - pos));
    pos = nl + 1;
    if (line.empty() || line.front() == '#' || line.front() == ';')
      continue;
    const size_t eq = line.find('=');
    if (eq == std::string_view::npos)
      continue;
    const std::string key{trim(line.substr(0, eq))};
    if (key.empty())
      continue;
    if (!seen.insert(key).second) {
      if (duplicates)
        duplicates->push_back(key);
      continue;
    }
    const std::string* value = map.find(key);
    out.emplace_back(key, value ? *value : std::string{});
  }
  return out;
}

std::set<int> placeholders(std::string_view text) {
  std::set<int> out;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] != '{')
      continue;
    size_t j = i + 1;
    int n = 0;
    bool digits = false;
    while (j < text.size() && std::isdigit(static_cast<unsigned char>(text[j]))) {
      n = n * 10 + (text[j] - '0');
      digits = true;
      ++j;
    }
    if (!digits || j >= text.size())
      continue;
    if (text[j] == ':') {
      while (j < text.size() && text[j] != '}')
        ++j;
    }
    if (j < text.size() && text[j] == '}')
      out.insert(n);
  }
  return out;
}

// ── Plurals ──────────────────────────────────────────────────────────────────

std::string base_language(std::string_view language) {
  const size_t sep = language.find_first_of("-_");
  return std::string{sep == std::string_view::npos ? language : language.substr(0, sep)};
}

const char* plural_category(std::string_view language, int64_t n) {
  const std::string lang = base_language(language);
  const int64_t a = n < 0 ? -n : n;
  const int64_t m10 = a % 10;
  const int64_t m100 = a % 100;
  if (lang == "ja" || lang == "zh" || lang == "ko" || lang == "vi" || lang == "th" || lang == "id")
    return "other";
  if (lang == "fr" || lang == "pt")
    return a <= 1 ? "one" : "other";
  if (lang == "pl") {
    if (a == 1)
      return "one";
    if (m10 >= 2 && m10 <= 4 && (m100 < 12 || m100 > 14))
      return "few";
    return "many";
  }
  if (lang == "ru" || lang == "uk") {
    if (m10 == 1 && m100 != 11)
      return "one";
    if (m10 >= 2 && m10 <= 4 && (m100 < 12 || m100 > 14))
      return "few";
    return "many";
  }
  if (lang == "cs" || lang == "sk") {
    if (a == 1)
      return "one";
    if (a >= 2 && a <= 4)
      return "few";
    return "other";
  }
  if (lang == "ar") {
    if (a == 0)
      return "zero";
    if (a == 1)
      return "one";
    if (a == 2)
      return "two";
    if (m100 >= 3 && m100 <= 10)
      return "few";
    if (m100 >= 11)
      return "many";
    return "other";
  }
  return a == 1 ? "one" : "other";
}

std::vector<std::string> plural_categories(std::string_view language) {
  const std::string lang = base_language(language);
  if (lang == "ja" || lang == "zh" || lang == "ko" || lang == "vi" || lang == "th" || lang == "id")
    return {"other"};
  if (lang == "pl" || lang == "ru" || lang == "uk")
    return {"one", "few", "many", "other"};
  if (lang == "cs" || lang == "sk")
    return {"one", "few", "other"};
  if (lang == "ar")
    return {"zero", "one", "two", "few", "many", "other"};
  return {"one", "other"};
}

// ── Pseudo-localization ──────────────────────────────────────────────────────

std::string pseudo_localize(std::string_view text) {
  std::string out = "[";
  size_t letters = 0;
  size_t i = 0;
  while (i < text.size()) {
    if (text[i] == '{') { // keep placeholders verbatim
      const size_t close = text.find('}', i);
      if (close != std::string_view::npos) {
        out.append(text.substr(i, close - i + 1));
        i = close + 1;
        continue;
      }
    }
    const uint32_t cp = next_code_point(text, i);
    if (cp >= 'a' && cp <= 'z')
      append_utf8(out, kPseudoLower[cp - 'a']);
    else if (cp >= 'A' && cp <= 'Z')
      append_utf8(out, kPseudoUpper[cp - 'A']);
    else
      append_utf8(out, cp);
    if (cp != ' ' && cp != '\n')
      ++letters;
  }
  const size_t pad = std::max<size_t>(1, (letters * 2 + 4) / 5);
  out += ' ';
  out.append(pad, '!');
  out += ']';
  return out;
}

// ── Numbers ──────────────────────────────────────────────────────────────────

std::string format_number(std::string_view language, double value, int decimals) {
  decimals = std::clamp(decimals, 0, 6);
  const number_symbols sym = symbols_for(language);
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.*f", decimals, std::fabs(value));
  std::string digits = buf;
  std::string frac;
  if (const size_t dot = digits.find('.'); dot != std::string::npos) {
    frac = digits.substr(dot + 1);
    digits.resize(dot);
  }
  std::string grouped;
  const bool group = static_cast<int>(digits.size()) >= 3 + sym.min_grouping;
  for (size_t k = 0; k < digits.size(); ++k) {
    if (group && k > 0 && (digits.size() - k) % 3 == 0)
      grouped += sym.group;
    grouped += digits[k];
  }
  std::string out;
  const bool negative = value < 0 && std::fabs(value) * std::pow(10.0, decimals) >= 0.5;
  if (negative)
    out += '-';
  out += grouped;
  if (!frac.empty()) {
    out += sym.decimal;
    out += frac;
  }
  return out;
}

std::string format_percent(std::string_view language, double fraction) {
  const number_symbols sym = symbols_for(language);
  std::string out = format_number(language, std::round(fraction * 100.0), 0);
  if (sym.percent_space)
    out += " ";
  out += '%';
  return out;
}

std::string format_message(std::string_view language, std::string_view pattern, const std::vector<std::string>& args) {
  std::string expanded;
  expanded.reserve(pattern.size());
  size_t i = 0;
  while (i < pattern.size()) {
    if (pattern[i] == '{') {
      size_t j = i + 1;
      size_t n = 0;
      bool digits = false;
      while (j < pattern.size() && std::isdigit(static_cast<unsigned char>(pattern[j]))) {
        n = n * 10 + static_cast<size_t>(pattern[j] - '0');
        digits = true;
        ++j;
      }
      if (digits && j + 2 < pattern.size() && pattern[j] == ':' && (pattern[j + 1] == 'n' || pattern[j + 1] == 'p') &&
          pattern[j + 2] == '}') {
        if (n < args.size()) {
          double v = 0.0;
          int decimals = 0;
          if (!parse_number(args[n], v, decimals))
            expanded += args[n];
          else if (pattern[j + 1] == 'n')
            expanded += format_number(language, v, std::min(decimals, 3));
          else
            expanded += format_percent(language, v);
        } else {
          expanded.append(pattern.substr(i, j + 3 - i));
        }
        i = j + 3;
        continue;
      }
    }
    expanded += pattern[i];
    ++i;
  }
  return wish::format_text(expanded, args);
}

std::string to_upper(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  size_t i = 0;
  while (i < text.size())
    append_utf8(out, upper_code_point(next_code_point(text, i)));
  return out;
}

} // namespace bdg::genie::i18n
