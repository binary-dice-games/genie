// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/metadata/tags.hpp"

using namespace bdg::genie::metadata;

TEST(TagsTest, NormalizesCaseWhitespaceAndCharset) {
  EXPECT_EQ(*normalize_tag("  Theme: Pirate Coast "), "theme:-pirate-coast");
  EXPECT_EQ(*normalize_tag("Bad!Char"), "badchar");
  EXPECT_EQ(*normalize_tag("a/b_c-d"), "a/b_c-d");
  EXPECT_FALSE(normalize_tag("   ").has_value());
  EXPECT_FALSE(normalize_tag("!!!").has_value());
}

TEST(TagsTest, DeduplicatesKeepsOrderAndCaps) {
  EXPECT_EQ(normalize_tags({"B", "a", "b", "", "A"}), (std::vector<std::string>{"b", "a"}));
  std::vector<std::string> many;
  for (int i = 0; i < 40; ++i)
    many.push_back("t" + std::to_string(i));
  EXPECT_EQ(normalize_tags(many).size(), kMaxTags);
  EXPECT_THROW(normalize_tags(many, true), std::invalid_argument);
}

TEST(TagsTest, StrictRejectsOffendersByName) {
  try {
    normalize_tags({"ok", "!!!"}, true);
    FAIL();
  } catch (const std::invalid_argument& e) {
    EXPECT_NE(std::string{e.what()}.find("!!!"), std::string::npos);
  }
  EXPECT_THROW(normalize_tags({std::string(60, 'a')}, true), std::invalid_argument);
  EXPECT_EQ(normalize_tags({std::string(60, 'a')})[0].size(), kMaxTagLength);
}

TEST(TagsTest, SplitJoinAndPrefixMatching) {
  EXPECT_EQ(split_tags(" Biome:Forest, magic ,, magic"), (std::vector<std::string>{"biome:forest", "magic"}));
  EXPECT_EQ(join_tags({"a", "b"}), "a, b");
  EXPECT_TRUE(tag_matches("theme:pirate", "theme:*"));
  EXPECT_TRUE(tag_matches("theme:pirate", "theme:pirate"));
  EXPECT_FALSE(tag_matches("kind:tileset", "theme:*"));
}
