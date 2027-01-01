// MIT License © 2026 Binary Dice Games
// Tests for genie::output_pacer (spec/10_audio/DESIGN.md, "Browser build").
// The output itself needs a browser: tests/wasm/audio_test.cjs.
#include <gtest/gtest.h>

#include "src/audio/browser_output.hpp"

namespace genie = bdg::genie;

TEST(OutputPacerTest, MixesFiftyMillisecondsAhead) {
  genie::output_pacer pacer(48000);
  EXPECT_EQ(pacer.due(0, 0, 0), 2400u);
  EXPECT_EQ(pacer.due(2400, 0, 0), 0u);
  EXPECT_EQ(pacer.due(2400, 128, 0), 128u);
  EXPECT_EQ(pacer.due(100, 0xFFFFFFFFu - 99, 0), 2200u); // across the wrap: 200 ahead
}

TEST(OutputPacerTest, MixesFurtherAheadAfterAMissUpToALimit) {
  genie::output_pacer pacer(48000);
  EXPECT_EQ(pacer.due(0, 0, 1), 3600u);
  EXPECT_EQ(pacer.due(0, 0, 1), 3600u); // the same miss counts once
  for (std::uint32_t missed = 2; missed < 50; ++missed)
    pacer.due(0, 0, missed);
  EXPECT_EQ(pacer.due(0, 0, 50), 9600u);
}

TEST(BrowserOutputTest, IsNullOutsideTheBrowser) {
  EXPECT_EQ(genie::browser_output::open(), nullptr);
}
