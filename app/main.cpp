// MIT License © 2026 Binary Dice Games
/**
 * @file main.cpp
 * @brief The `genie` application: opens a project and runs it in the
 *        editor workspace or the player (spec/26_genie_app_and_demos/DESIGN.md
 *        section 3).
 *
 * Same layout as wish's own single-binary apps: main() owns the server half
 * -- renderer, engine state on the project's files, editor event pump --
 * and runs the client half (app/app_client.hpp), which opens the scene and
 * the shell purely over RMI, until the window closes. The app has no
 * content of its own.
 */
#include "app/app_client.hpp"
#include "app/app_options.hpp"
#include "app/install_layout.hpp"
#include "src/config/config.hpp"
#include "src/extensions/install_extensions.hpp"
#include "src/imgui/genie_theme.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/ui_scale.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/imgui/asset_preview.hpp"
#include "src/imgui/media_preview.hpp"
#include "src/imgui/sprite_pivot_editor.hpp"
#include "src/imgui/string_table_editor.hpp"
#include "src/imgui/atlas_coverage_map.hpp"
#include "src/imgui/tileset_editor.hpp"
#include "src/imgui/world_view.hpp"
#include "src/imgui/timeline_renderer.hpp"
#include "src/imgui/memory_bar.hpp"
#endif // GENIE_PLAYER_ONLY
#include "src/persistence/save_directory.hpp"
#include "src/platform/platform.hpp"
#include "src/render/sdl3_gl_renderer.hpp"
#include "src/render/sdl3_gpu_renderer.hpp"
#include "src/render/texture_streamer.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/packaging/package_builder.hpp"
#endif // GENIE_PLAYER_ONLY
#include "src/packaging/package_catalog.hpp"
#include "src/packaging/package_fetcher.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/genie_server.hpp"
#include "src/server/package_manager.hpp"
#include "src/server/project.hpp"
#include "src/sketch/sketch_symbols.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/server/new_project.hpp"
#endif

#include "src/rmi/transport/memory_transport.hpp"
#if GENIE_ENABLE_SCRIPT_DEBUGGER
#include "src/script_debug/script_debug_service.hpp"

#include <SDL3/SDL_events.h>
#endif // GENIE_ENABLE_SCRIPT_DEBUGGER

#include <gflags/gflags.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_misc.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

#ifdef _MSC_VER
#include <crtdbg.h>

#include <csignal>
#endif

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <optional>
#include <chrono>
#include <cstdio>
#include <exception>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifndef GENIE_DEFAULT_PROJECT
#define GENIE_DEFAULT_PROJECT ""
#endif
#ifndef GENIE_ASSET_PROCESSOR
#define GENIE_ASSET_PROCESSOR ""
#endif
#ifndef GENIE_VERSION_STRING
#define GENIE_VERSION_STRING "0.0"
#endif

