// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/baked/document_text.hpp"

#include <algorithm>

using bdg::genie::baked::document_text;
using nlohmann::json;

TEST(DocumentText, NumberArraysTakeOneLine) {
  const json doc{{"name", "A \"quoted\" name"}, {"position", {1.5, -2, 0.0}}, {"visible", true}};
  EXPECT_EQ(document_text(doc), R"({
  "name": "A \"quoted\" name",
  "position": [1.5, -2, 0.0],
  "visible": true
}
)");
}

TEST(DocumentText, OtherArraysTakeOneLinePerEntry) {
  const json doc{{"empty", json::array()}, {"fields", json::object()}, {"names", {"a", "b"}}, {"rows", {{1, 2}, {3}}}};
  EXPECT_EQ(document_text(doc), R"({
  "empty": [],
  "fields": {},
  "names": [
    "a",
    "b"
  ],
  "rows": [
    [1, 2],
    [3]
  ]
}
)");
}

TEST(DocumentText, LongArraysTakeSixteenNumbersPerLine) {
  json tiles = json::array();
  for (int i = 0; i < 258; ++i)
    tiles.push_back(i);
  const std::string text = document_text(json{{"chunk", tiles}});
  EXPECT_EQ(std::count(text.begin(), text.end(), '\n'), 2 + 17 + 2);
  EXPECT_NE(text.find("\n    16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,\n"), std::string::npos);
  EXPECT_EQ(json::parse(text)["chunk"], tiles);
}
