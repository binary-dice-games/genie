// MIT License © 2026 Binary Dice Games
/**
 * @file main.cpp
 * @brief genie app -- genie's equivalent of the wish app, running in
 *        standalone mode: server and client fused into one process, with no
 *        transport between them.
 */
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/standalone/genie_standalone.hpp"

#include <sdl/sdl3_renderer.hpp>

#include "src/bison/bison_object.hpp"

#include <gflags/gflags.h>

#include <chrono>
#include <iostream>
#include <thread>

DEFINE_string(title, "Genie", "Window title");
DEFINE_int32(width, 1280, "Initial window width in pixels");
DEFINE_int32(height, 720, "Initial window height in pixels");
DEFINE_int32(font_size, 16, "Font size in pixels");

int main(int argc, char** argv) {
  gflags::ParseCommandLineFlags(&argc, &argv, true);

  using bdg::bison::operator""_key;
  auto renderer = std::make_unique<bdg::wish::sdl3_renderer>(FLAGS_title.c_str(), FLAGS_width, FLAGS_height,
      FLAGS_font_size, bdg::wish::render_fn_map{{"Viewport"_key.id, bdg::genie::render_viewport}});

  bdg::genie::standalone game{std::move(renderer)};
  game.start();

  while (!game.should_quit()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
  }

  game.stop();
  return 0;
}
