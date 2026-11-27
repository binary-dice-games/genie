// MIT License © 2026 Binary Dice Games
/**
 * @file main.cpp
 * @brief genie app -- a genie::server and a genie::client in one process,
 *        connected through an in-memory bison RMI transport.
 *
 * Same layout as wish's own single-binary apps (examples/common/
 * example_app.cpp): main() owns the server half -- the renderer, the engine
 * state, the editor event pump -- and runs the client half
 * (app/demo_client.hpp), which uploads the demo content and builds the demo
 * scene and editor UI purely over RMI, until the window closes.
 */
#include "app/demo_client.hpp"
#include "src/config/config.hpp"
#include "src/imgui/genie_theme.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/render/sdl3_gl_renderer.hpp"
#include "src/render/sdl3_gpu_renderer.hpp"
#include "src/render/web_deferred_renderer.hpp"
#include "src/server/genie_server.hpp"

#include "src/rmi/transport/memory_transport.hpp"

#include <gflags/gflags.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

#include <atomic>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

#ifndef GENIE_RESOURCES_DIR
#define GENIE_RESOURCES_DIR "resources"
#endif

#ifndef GENIE_ASSET_PROCESSOR
#define GENIE_ASSET_PROCESSOR ""
#endif
#ifndef GENIE_ASSETS_DIR
#define GENIE_ASSETS_DIR ""
#endif

DEFINE_string(
    assets_dir,
    GENIE_ASSETS_DIR,
    "Source-asset directory (with .meta files) the editor rewrites and rebakes when a "
    "material is edited; empty edits the baked files directly");
DEFINE_string(title, "Genie", "Window title");
DEFINE_int32(width, 1280, "Initial window width in pixels");
DEFINE_int32(height, 720, "Initial window height in pixels");
DEFINE_int32(font_size, 16, "Font size in pixels");
// Global read-only runtime config (src/config/config.hpp): --width/--height
// above stay the effective defaults when this file doesn't set "video.width"/
// "video.height" (or doesn't exist at all, the common case).
DEFINE_string(config, "./genie.json", "Path to a JSON file of global runtime config parameters (e.g. { \"video\": { \"width\": 1920, \"height\": 1080 } })");
// sdl3_gpu/web_deferred/sdl3_gl are genie's own renderers
// (spec/01_core_architecture/DESIGN.md's "Architectural decisions" section) --
// wish's forward-only sdl3/web renderers are no longer offered here
// (spec/18_architecture_migration/PLAN.md step 2): genie targets its own
// deferred-rendering backends exclusively. sdl3_gl is a desktop-OpenGL
// alternative to sdl3_gpu for environments with no working Vulkan driver (e.g.
// WSL without a passthrough driver) but a working OpenGL stack.
#ifdef __EMSCRIPTEN__
// The browser build only has sdl3_gl (GLES 3.0 / WebGL2 profile, see
// spec/20_webassembly/DESIGN.md section 3).
DEFINE_string(renderer, "sdl3_gl", "Rendering backend: sdl3_gl (the only one in the browser build)");
#else
DEFINE_string(renderer, "sdl3_gpu", "Rendering backend: sdl3_gpu, sdl3_gl, or web_deferred (genie's own)");
#endif
// Separate from the RMI transport (in-memory here, so it has no address) --
// this is the web renderer's own HTTP/WebSocket endpoint (see wish's
// src/web/DESIGN.md), an unrelated concept.
DEFINE_bool(game, false, "Run as the player: only the in-game view (GameShell), no editor panels");
DEFINE_int32(web_port, 8080, "HTTP/WebSocket port for --renderer web_deferred");
DEFINE_string(web_bind, "127.0.0.1", "Bind address for --renderer web_deferred (localhost-only by default)");
// MCP server for AI agents (spec/22_mcp_server/DESIGN.md). Off unless a port is set.
DEFINE_int32(mcp_port, 0, "Port of the MCP server (http://<mcp_bind>:<port>/mcp); 0 = off. Config key mcp.port");
DEFINE_string(mcp_bind, "127.0.0.1", "Bind address of the MCP server (localhost-only by default)");
DEFINE_string(mcp_token, "", "If set, MCP clients must send 'Authorization: Bearer <token>'. Config key mcp.token");