namespace {

using bdg::bison::operator""_key;
namespace bison = bdg::bison;
namespace wish = bdg::wish;
namespace genie = bdg::genie;
namespace app = bdg::genie::app;

/// @brief The files the app runs with (app/install_layout.hpp): the build
///        tree's, else a release archive's beside the executable.
const app::install_layout& layout() {
  static const app::install_layout resolved = [] {
    std::filesystem::path exe_dir;
#ifndef __EMSCRIPTEN__
    if (const char* base = SDL_GetBasePath())
      exe_dir = std::filesystem::path(reinterpret_cast<const char8_t*>(base));
#endif
    app::install_layout built;
    built.asset_processor = GENIE_ASSET_PROCESSOR;
    built.default_project = GENIE_DEFAULT_PROJECT;
    return app::resolve_install_layout(exe_dir, built);
  }();
  return resolved;
}

/// A renderer plus genie's control surface on it (frame count, close).
struct renderer_pair {
  std::unique_ptr<wish::renderer> renderer;
  genie::deferred_capable_renderer* gpu = nullptr;
};

// Only genie's own deferred backends are offered
// (spec/01_core_architecture/DESIGN.md's "Architectural decisions").
renderer_pair make_backend(const app::app_options& o, const std::string& title) {
  wish::render_fn_map render_fns{{"Viewport"_key.id, genie::render_viewport}};
#ifndef GENIE_PLAYER_ONLY
  // The editor's own widgets.
  render_fns.insert({{"CurveEditor"_key.id, genie::render_curve_editor},
      {"Timeline"_key.id, genie::render_timeline}, {"MemoryBar"_key.id, genie::render_memory_bar},
      {"TileStampPicker"_key.id, genie::render_tile_stamp_picker},
      {"BlockPalette"_key.id, genie::render_block_palette}, {"BlockGuide"_key.id, genie::render_block_guide},
      {"SpritePivotEditor"_key.id, genie::render_sprite_pivot_editor},
      {"AssetPreview"_key.id, genie::render_asset_preview},
      {"FontPreview"_key.id, genie::render_font_preview},
      {"AudioPreview"_key.id, genie::render_audio_preview},
      {"VideoPreview"_key.id, genie::render_video_preview},
      {"WorldPreview"_key.id, genie::render_world_preview},
      {"StringTableEditor"_key.id, genie::render_string_table_editor},
      {"AtlasCoverageMap"_key.id, genie::render_atlas_coverage_map},
      {"TilesetEditor"_key.id, genie::render_tileset_editor},
      {"WorldEditor"_key.id, genie::render_world_editor}});
#endif // GENIE_PLAYER_ONLY
  renderer_pair out;
  // "editor.dpi_scaling": follow the display's scale (on by default).
  genie::set_ui_scaling(
      o.mode == app::app_mode::editor && genie::config::get_as<bool>("editor.dpi_scaling", true));
  if (o.renderer == "sdl3_gpu") {
#ifdef GENIE_SDL3_GPU_ENABLED
    auto r = std::make_unique<genie::sdl3_gpu_renderer>(title.c_str(), o.width, o.height, o.font_size, render_fns);
    r->set_window_options(o.fullscreen, o.vsync);
    out.gpu = r.get();
    out.renderer = std::move(r);
    return out;
#endif
  } else if (o.renderer == "sdl3_gl") {
#ifdef GENIE_SDL3_GL_ENABLED
    auto r = std::make_unique<genie::sdl3_gl_renderer>(title.c_str(), o.width, o.height, o.font_size, render_fns);
    r->set_window_options(o.fullscreen, o.vsync);
    out.gpu = r.get();
    out.renderer = std::move(r);
    return out;
#endif
  }
  throw app::app_error(app::kExitRenderer, "--renderer=" + o.renderer + " is not available in this build");
}

renderer_pair make_renderer(const app::app_options& o, const std::string& title) {
  // Trying a touch screen's settings on a desktop: the mouse is the finger.
  if (genie::platform::current().simulated && genie::platform::current().touch)
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "1");
  renderer_pair out = make_backend(o, title);
  // Automated runs need every image in their first frames.
  out.gpu->state<genie::texture_streamer>().set_enabled(
      o.exit_after_frames == 0 && genie::config::get_as<bool>("render.stream_textures", true));
  return out;
}

#ifndef GENIE_PLAYER_ONLY
/// Bakes the project's stale assets with `genie_asset_processor` (out of
/// process: the atlas toolchain's stb objects would collide with wish's).
/// @param imports `--imports` mode: the editor opens first and runs stale
///                imports in the background ("skip").
/// @return whether everything baked; true when there is nothing to bake.
bool rebake(const genie::project& p, const std::string& imports) {
  std::error_code ec;
  if (!std::filesystem::is_directory(p.assets_dir, ec))
    return true; // a project shipped pre-baked
  const std::filesystem::path& processor = layout().asset_processor;
  if (processor.empty()) {
    std::cerr << "[genie] no genie_asset_processor in this build; opening the project as baked\n";
    return true;
  }
  // Failures also go to the engine log, where the Log panel and MCP show them.
  std::string error;
  return genie::bake_project(p, processor, [](const std::string& line) {
    std::cout << line << std::endl;
    if (line.find("] FAILED ") != std::string::npos)
      genie::log_error(genie::kLogAssets, line);
  }, error, imports);
}

