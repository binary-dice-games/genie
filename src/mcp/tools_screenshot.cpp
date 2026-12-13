// MIT License © 2026 Binary Dice Games
/// @file tools_screenshot.cpp
/// @brief The `get_screenshot` tool: a PNG of the editor window, or of the
///        Scene or Game view alone (spec/22_mcp_server/DESIGN.md section 5.2).
#include "src/mcp/tool_registry.hpp"

#include "src/mcp/tool_helpers.hpp"
#include "src/render/png_encode.hpp"
#include "src/scene/field_codec.hpp"
#include "src/server/genie_context.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

namespace bdg::genie::mcp {

namespace {

constexpr auto kFrameTimeout = std::chrono::seconds{10};

struct pixel_rect {
  uint32_t x = 0, y = 0, width = 0, height = 0;
};

pixel_rect to_pixels(const view_region& region, const frame_capture& frame) {
  const auto snap = [](float fraction, uint32_t size) {
    return static_cast<uint32_t>(std::clamp<long>(std::lround(fraction * static_cast<float>(size)), 0L, size));
  };
  const uint32_t x0 = snap(region.window[0], frame.width), y0 = snap(region.window[1], frame.height);
  const uint32_t x1 = snap(region.window[2], frame.width), y1 = snap(region.window[3], frame.height);
  return {x0, y0, x1 > x0 ? x1 - x0 : 0, y1 > y0 ? y1 - y0 : 0};
}

/// @brief @p area of @p frame scaled to @p width x @p height, each pixel the
///        average of those it covers.
std::vector<uint8_t> resample(const frame_capture& frame, const pixel_rect& area, uint32_t width, uint32_t height) {
  std::vector<uint8_t> out(static_cast<size_t>(width) * height * 4);
  for (uint32_t y = 0; y < height; ++y) {
    const uint32_t sy0 = area.y + y * area.height / height;
    const uint32_t sy1 = std::max(sy0 + 1, area.y + (y + 1) * area.height / height);
    for (uint32_t x = 0; x < width; ++x) {
      const uint32_t sx0 = area.x + x * area.width / width;
      const uint32_t sx1 = std::max(sx0 + 1, area.x + (x + 1) * area.width / width);
      uint32_t sum[4] = {};
      for (uint32_t sy = sy0; sy < sy1; ++sy)
        for (uint32_t sx = sx0; sx < sx1; ++sx)
          for (int c = 0; c < 4; ++c)
            sum[c] += frame.rgba[(static_cast<size_t>(sy) * frame.width + sx) * 4 + c];
      const uint32_t n = (sy1 - sy0) * (sx1 - sx0);
      for (int c = 0; c < 4; ++c)
        out[(static_cast<size_t>(y) * width + x) * 4 + c] = static_cast<uint8_t>((sum[c] + n / 2) / n);
    }
  }
  return out;
}

json world_json(const view_region& r) {
  return {{"min", json::array({r.world[0], r.world[1]})}, {"max", json::array({r.world[2], r.world[3]})}};
}

json take_screenshot(const screen_capture_hooks& hooks, const std::string& target, uint32_t max_size, int delay_ms) {
  // Give the editor time to show the latest changes: panels refresh on the
  // event pump and images decode in the background.
  hooks.request_render();
  std::this_thread::sleep_for(std::chrono::milliseconds{delay_ms});
  auto future = hooks.capture();
  hooks.request_render();
  if (future.wait_for(kFrameTimeout) != std::future_status::ready)
    throw tool_error("wrong_state", "the editor did not draw a frame", "is its window minimized?");
  const frame_capture frame = future.get();
  if (frame.rgba.empty() || frame.width == 0 || frame.height == 0)
    throw tool_error("internal", "the frame could not be read back");

  pixel_rect area{0, 0, frame.width, frame.height};
  const std::optional<view_region>* view = nullptr;
  if (target != "editor") {
    view = target == "scene" ? &frame.scene : &frame.game;
    if (!*view)
      throw tool_error("not_found", "the " + std::string(target == "scene" ? "Scene" : "Game") + " view is not visible",
          target == "scene" ? "another tab may be in front of it: show_panel {panel: \"scene\"}"
                            : "bring its tab forward with show_panel {panel: \"game\"}");
    area = to_pixels(**view, frame);
    if (area.width == 0 || area.height == 0)
      throw tool_error("not_found", "that view has no visible area");
  }

  const float scale = std::min(1.0f, static_cast<float>(max_size) / static_cast<float>(std::max(area.width, area.height)));
  const auto width = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(area.width * scale)));
  const auto height = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(area.height * scale)));
  const auto pixels = resample(frame, area, width, height);
  const auto png = encode_png_rgba(
      pixels.data(), static_cast<int>(width), static_cast<int>(height), static_cast<int>(width * 4));
  if (png.empty())
    throw tool_error("internal", "PNG encoding failed");

  json out = {{"target", target}, {"width", width}, {"height", height}, {"scale", scale}};
  if (view) {
    out["world_visible"] = world_json(**view);
  } else {
    // Where the views are in this image, and what part of the world they show.
    json views = json::object();
    for (const auto& [name, region] : {std::pair{"scene", &frame.scene}, std::pair{"game", &frame.game}}) {
      if (!*region)
        continue;
      const pixel_rect r = to_pixels(**region, frame);
      views[name] = {{"rect", json::array({std::lround(r.x * scale), std::lround(r.y * scale),
                         std::lround(r.width * scale), std::lround(r.height * scale)})},
          {"world_visible", world_json(**region)}};
    }
    out["views"] = std::move(views);
  }
  out["__image_png_base64"] = base64_encode(bison::buffer(png.begin(), png.end()));
  return out;
}

