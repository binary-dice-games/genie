// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/i18n/i18n_text.hpp"

namespace i18n = bdg::genie::i18n;

// ── .lang files ──────────────────────────────────────────────────────────────

TEST(LangEntries, KeepsOrderAndUsesWishValueParsing) {
  std::vector<std::string> dups;
  auto entries = i18n::parse_lang_entries(
      "# comment\n; also\nB = second = with equals\r\nA = a\\nb\n\nbad line\n = no key\nB = again\n", &dups);
  ASSERT_EQ(entries.size(), 2u);
  EXPECT_EQ(entries[0].first, "B");
  EXPECT_EQ(entries[0].second, "again"); // wish: a later duplicate wins
  EXPECT_EQ(entries[1].second, "a\nb");
  ASSERT_EQ(dups.size(), 1u);
  EXPECT_EQ(dups[0], "B");
}

TEST(LangEntries, FindsPlaceholders) {
  EXPECT_EQ(i18n::placeholders("{0} of {1:n} {x} {2"), (std::set<int>{0, 1}));
}

// ── Plurals ──────────────────────────────────────────────────────────────────

TEST(Plurals, EnglishAndFrench) {
  EXPECT_STREQ(i18n::plural_category("en", 1), "one");
  EXPECT_STREQ(i18n::plural_category("en", 0), "other");
  EXPECT_STREQ(i18n::plural_category("fr", 0), "one");
  EXPECT_STREQ(i18n::plural_category("pt-BR", 1), "one");
  EXPECT_STREQ(i18n::plural_category("xx", 2), "other"); // unknown: English rule
}

TEST(Plurals, SlavicAndArabic) {
  EXPECT_STREQ(i18n::plural_category("pl", 1), "one");
  EXPECT_STREQ(i18n::plural_category("pl", 3), "few");
  EXPECT_STREQ(i18n::plural_category("pl", 13), "many");
  EXPECT_STREQ(i18n::plural_category("pl", 22), "few");
  EXPECT_STREQ(i18n::plural_category("ru", 21), "one");
  EXPECT_STREQ(i18n::plural_category("ru", 11), "many");
  EXPECT_STREQ(i18n::plural_category("ar", 0), "zero");
  EXPECT_STREQ(i18n::plural_category("ar", 2), "two");
  EXPECT_STREQ(i18n::plural_category("ar", 105), "few");
  EXPECT_STREQ(i18n::plural_category("ar", 111), "many");
  EXPECT_STREQ(i18n::plural_category("ja", 1), "other");
  EXPECT_EQ(i18n::plural_categories("ja"), (std::vector<std::string>{"other"}));
  EXPECT_EQ(i18n::plural_categories("ru").back(), "other");
}

// ── Pseudo-localization ──────────────────────────────────────────────────────

TEST(Pseudo, AccentsPadsAndKeepsPlaceholders) {
  const std::string p = i18n::pseudo_localize("Play {0}");
  EXPECT_EQ(p.front(), '[');
  EXPECT_EQ(p.back(), ']');
  EXPECT_NE(p.find("{0}"), std::string::npos);
  EXPECT_EQ(p.find("Play"), std::string::npos);
  EXPECT_NE(p.find("Ƥ"), std::string::npos); // P -> Ƥ
  EXPECT_NE(p.find("!!"), std::string::npos);
}

// ── Numbers and messages ─────────────────────────────────────────────────────

TEST(Numbers, GroupsAndSeparatorsPerLanguage) {
  EXPECT_EQ(i18n::format_number("en", 1234567.5, 1), "1,234,567.5");
  EXPECT_EQ(i18n::format_number("de", 1234.25, 2), "1.234,25");
  EXPECT_EQ(i18n::format_number("es", 1234, 0), "1234"); // minimum grouping 2
  EXPECT_EQ(i18n::format_number("es", 12345, 0), "12.345");
  EXPECT_EQ(i18n::format_number("en", -3, 0), "-3");
  EXPECT_EQ(i18n::format_percent("en", 0.5), "50%");
  EXPECT_EQ(i18n::format_percent("fr", 0.25), "25 %");
}

TEST(Messages, FormatsLocaleNumbersThenWishPlaceholders) {
  EXPECT_EQ(i18n::format_message("de", "{0} / {1:n} ({2:p})", {"x", "1500.5", "0.75"}), "x / 1.500,5 (75 %)");
  EXPECT_EQ(i18n::format_message("en", "{0:n}", {"abc"}), "abc");
  EXPECT_EQ(i18n::format_message("en", "{3:n}", {}), "{3:n}");
}

TEST(Text, UppercaseAndBaseLanguage) {
  EXPECT_EQ(i18n::to_upper("mañana ж"), "MAÑANA Ж");
  EXPECT_EQ(i18n::base_language("pt-BR"), "pt");
  EXPECT_EQ(i18n::base_language("es"), "es");
}