/// `--build`: bake, then build the project's packages into its build_dir,
/// printing the build log. @return the process exit code.
int build_packages(const genie::project& p, bool clean) {
  genie::register_engine_classes();
  genie::package_build_options o;
  o.source = p;
  o.clean = clean;
  o.bake = [&p](std::string& error) {
    return genie::bake_project(p, layout().asset_processor, [](const std::string& line) { std::cout << line << "\n"; },
        error);
  };
  genie::package_builder builder(o, [](const genie::package_build_progress& progress) {
    for (const auto& line : progress.lines)
      std::cout << line << "\n";
    std::cout << std::flush;
  });
  const std::atomic<bool> cancel{false};
  const auto result = builder.run(cancel);
  return result.state == genie::package_build_state::succeeded ? app::kExitOk : app::kExitError;
}
#endif // GENIE_PLAYER_ONLY

#ifndef GENIE_PLAYER_ONLY
/// @brief Where captures go: `perf.trace_dir` under the project; a packaged
///        project's directory is read-only content, so use the temp directory.
void enable_trace_capture(genie::server& server, const genie::project& project) {
  std::filesystem::path dir = genie::config::get_as<std::string>("perf.trace_dir", "profiles");
  if (dir.is_relative()) {
    std::error_code ec;
    const auto base = project.packaged ? std::filesystem::temp_directory_path(ec) / "genie" : project.root;
    dir = base / dir;
  }
  server.enable_trace_capture(std::move(dir));
}

void start_mcp(genie::server& server, const app::app_options& o) {
  if (o.mcp_port == 0)
    return;
  genie::mcp::mcp_config cfg;
  cfg.port = o.mcp_port;
  cfg.bind = o.mcp_bind;
  cfg.token = o.mcp_token;
  cfg.allow_play_edits = genie::config::get_as<bool>("mcp.allow_play_edits", false);
  try {
    server.start_mcp(cfg);
    std::cout << "[genie] MCP server at http://" << cfg.bind << ':' << server.mcp()->port() << "/mcp" << std::endl;
  } catch (const std::exception& e) {
    std::cerr << "[genie] MCP server not started: " << e.what() << "\n";
  }
}
#endif // GENIE_PLAYER_ONLY

#if GENIE_ENABLE_SCRIPT_DEBUGGER
/**
 * @brief `--script_debug_port`: serve the script debugger (spec/58).
 *
 * While a script is paused the render thread waits in the debugger, so the
 * idle hook keeps the window responsive: it drops input (scripts must not
 * see keys pressed while paused) and, when the app is asked to quit, drops
 * the client so the scripts resume and the normal quit path runs.
 */
void start_script_debugger(const app::app_options& o, genie::deferred_capable_renderer* gpu) {
  if (o.script_debug_port == 0)
    return;
  auto& service = genie::script_debug_service::instance();
  service.set_idle_hook([&service] {
    SDL_PumpEvents();
    // Presses, motion and text go; releases stay, so nothing sticks down.
    for (SDL_EventType type : {SDL_EVENT_KEY_DOWN, SDL_EVENT_TEXT_INPUT, SDL_EVENT_MOUSE_MOTION,
             SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_WHEEL, SDL_EVENT_GAMEPAD_BUTTON_DOWN,
             SDL_EVENT_GAMEPAD_AXIS_MOTION, SDL_EVENT_JOYSTICK_BUTTON_DOWN, SDL_EVENT_JOYSTICK_AXIS_MOTION,
             SDL_EVENT_FINGER_DOWN, SDL_EVENT_FINGER_MOTION})
      SDL_FlushEvent(type);
    if (SDL_HasEvent(SDL_EVENT_QUIT) || SDL_HasEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED))
      service.disconnect_client(); // the events stay queued for the renderer
  });
  service.set_quit_hook([gpu] { gpu->request_close(); });
  service.set_wait_for_client(o.script_debug_wait);
  if (service.listen(o.script_debug_bind, o.script_debug_port))
    std::cout << "[genie] script debugger (DAP) at " << o.script_debug_bind << ':' << service.port() << std::endl;
  else
    std::cerr << "[genie] script debugger not started (see the log)\n";
}
#endif // GENIE_ENABLE_SCRIPT_DEBUGGER

