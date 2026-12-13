// MIT License © 2026 Binary Dice Games
/**
 * @file frame_capture.hpp
 * @brief Reading back a finished frame of the window, and where the Scene and
 *        Game views are in it (spec/07_rendering/DESIGN.md, "Frame capture").
 *        Used by the MCP `get_screenshot` tool and by automation screenshots.
 */
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <future>
#include <optional>
#include <vector>

namespace bdg::genie {

/// @brief A view whose place in the window a capture reports.
enum class captured_view : uint8_t { scene, game };

/// @brief Where one view was drawn in a frame.
struct view_region {
  /// x0, y0, x1, y1 as fractions (0..1) of the window, top-left origin.
  std::array<float, 4> window{};
  /// The world rectangle it shows: min x, min y, max x, max y.
  std::array<float, 4> world{};
};

/// @brief One frame of the whole window.
struct frame_capture {
  uint32_t width = 0;
  uint32_t height = 0;
  /// Tightly packed RGBA8888, top row first; empty when the readback failed.
  std::vector<uint8_t> rgba;
  /// Empty when that view was not drawn in this frame.
  std::optional<view_region> scene;
  std::optional<view_region> game;
};

/// @brief Receives a captured frame, on the render thread.
using frame_capture_fn = std::function<void(const frame_capture&)>;

/// @brief How a session reaches its server's window (set by `genie::server`).
///        Empty functions mean there is no window to capture. Both take the
///        render loop to complete, so never wait on them while holding a
///        session lock.
struct screen_capture_hooks {
  /// @brief Capture the next frame the window draws.
  std::function<std::future<frame_capture>()> capture;
  /// @brief Make an idle window draw a few frames.
  std::function<void()> request_render;
};

} // namespace bdg::genie
