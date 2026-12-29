// MIT License © 2026 Binary Dice Games
/**
 * @file cursor_toolchain.hpp
 * @brief genie::toolchains::cursor_toolchain -- bakes the images of a mouse
 *        cursor into the binary `.cursor` that `cursor_asset` loads
 *        (spec/12_input/DESIGN.md "Mouse cursors").
 */
#pragma once

#include "src/toolchains/toolchain.hpp"
#include "src/toolchains/toolchain_registry.hpp"

namespace bdg::genie::toolchains {

/**
 * Registered under `"cursor"`. Expects one `"images"` source role: a PNG, or
 * a folder of PNGs of one size, which are the frames of an animation in the
 * order of their names (`wait_01.png`, `wait_02.png`...). Reads off the
 * `.meta`:
 *  - `"hotspot_px"`: `[x, y]`, the pixel of the image that points (default
 *    the top left one).
 *  - `"scale"`: 1 to 8, enlarges pixel art without smoothing (default 1).
 *  - `"frame_rate"` (default 8) and `"loop"` (default true), as for an
 *    animated sprite.
 *
 * Writes `<output_name>.cursor`; its thumbnail is the first frame.
 */
class cursor_toolchain : public toolchain {
 public:
  std::string name() const override {
    return "cursor";
  }

  uint32_t output_version() const override {
    return 1;
  }

  bool process(
      const toolchain_input& input,
      std::vector<std::filesystem::path>& outputs,
      std::string& error) const override;

  bool make_thumbnail(const toolchain_input& input, thumbnail_image& out) const override;
};

/// @brief Registers a `cursor_toolchain` into @p registry.
void register_cursor_toolchain(toolchain_registry& registry);

} // namespace bdg::genie::toolchains