/// Everything up to (not including) starting the renderer: options,
/// project, config layers, early-exit commands, rebake.
struct prepared {
  app::app_options options;
  genie::project project;
  std::string scene;
  std::string title;
  /// Packages startup needs that a packages_url may have to supply.
  std::vector<genie::catalog_package> downloads;
  bool exit_now = false; ///< --list_scenes or --build handled
  int exit_code = app::kExitOk;
};

prepared prepare(int argc, char** argv) {
  gflags::SetUsageMessage("genie [--project=<dir>] [--mode=editor|game] [--scene=<path>] [options]");
  // gflags' own --version prints this and exits.
  gflags::SetVersionString(std::string(GENIE_VERSION_STRING) + " (project format " +
      std::to_string(genie::kProjectFormat) + ")");
  // gflags has no optional values: a bare --net_host becomes --net_host=0.
  std::vector<std::string> args = app::expand_optional_flag_values(std::vector<std::string>(argv, argv + argc));
  std::vector<char*> arg_ptrs;
  for (auto& a : args)
    arg_ptrs.push_back(a.data());
  int arg_count = static_cast<int>(arg_ptrs.size());
  char** arg_values = arg_ptrs.data();
  gflags::ParseCommandLineFlags(&arg_count, &arg_values, true);
  const app::flag_map flags = app::collect_flags();

  prepared out;
  out.options = app::parse_app_options(flags);
  for (const std::string& w : out.options.warnings)
    std::fprintf(stderr, "[genie] warning: %s\n", w.c_str());
  genie::set_log_echo_level(out.options.echo_level);

#ifndef GENIE_PLAYER_ONLY
  if (!out.options.new_project.empty()) {
    try {
      out.options.project = genie::create_project(out.options.new_project).string();
    } catch (const std::runtime_error& e) {
      throw app::app_error(app::kExitBadOption, std::string("--new_project: ") + e.what());
    }
    std::cout << "[genie] created project " << out.options.project << std::endl;
  }
#endif // GENIE_PLAYER_ONLY
  if (!layout().sketch_dir.empty() && !std::getenv("GENIE_SKETCH_DIR"))
    genie::sketch_set_builtin_dir(layout().sketch_dir);
  const std::string path = app::resolve_project_path(
      out.options.project, std::filesystem::current_path().string(), layout().default_project.string());
  std::optional<genie::package_catalog> catalog;
  try {
    out.project = genie::project::open(path);
    if (!out.options.packages_url.empty())
      out.project.packages_url = out.options.packages_url;
    if (out.project.packaged) {
      app::apply_packaged_project(out.options, flags);
      catalog = genie::package_catalog::read(out.project.catalog_file());
    }
  } catch (const app::app_error&) {
    throw;
  } catch (const std::runtime_error& e) {
    throw app::app_error(app::kExitBadOption, e.what());
  }

  // Project settings < its settings for this platform < --config file <
  // explicit command-line flags.
  genie::platform::set_current(app::resolve_platform(out.options, genie::platform::detect()));
  const genie::platform::info& platform = genie::platform::current();
  genie::config::load_layers(
      app::config_layers(out.project, platform, genie::config::read_file(out.options.config), flags));
  std::string tags;
  for (const std::string& tag : platform.tags())
    tags += (tags.empty() ? "" : ", ") + tag;
  genie::log_info("platform", "platform: " + tags + (platform.simulated ? " (--platform)" : ""));
  app::resolve_from_config(out.options);

  if (out.options.list_scenes) {
    for (const auto& s : out.project.list_scenes())
      std::cout << s << "\n";
    std::cout << std::flush;
    out.exit_now = true;
    return out;
  }
#ifndef GENIE_PLAYER_ONLY
  if (out.options.build) {
    out.exit_code = build_packages(out.project, out.options.clean_build);
    out.exit_now = true;
    return out;
  }

  const bool game = out.options.mode == app::app_mode::game;
  if (out.options.rebake && !rebake(out.project, game ? "run" : "skip") && game)
    throw app::app_error(app::kExitError, "asset bake failed");

#endif // GENIE_PLAYER_ONLY
  out.scene = out.options.scene.empty() ? out.project.startup_scene : out.options.scene;
  if (catalog) {
    if (!catalog->scenes.count(out.scene))
      throw app::app_error(app::kExitSceneLoad, "scene " + out.scene + " is not in the build's catalog " +
                                                    out.project.catalog_file().generic_string());
    if (!out.project.packages_url.empty()) {
      // The startup package and what the first scene links.
      std::vector<std::string> names = catalog->scenes.at(out.scene);
      names.insert(names.begin(), catalog->startup_package);
      for (const std::string& name : names)
        if (const genie::catalog_package* entry = catalog->find_package(name))
          out.downloads.push_back(*entry);
    }
    out.title = out.options.title.empty() ? out.project.name : out.options.title;
    return out;
  }
  std::error_code ec;
  if (!std::filesystem::is_regular_file(out.project.resources_dir / out.scene, ec))
    throw app::app_error(app::kExitSceneLoad,
        "scene " + out.scene + " is not in " + out.project.resources_dir.generic_string() +
            (out.options.rebake ? "" : " (bake the project first, or pass --rebake)"));
  out.title = out.options.title.empty() ? out.project.name : out.options.title;
  return out;
}

