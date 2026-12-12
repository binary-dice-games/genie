// MIT License © 2026 Binary Dice Games
/**
 * @file i18n_text.hpp
 * @brief Localization helpers shared by the `strings` toolchain and the
 *        engine (`genie_i18n`, no engine dependency): reading wish `.lang`
 *        files as ordered entries, CLDR plural categories, pseudo-
 *        localization, locale number formatting and genie's message
 *        formatting on top of `wish::format_text()`
 *        (spec/44_game_ui/DESIGN.md section 7).
 */
#pragma once

#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bdg::genie::i18n {

// ── .lang files ──────────────────────────────────────────────────────────────

/**
 * @brief Every entry of a wish `.lang` file (extern/wish/docs/i18n.md), in
 *        first-appearance order of its key, with wish's own value parsing
 *        (`wish::parse_translations()`: trimming, `\n`/`\t`/`\\` escapes, a
 *        later duplicate wins).
 * @param duplicates  Receives keys defined more than once in @p text.
 */
std::vector<std::pair<std::string, std::string>> parse_lang_entries(
    std::string_view text, std::vector<std::string>* duplicates = nullptr);

/// @brief The placeholder numbers `{0}`, `{1:n}`, ... used in @p text.
std::set<int> placeholders(std::string_view text);

// ── Plurals (DESIGN 7.5) ─────────────────────────────────────────────────────

/**
 * @brief The CLDR cardinal plural category (`"zero"`, `"one"`, `"two"`,
 *        `"few"`, `"many"`, `"other"`) of integer @p n in language
 *        @p language (`"pt-BR"` uses `"pt"`'s rule). Languages without a
 *        built-in rule use English's (`one` for 1, else `other`).
 */
const char* plural_category(std::string_view language, int64_t n);

/// @brief The categories an integer count can produce in @p language
///        (the ones a translation must provide), `"other"` always last.
std::vector<std::string> plural_categories(std::string_view language);

// ── Pseudo-localization (DESIGN 7.8) ─────────────────────────────────────────

/// @brief The pseudo-language code.
inline constexpr std::string_view kPseudoLanguage = "qps";

/**
 * @brief @p text with ASCII letters replaced by accented look-alikes, about
 *        40 % padding and brackets: `"Play"` -> `"[Ƥŀȧẏ !!]"`. Placeholders
 *        (`{0}`), escapes already expanded (newlines) and non-ASCII text are
 *        kept.
 */
std::string pseudo_localize(std::string_view text);

// ── Numbers (DESIGN 7.9) ─────────────────────────────────────────────────────

/// @brief @p value with @p decimals fraction digits and the grouping and
///        decimal separators of @p language.
std::string format_number(std::string_view language, double value, int decimals);

/// @brief @p fraction (`0.5`) as a whole percent in @p language (`"50%"`,
///        `"50 %"` in French and German).
std::string format_percent(std::string_view language, double fraction);

/**
 * @brief `wish::format_text()` plus locale-aware `{i:n}` (number, decimals
 *        kept as written, at most 3) and `{i:p}` (percent of a fraction)
 *        placeholders. A non-numeric argument of `{i:n}`/`{i:p}` is inserted
 *        as it is.
 */
std::string format_message(std::string_view language, std::string_view pattern, const std::vector<std::string>& args);

/// @brief Upper-case @p text: ASCII, Latin-1, Latin Extended-A, Greek and
///        Cyrillic letters (DESIGN 6.11 `"uppercase"`); other text unchanged.
std::string to_upper(std::string_view text);

/// @brief `"pt-BR"` -> `"pt"`; a code without a region unchanged.
std::string base_language(std::string_view language);

} // namespace bdg::genie::i18n
