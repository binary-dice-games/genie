// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/baked/baked_prefab.hpp"
#include "src/baked/document_text.hpp"

#include <algorithm>

using namespace bdg::genie::baked;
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

TEST(DocumentText, IntRunsTakeOneLine) {
  const json doc{{"chunks", {{{"$ints", "0 -2 5*256"}}, {{"$ints", "1 -2 0*256"}}}}};
  EXPECT_EQ(document_text(doc), R"({
  "chunks": [
    {"$ints": "0 -2 5*256"},
    {"$ints": "1 -2 0*256"}
  ]
}
)");
}

TEST(IntRuns, RoundTripAndRejectOtherText) {
  const std::vector<int32_t> values{-2147483647 - 1, 0, 0, 0, 5, 2147483647};
  EXPECT_EQ(int_runs_text(values), "-2147483648 0*3 5 2147483647");
  EXPECT_EQ(int_runs_from_text(int_runs_text(values)), values);
  EXPECT_TRUE(int_runs_from_text("").empty());
  for (const char* bad : {" 1", "1 ", "1  2", "1*", "1*0", "a", "1,2", "3000000000", "0*4000000000", "0*20000000"})
    EXPECT_THROW(int_runs_from_text(bad), std::runtime_error) << bad;
}

TEST(IntRuns, BakeAsTheNumbersTheyStandFor) {
  const auto prefab = [](const json& ints) {
    return json{{"genie_prefab", 1}, {"root", {{"class", "Object"}, {"fields", {{"tiles", {{"$ints", ints}}}}}}}};
  };
  EXPECT_EQ(encode_prefab(prefab("4 0*3")), encode_prefab(prefab({4, 0, 0, 0})));
  EXPECT_THROW(encode_prefab(prefab("4 x")), std::runtime_error);
}

TEST(IntRuns, LongArraysAreReadBackAsRuns) {
  const auto tiles = [](const json& ints) {
    const json doc{{"genie_prefab", 1}, {"root", {{"class", "Object"}, {"fields", {{"tiles", {{"$ints", ints}}}}}}}};
    const auto bytes = encode_prefab(doc);
    return decode_prefab(bytes.data(), bytes.size())["root"]["fields"]["tiles"]["$ints"];
  };
  EXPECT_EQ(tiles(json(std::vector<int>(256, 7))), "7*256");
  EXPECT_EQ(tiles("7*3"), json({7, 7, 7}));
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
