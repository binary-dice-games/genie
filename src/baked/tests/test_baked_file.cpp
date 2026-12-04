// MIT License © 2026 Binary Dice Games
/// @file test_baked_file.cpp
/// @brief The baked container (spec/40_binary_baked_assets step 1).
#include "src/baked/baked_file.hpp"
#include "src/baked/baked_tree.hpp"

#include <gtest/gtest.h>

using namespace bdg;
using namespace bdg::genie;

namespace {

constexpr baked::format kFmt{{'T', 'E', 'S', 'T'}, 3, "test"};

bison::dynamic_ptr sample() {
  auto root = baked::node();
  (*root)[bison::key_t{"name"}] = std::string{"hello"};
  (*root)[bison::key_t{"value"}] = 1.5f;
  (*root)[bison::key_t{"items"}] = baked::make_string_list({"a", "b", "c"});
  return root;
}

} // namespace

// ── Round trip ───────────────────────────────────────────────────────────────

TEST(BakedFile, RoundTripKeepsFields) {
  const auto bytes = baked::write(kFmt, *sample());
  ASSERT_GT(bytes.size(), baked::kHeaderBytes);
  EXPECT_TRUE(baked::has_magic(kFmt, bytes.data(), bytes.size()));
  const auto root = baked::read(kFmt, bytes.data(), bytes.size());
  EXPECT_EQ(baked::get<std::string>(root, "name"), "hello");
  EXPECT_FLOAT_EQ(baked::get<float>(root, "value"), 1.5f);
  EXPECT_EQ(baked::read_string_list(root, "items"), (std::vector<std::string>{"a", "b", "c"}));
}

TEST(BakedFile, HeaderLayoutIsMagicVersionSize) {
  const auto bytes = baked::write(kFmt, *sample());
  EXPECT_EQ(std::string(bytes.begin(), bytes.begin() + 4), "TEST");
  EXPECT_EQ(bytes[4], 3);
  EXPECT_EQ(bytes[5] | bytes[6] | bytes[7], 0);
  const uint32_t size = bytes[8] | (bytes[9] << 8) | (bytes[10] << 16) | (bytes[11] << 24);
  EXPECT_EQ(size, bytes.size() - baked::kHeaderBytes);
}

TEST(BakedFile, DeterministicBytes) {
  EXPECT_EQ(baked::write(kFmt, *sample()), baked::write(kFmt, *sample()));
}

// ── Rejection ────────────────────────────────────────────────────────────────

TEST(BakedFile, RejectsWrongMagic) {
  auto bytes = baked::write(kFmt, *sample());
  bytes[0] = 'X';
  EXPECT_THROW(baked::read(kFmt, bytes.data(), bytes.size()), baked::baked_error);
}

TEST(BakedFile, RejectsWrongVersion) {
  auto bytes = baked::write(kFmt, *sample());
  bytes[4] = 9;
  try {
    baked::read(kFmt, bytes.data(), bytes.size());
    FAIL() << "accepted a wrong version";
  } catch (const baked::baked_error& e) {
    EXPECT_NE(std::string{e.what()}.find("rebuild the assets"), std::string::npos);
  }
}

TEST(BakedFile, RejectsTruncationAndShortFiles) {
  const auto bytes = baked::write(kFmt, *sample());
  EXPECT_THROW(baked::read(kFmt, bytes.data(), bytes.size() - 1), baked::baked_error);
  EXPECT_THROW(baked::read(kFmt, bytes.data(), 3), baked::baked_error);
  EXPECT_THROW(baked::read(kFmt, nullptr, 0), baked::baked_error);
}

TEST(BakedFile, RejectsJsonText) {
  const std::string json = "{\"image\": \"a.png\"}";
  EXPECT_THROW(
      baked::read(kFmt, reinterpret_cast<const uint8_t*>(json.data()), json.size()), baked::baked_error);
}

TEST(BakedFile, CorruptPayloadIsRejectedNotCrashed) {
  auto bytes = baked::write(kFmt, *sample());
  // Garble every payload byte in turn; each read either succeeds or throws a
  // baked_error, never crashes.
  for (size_t i = baked::kHeaderBytes; i < bytes.size(); ++i) {
    auto copy = bytes;
    copy[i] = static_cast<uint8_t>(copy[i] ^ 0xA5);
    try {
      (void)baked::read(kFmt, copy.data(), copy.size());
    } catch (const baked::baked_error&) {
    }
  }
}

TEST(BakedFile, DecodeWrapsTreeErrors) {
  const auto bytes = baked::write(kFmt, *sample());
  EXPECT_THROW(
      baked::decode(kFmt, bytes.data(), bytes.size(), [](const bison::dynamic& r) { return baked::get<int32_t>(r, "name"); }),
      baked::baked_error);
  EXPECT_THROW(
      baked::decode(kFmt, bytes.data(), bytes.size(), [](const bison::dynamic& r) { return baked::get<float>(r, "missing"); }),
      baked::baked_error);
}