namespace {

using bdg::bison::operator""_key;
namespace bison = bdg::bison;
namespace wish = bdg::wish;
namespace genie = bdg::genie;

// Selects the concrete renderer backend named by --renderer: throws if the
// requested backend wasn't compiled into this binary or the value is
// unrecognized. All three backends share the same render_fn_map construction
// parameter, so the Viewport hookup itself is identical across them.
// Per spec/18_architecture_migration/PLAN.md step 2, only genie's own
// sdl3_gpu/sdl3_gl/web_deferred (deferred-rendering) backends are offered --
// wish's forward-only sdl3/web renderers are no longer a supported runtime
// option.
std::unique_ptr<wish::renderer> make_renderer() {
  wish::render_fn_map render_fns{
      {"Viewport"_key.id, genie::render_viewport}, {"CurveEditor"_key.id, genie::render_curve_editor}};

  if (FLAGS_renderer == "sdl3_gpu") {
#ifdef GENIE_SDL3_GPU_ENABLED
    return std::make_unique<genie::sdl3_gpu_renderer>(
        FLAGS_title.c_str(), FLAGS_width, FLAGS_height, FLAGS_font_size, render_fns);
#else
    throw std::runtime_error(
        "--renderer=sdl3_gpu requested but this binary was built with GENIE_ENABLE_SDL3_GPU=OFF");
#endif
  }
  if (FLAGS_renderer == "web_deferred") {
#ifdef GENIE_WEB_DEFERRED_ENABLED
    return std::make_unique<genie::web_deferred_renderer>(FLAGS_web_bind, FLAGS_web_port, FLAGS_font_size, render_fns);
#else
    throw std::runtime_error(
        "--renderer=web_deferred requested but this binary was built with GENIE_ENABLE_WEB_DEFERRED=OFF");
#endif
  }
  if (FLAGS_renderer == "sdl3_gl") {
#ifdef GENIE_SDL3_GL_ENABLED
    return std::make_unique<genie::sdl3_gl_renderer>(
        FLAGS_title.c_str(), FLAGS_width, FLAGS_height, FLAGS_font_size, render_fns);
#else
    throw std::runtime_error(
        "--renderer=sdl3_gl requested but this binary was built with GENIE_ENABLE_SDL3_GL=OFF");
#endif
  }
  throw std::runtime_error(
      "unknown --renderer value '" + FLAGS_renderer + "' (expected sdl3_gpu, sdl3_gl, or web_deferred)");
}

#ifdef __EMSCRIPTEN__
// ── Browser build (spec/20_webassembly/DESIGN.md section 2) ──
//
// WebGL only works on the browser main thread, which must return to the
// browser after every frame, so the server's render loop is driven from
// emscripten_set_main_loop() instead of its own thread, and the client --
// whose RMI calls block -- runs on a pthread. main() returns right after
// starting the loop, so everything the loop needs lives here, on the heap.
struct browser_app {
  bison::rmi::transport::memory_server_transport transport;
  std::unique_ptr<genie::server> server;
  std::thread client_thread;
  std::atomic<bool> client_done{false};
  std::atomic<int> rc{0};
};

void browser_frame(void* arg) {
  auto* app = static_cast<browser_app*>(arg);
  bool running = false;
  try {
    running = app->server->run_frame();
  } catch (const std::exception& e) {
    std::cerr << "[genie] render error: " << e.what() << "\n";
  }
  if (running && !app->client_done.load())
    return;
  // Quit (window closed or the client gave up): stop on this thread, the
  // renderer's, then let the client thread finish.
  emscripten_cancel_main_loop();
  app->server->stop();
  if (app->client_thread.joinable())
    app->client_thread.join();
  std::cout << "[genie] exited (" << app->rc.load() << ")" << std::endl;
}

int run_in_browser() {
  auto* app = new browser_app; // lives for the rest of the page
  app->server = std::make_unique<genie::server>(app->transport, make_renderer());
  genie::register_genie_theme();
  app->server->set_default_theme(genie::kGenieThemeName);
  app->server->set_external_render_loop(true);
  app->server->start(); // RMI accept loop + editor event pump; no render thread

  app->client_thread = std::thread([app] {
    try {
      genie::app::demo_client client{
          app->transport.connect(), GENIE_RESOURCES_DIR, [app] {
            return app->server->should_quit();
          }};
      client.set_game_mode(FLAGS_game);
      client.run();
    } catch (const std::exception& e) {
      std::cerr << "[genie] error: " << e.what() << "\n";
      app->rc.store(1);
    }
    app->client_done.store(true);
  });

  // fps 0: paced by requestAnimationFrame. simulate_infinite_loop false:
  // main() returns (EXIT_RUNTIME is off, so the runtime keeps running).
  emscripten_set_main_loop_arg(browser_frame, app, 0, false);
  return 0;
}
#endif

} // namespace