/// @brief Start (first call) or check the downloads startup needs.
/// @return the percentage received, 100 when every package is there.
/// @throws app::app_error when one failed.
int poll_startup_downloads(const prepared& p, bool start) {
  uint64_t total = 0, received = 0;
  bool waiting = false;
  for (const genie::catalog_package& entry : p.downloads) {
    const auto d = start
        ? genie::start_package_download(p.project.packages_dir, p.project.packages_url, entry)
        : genie::package_download_state(p.project.packages_dir, p.project.packages_url, entry);
    if (d.status == genie::package_download::state::failed)
      throw app::app_error(app::kExitSceneLoad, d.error);
    waiting = waiting || d.status != genie::package_download::state::ready;
    total += entry.size;
    received += d.received;
  }
  if (!waiting)
    return 100;
  return total ? static_cast<int>(std::min<uint64_t>(99, received * 100 / total)) : 0;
}

app::app_client_options client_options(const prepared& p) {
  app::app_client_options out{
      p.scene, p.options.mode, p.project.input_maps, genie::config::get_as<std::string>("loading.scene", ""),
      p.options.perf};
  const app::app_options& o = p.options;
  out.language = o.lang;
  if (o.net_host || !o.net_connect.empty()) {
    out.net.action = o.net_host ? app::net_request::host : app::net_request::connect;
    out.net.address = o.net_connect;
    out.net.port = o.net_port;
    out.net.mode = o.net_mode;
    out.net.name = o.net_name;
  }
  return out;
}

/// Client and server share this process, so RPC needs no bytes.
bison::rmi::shared::serializer_ptr rpc_serializer() {
  static const auto instance = std::make_shared<bison::rmi::shared::null_serializer>();
  return instance;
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
  genie::deferred_capable_renderer* gpu = nullptr; ///< owned by `server`
  std::thread client_thread;
  std::atomic<bool> client_done{false};
  std::atomic<int> rc{0};
  prepared start;          ///< kept until the client starts
  bool started = false;    ///< the client thread is running
  int shown_percent = -1;  ///< download progress on the page
};

void start_client(browser_app* a) {
  a->started = true;
  a->client_thread = std::thread([a, opts = client_options(a->start)] {
    try {
      app::app_client client{a->transport.connect(), opts, [a] { return a->server->should_quit(); }, rpc_serializer()};
      client.run();
    } catch (const app::app_error& e) {
      std::cerr << "[genie] " << e.what() << "\n";
      a->rc.store(e.code());
    } catch (const std::exception& e) {
      std::cerr << "[genie] error: " << e.what() << "\n";
      a->rc.store(app::kExitError);
    }
    a->client_done.store(true);
  });
}