json get_screenshot(tool_context& tc, const json& a) {
  const std::string target = a.value("target", std::string{"editor"});
  if (target != "editor" && target != "scene" && target != "game")
    throw tool_error("invalid_argument", "'target' must be editor, scene or game");
  const int64_t max_size = a.value("max_size", int64_t{1600});
  if (max_size < 64 || max_size > 4096)
    throw tool_error("out_of_range", "'max_size' must be between 64 and 4096");
  const int64_t delay_ms = a.value("delay_ms", int64_t{150});
  if (delay_ms < 0 || delay_ms > 5000)
    throw tool_error("out_of_range", "'delay_ms' must be between 0 and 5000");
  const screen_capture_hooks hooks = tc.ctx.screen_capture;
  if (!hooks.capture || !hooks.request_render)
    throw tool_error("not_supported", "this session has no window to capture");
  tc.after_unlock = [hooks, target, max_size, delay_ms] {
    return take_screenshot(hooks, target, static_cast<uint32_t>(max_size), static_cast<int>(delay_ms));
  };
  return json::object();
}

} // namespace

void register_screenshot_tools(tool_registry& reg) {
  tool_def d;
  d.name = "get_screenshot";
  d.description =
      "A PNG of what the editor shows right now, to check your work. target \"editor\" (default) is the whole "
      "window with every panel, and reports where the Scene and Game views are in the image; \"scene\" is the "
      "Scene view alone; \"game\" the Game view. A view must be in front: see show_panel. For a view, "
      "world_visible is the world rectangle the image covers (y down), so image pixels map to world positions.";
  d.input_schema = {
      {"type", "object"},
      {"properties",
       {{"target", {{"type", "string"}, {"enum", json::array({"editor", "scene", "game"})}}},
        {"max_size", {{"type", "integer"}, {"description", "Longest side of the image in pixels (default 1600)."}}},
        {"delay_ms",
         {{"type", "integer"}, {"description", "Wait before capturing, e.g. for assets to load (default 150)."}}}}}};
  d.kind = tool_kind::query;
  d.waits = true;
  d.fn = get_screenshot;
  reg.add(std::move(d));
}

} // namespace bdg::genie::mcp