int main(int argc, char** argv) {
  gflags::ParseCommandLineFlags(&argc, &argv, true);

  // Loaded before any other thread starts (see config.hpp's threading
  // contract). A "video.width"/"video.height" config value overrides
  // --width/--height's own default, but an explicit --width/--height on the
  // command line still wins over both (gflags has already parsed argv by
  // this point, so is_default tells the two cases apart).
  genie::config::load(FLAGS_config);
  if (gflags::GetCommandLineFlagInfoOrDie("width").is_default)
    FLAGS_width = genie::config::get_as<int32_t>("video.width", FLAGS_width);
  if (gflags::GetCommandLineFlagInfoOrDie("height").is_default)
    FLAGS_height = genie::config::get_as<int32_t>("video.height", FLAGS_height);

#ifdef __EMSCRIPTEN__
  return run_in_browser();
#endif

  if (FLAGS_renderer == "web_deferred")
    std::cout << "[genie] open http://" << FLAGS_web_bind << ':' << FLAGS_web_port << " in a browser\n"
              << std::flush;

  // ── Server half: renderer + engine state ──
  bison::rmi::transport::memory_server_transport transport;
  genie::server server{transport, make_renderer()};
  server.set_assets_dir(FLAGS_assets_dir, GENIE_ASSET_PROCESSOR);
  // The editor's dark theme (spec/21_editor_ux/DESIGN.md section 10).
  genie::register_genie_theme();
  server.set_default_theme(genie::kGenieThemeName);
  server.start(); // render thread + RMI accept loop + editor event pump

  // Optional MCP server: lets an AI agent inspect and edit the editor.
  {
    genie::mcp::mcp_config mcp_cfg;
    mcp_cfg.port = gflags::GetCommandLineFlagInfoOrDie("mcp_port").is_default
                       ? genie::config::get_as<int32_t>("mcp.port", FLAGS_mcp_port)
                       : FLAGS_mcp_port;
    mcp_cfg.bind = FLAGS_mcp_bind;
    mcp_cfg.token = FLAGS_mcp_token.empty() ? genie::config::get_as<std::string>("mcp.token", std::string{})
                                            : FLAGS_mcp_token;
    mcp_cfg.allow_play_edits = genie::config::get_as<bool>("mcp.allow_play_edits", false);
    if (mcp_cfg.port != 0) {
      try {
        server.start_mcp(mcp_cfg);
        std::cout << "[genie] MCP server at http://" << mcp_cfg.bind << ':' << server.mcp()->port() << "/mcp\n"
                  << std::flush;
      } catch (const std::exception& e) {
        std::cerr << "[genie] MCP server not started: " << e.what() << "\n";
      }
    }
  }

  // ── Client half: application logic, over the in-memory transport ──
  // run() connects, builds the demo in on_session(), and returns once the
  // window is closed.
  int rc = 0;
  try {
    genie::app::demo_client client{
        transport.connect(), GENIE_RESOURCES_DIR, [&server] {
          return server.should_quit();
        }};
    client.set_game_mode(FLAGS_game);
    client.run();
  } catch (const std::exception& e) {
    std::cerr << "[genie] error: " << e.what() << "\n";
    rc = 1;
  }

  server.stop();
  return rc;
}