/// @brief Show @p text in the page's status box ("" hides it).
void page_status(const std::string& text) {
  MAIN_THREAD_EM_ASM({ if (Module['setStatus']) Module['setStatus'](UTF8ToString($0)); }, text.c_str());
}

void wait_for_startup_packages(browser_app* a) {
  try {
    const int percent = poll_startup_downloads(a->start, false);
    if (percent == 100) {
      page_status("");
      start_client(a);
    } else if (percent != a->shown_percent) {
      a->shown_percent = percent;
      page_status("Downloading " + std::to_string(percent) + "%");
    }
  } catch (const app::app_error& e) {
    std::cerr << "[genie] " << e.what() << "\n";
    page_status(std::string("Error: ") + e.what());
    a->rc.store(e.code());
    a->client_done.store(true);
  }
}

void browser_frame(void* arg) {
  auto* a = static_cast<browser_app*>(arg);
  if (!a->started && !a->client_done.load())
    wait_for_startup_packages(a);
  bool running = false;
  try {
    running = a->server->run_frame();
  } catch (const std::exception& e) {
    std::cerr << "[genie] render error: " << e.what() << "\n";
  }
  if (running) {
    if (a->client_done.load())
      a->gpu->request_close(); // the next run_frame() tears the renderer down
    return;
  }
  emscripten_cancel_main_loop();
  // Not on this thread: the threads that end here run work on the browser
  // main thread (closing audio, writing saves), so joining them would hang
  // the page.
  std::thread([a] {
    if (a->client_thread.joinable())
      a->client_thread.join();
    a->server->stop();
    std::cout << "[genie] exited (" << a->rc.load() << ")" << std::endl;
    MAIN_THREAD_EM_ASM({ if (Module['onGameEnded']) Module['onGameEnded']($0); }, a->rc.load());
  }).detach();
}

int run_in_browser(prepared p) {
  // Saved games and genie.storage live in IndexedDB (spec/43_persistence
  // section 5.2); mounted before any session resolves its save directory.
  genie::mount_save_storage();
  auto* a = new browser_app; // lives for the rest of the page
  auto rp = make_renderer(p.options, p.title);
  auto* gpu = rp.gpu;
  a->gpu = gpu;
  a->server = std::make_unique<genie::server>(a->transport, std::move(rp.renderer), rpc_serializer());
  a->server->set_project(p.project);
  a->server->set_editor_mode(p.options.mode == app::app_mode::editor);
  a->server->set_quit_handler([gpu] { gpu->request_close(); });
  a->server->set_url_handler([](const std::string& url) { return SDL_OpenURL(url.c_str()); });
  genie::register_genie_theme();
  a->server->set_default_theme(genie::kGenieThemeName);
  a->server->set_external_render_loop(true);
  a->server->start();

  a->start = std::move(p);
  if (a->start.downloads.empty())
    start_client(a);
  else
    poll_startup_downloads(a->start, true); // browser_frame() waits for them
  emscripten_set_main_loop_arg(browser_frame, a, 0, false);
  return 0;
}
#endif

#ifndef GENIE_PLAYER_ONLY
/// @brief Build and Run (spec/36 section 6.6): start this executable on the
///        build's player project as a separate process.
void install_player_launcher(const char* argv0) {
  std::error_code ec;
  // Beside this executable: argv[0] may be a bare name found on PATH.
  const char* base = SDL_GetBasePath();
  auto exe = base ? std::filesystem::path(reinterpret_cast<const char8_t*>(base)) /
          std::filesystem::path(argv0).filename()
                  : std::filesystem::absolute(argv0, ec);
#if defined(_WIN32)
  if (!exe.has_extension())
    exe += ".exe"; // started as "genie"
#endif
  genie::package_manager::set_player_launcher([exe](const std::filesystem::path& build_dir, std::string& error) {
    if (exe.empty() || !std::filesystem::exists(exe)) {
      error = "cannot find the genie executable to run the build";
      return false;
    }
    const std::string cmd = genie::app::player_run_command(exe, build_dir);
    std::cout << "[genie] build and run: " << cmd << std::endl;
    // A detached waiter: the player runs beside the editor.
    std::thread([cmd] { (void)std::system(cmd.c_str()); }).detach();
    return true;
  });
}
#endif // GENIE_PLAYER_ONLY

int run(int argc, char** argv) {
  genie::install_extensions(); // before any class registration (spec/41)
  prepared p = prepare(argc, argv);
  if (p.exit_now)
    return p.exit_code;
#ifndef GENIE_PLAYER_ONLY
#ifndef __EMSCRIPTEN__
  install_player_launcher(argv[0]);
#endif
#endif // GENIE_PLAYER_ONLY

#ifdef __EMSCRIPTEN__
  return run_in_browser(std::move(p));
#endif

  const app::app_options& o = p.options;

  if (!p.downloads.empty()) {
    int shown = -1;
    for (int percent = poll_startup_downloads(p, true); percent < 100; percent = poll_startup_downloads(p, false)) {
      if (percent / 10 != shown / 10 || shown < 0)
        std::cout << "[genie] downloading packages: " << percent << "%" << std::endl;
      shown = percent;
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
  }

  // ── Server half: renderer + engine state on the project's files ──
  auto rp = make_renderer(o, p.title);
  genie::deferred_capable_renderer* gpu = rp.gpu;
  wish::renderer* renderer = rp.renderer.get();
  bison::rmi::transport::memory_server_transport transport;
  genie::server server{transport, std::move(rp.renderer), rpc_serializer()};
  server.set_project(p.project, layout().asset_processor);
  server.set_editor_mode(o.mode == app::app_mode::editor);
  server.set_import_on_open(o.mode == app::app_mode::editor && o.rebake);
  server.set_quit_handler([gpu] { gpu->request_close(); });
  server.set_url_handler([](const std::string& url) { return SDL_OpenURL(url.c_str()); });
  server.set_frame_source(gpu);
#ifndef GENIE_PLAYER_ONLY
  enable_trace_capture(server, p.project);
  if (o.mode == app::app_mode::editor) {
    // Closing the window asks about unsaved changes first.
    gpu->set_confirm_close(true);
    server.set_close_request_poll([gpu] { return gpu->consume_window_close(); });
  }
#endif // GENIE_PLAYER_ONLY
  genie::register_genie_theme(); // the editor's dark theme (spec/21_editor_ux section 10)
  server.set_default_theme(genie::kGenieThemeName);
  try {
    server.start(); // render thread + RMI accept loop + editor event pump
  } catch (const std::exception& e) {
    throw app::app_error(app::kExitRenderer, std::string("cannot start the renderer: ") + e.what());
  }
#ifndef GENIE_PLAYER_ONLY
  start_mcp(server, o);
#endif // GENIE_PLAYER_ONLY
#if GENIE_ENABLE_SCRIPT_DEBUGGER
  start_script_debugger(o, gpu);
#endif // GENIE_ENABLE_SCRIPT_DEBUGGER

  // --exit_after_frames counts frames the backend finished once the project
  // is ready (frames shown while it loads vary with the machine's load); an
  // idle editor only draws on demand, so keep asking for frames meanwhile. The
  // --screenshot is taken right there, while the session is still alive
  // (after the client disconnects there is nothing left to draw).
  const uint64_t frames_wanted = static_cast<uint64_t>(o.exit_after_frames);
  std::atomic<bool> project_ready{false};
  std::optional<uint64_t> target;
  int rc = app::kExitOk;
  bool screenshot_taken = o.screenshot.empty();
  auto take_screenshot = [&] {
    screenshot_taken = true;
#ifdef WISH_AUTOMATION_ENABLED
    auto* automation = renderer->as_automation_backend();
    if (!automation) {
      std::cerr << "[genie] --screenshot: this renderer has no screenshot support\n";
      rc = app::kExitError;
      return;
    }
    auto future = automation->capture_screenshot();
    server.request_render();
    if (future.wait_for(std::chrono::seconds{10}) != std::future_status::ready) {
      std::cerr << "[genie] screenshot timed out\n";
      rc = app::kExitError;
      return;
    }
    auto png = future.get();
    std::ofstream out{o.screenshot, std::ios::binary};
    out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    std::cout << "[genie] screenshot " << o.screenshot << " (" << png.size() << " bytes)" << std::endl;
#else
    (void)renderer;
    std::cerr << "[genie] --screenshot needs a build with WISH_ENABLE_AUTOMATION=ON\n";
    rc = app::kExitBadOption;
#endif
  };
  auto should_quit = [&] {
    if (server.should_quit())
      return true;
    if (frames_wanted == 0 || !project_ready)
      return false;
    if (!target)
      target = gpu->frames_presented() + frames_wanted;
    if (gpu->frames_presented() < *target) {
      server.request_render();
      return false;
    }
    if (!screenshot_taken)
      take_screenshot();
    return true;
  };

  // ── Client half: opens the scene and the shell over RMI ──
  try {
    app::app_client_options options = client_options(p);
    options.on_ready = [&project_ready] { project_ready = true; };
    app::app_client client{transport.connect(), std::move(options), should_quit, rpc_serializer()};
    client.run();
  } catch (const app::app_error& e) {
    std::cerr << "[genie] " << e.what() << "\n";
    rc = e.code();
  } catch (const std::exception& e) {
    std::cerr << "[genie] error: " << e.what() << "\n";
    rc = app::kExitError;
  }

  server.stop();
  return rc;
}

} // namespace

#ifdef _MSC_VER
namespace {

/// @brief Send CRT assertion, error and abort() reports to stderr instead of
///        blocking message boxes, naming the exception behind an abort().
///        Process-wide, so it covers every thread.
void report_crashes_to_stderr() {
  _set_error_mode(_OUT_TO_STDERR);
  for (int type : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
    _CrtSetReportMode(type, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
    _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
  }
  _set_abort_behavior(0, _CALL_REPORTFAULT);
  // set_terminate() is per thread with this CRT; a SIGABRT handler is not.
  std::signal(SIGABRT, [](int) {
    std::fputs("[genie] fatal: abort() called", stderr);
    if (auto ex = std::current_exception()) {
      try {
        std::rethrow_exception(ex);
      } catch (const genie::renderer_unavailable& e) {
        std::fprintf(stderr, "; cannot start the renderer: %s\n", e.what());
        std::fflush(stderr);
        std::_Exit(app::kExitRenderer);
      } catch (const std::exception& e) {
        std::fprintf(stderr, "; uncaught exception: %s", e.what());
      } catch (...) {
        std::fputs("; uncaught non-standard exception", stderr);
      }
    }
    std::fputs("\n", stderr);
    std::fflush(stderr);
    std::_Exit(3);
  });
}

} // namespace
#endif

int main(int argc, char** argv) {
#ifdef _MSC_VER
  report_crashes_to_stderr();
#endif
  // An exception escaping a worker thread ends in abort() with no message;
  // name it first so the cause shows up in the console and in bug reports.
  std::set_terminate([] {
    if (auto ex = std::current_exception()) {
      try {
        std::rethrow_exception(ex);
      } catch (const genie::renderer_unavailable& e) {
        // From setup() on the render thread: an expected failure, no crash.
        std::cerr << "[genie] cannot start the renderer: " << e.what() << std::endl;
        std::_Exit(app::kExitRenderer);
      } catch (const std::exception& e) {
        std::cerr << "[genie] fatal: uncaught exception: " << e.what() << std::endl;
      } catch (...) {
        std::cerr << "[genie] fatal: uncaught non-standard exception" << std::endl;
      }
    } else {
      std::cerr << "[genie] fatal: terminate called without an active exception" << std::endl;
    }
    std::abort();
  });
  try {
    return run(argc, argv);
  } catch (const app::app_error& e) {
    std::cerr << "[genie] " << e.what() << "\n";
    return e.code();
  } catch (const std::exception& e) {
    std::cerr << "[genie] error: " << e.what() << "\n";
    return app::kExitError;
  }
}
