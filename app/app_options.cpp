// MIT License © 2026 Binary Dice Games
/// @file app_options.cpp
#include "app/app_options.hpp"

#include "src/config/config.hpp"
#include "src/server/project.hpp"

#include <i18n/translations.hpp>

#include <gflags/gflags.h>

#include <charconv>
#include <filesystem>
#include <system_error>

// ── Flags ────────────────────────────────────────────────────────────────────
// Read only by collect_flags(); see app_options.hpp.

DEFINE_string(project, "", "Project directory or genie.project file (default: ./genie.project, then the built-in demo project)");
#ifdef GENIE_PLAYER_ONLY
DEFINE_string(mode, "game", "game: this build is a player only");
#else
DEFINE_string(mode, "editor", "editor (EditorShell workspace) or game (GameShell player)");
#endif
DEFINE_bool(game, false, "Deprecated alias of --mode=game");
DEFINE_string(packages_url, "", "Where a built game downloads packages it lacks (overrides packages_url)");
DEFINE_string(scene, "", "Resource-relative .scene to open instead of the project's startup scene");
#ifdef __EMSCRIPTEN__
DEFINE_string(renderer, "sdl3_gl", "Rendering backend: sdl3_gl (the only one in the browser build)");
#else
DEFINE_string(renderer, "sdl3_gpu", "Rendering backend: sdl3_gpu or sdl3_gl");
#endif
DEFINE_int32(width, 1280, "Window width in pixels (config video.width)");
DEFINE_int32(height, 720, "Window height in pixels (config video.height)");
DEFINE_bool(fullscreen, false, "Desktop-fullscreen window (config video.fullscreen)");
DEFINE_bool(vsync, false, "Present with vsync; off by default, frames are paced by --max_fps (config video.vsync)");
DEFINE_int32(max_fps, 60, "Render rate cap in frames per second (config render.fps)");
DEFINE_string(title, "", "Window title (default: the project's name)");
DEFINE_string(log_level, "warning", "Engine log messages at this level or above are printed: debug, info, warning, error");
DEFINE_bool(mute, false, "Silence all audio (config audio.mute)");
DEFINE_int32(exit_after_frames, 0, "Quit this many rendered frames after the project is ready (0 = never), for automated runs");
DEFINE_string(screenshot, "", "With --exit_after_frames: save the last frame as a PNG to this path");
DEFINE_bool(list_scenes, false, "Print the project's .scene files and exit");
DEFINE_int32(font_size, 16, "UI font size in pixels");
DEFINE_string(platform, "", "Run as on another platform: tags such as android, or browser,mobile,low (docs/platforms.md)");
DEFINE_string(config, "./genie.json", "JSON file of runtime config parameters, layered above the project's settings");
#ifndef GENIE_PLAYER_ONLY
// Editor and tooling flags: a player rejects them as unknown.
DEFINE_bool(rebake, true, "Bake the project's stale assets before opening it (default: on in editor mode, off in game mode)");
DEFINE_bool(perf, false, "Game mode: start with the compact performance overlay (F3 cycles it)");
DEFINE_bool(build, false, "Bake, build the project's packages into its build_dir, then exit (spec/36)");
DEFINE_bool(clean_build, false, "With --build: ignore the build cache and recompress every file");
DEFINE_string(new_project, "", "Create a new, empty project in this directory, then open it (docs/releases.md)");
DEFINE_int32(mcp_port, 0, "Port of the MCP server (http://<mcp_bind>:<port>/mcp); 0 = off (config mcp.port)");
DEFINE_string(mcp_bind, "127.0.0.1", "Bind address of the MCP server (localhost-only by default)");
DEFINE_string(mcp_token, "", "If set, MCP clients must send 'Authorization: Bearer <token>' (config mcp.token)");
#endif // GENIE_PLAYER_ONLY
#if GENIE_ENABLE_SCRIPT_DEBUGGER
// Builds without the script debugger reject these as unknown.
DEFINE_int32(script_debug_port, 0, "Port of the script debugger (DAP, spec/58); 0 = off (config script_debug.port)");
DEFINE_string(script_debug_bind, "127.0.0.1", "Bind address of the script debugger (localhost-only by default; config script_debug.bind)");
DEFINE_bool(script_debug_wait, false, "With --script_debug_port: hold the first script until a debugger client is configured");
#endif // GENIE_ENABLE_SCRIPT_DEBUGGER
DEFINE_string(net_host, "", "Host a multiplayer session on this UDP port (bare --net_host: config net.port); implies --mode=game");
DEFINE_string(net_connect, "", "Join the multiplayer session at address[:port] (default port: config net.port); implies --mode=game");
DEFINE_string(net_mode, "client_server", "With --net_host: client_server (the host relays) or p2p (direct links)");
DEFINE_string(net_name, "", "This peer's display name in a multiplayer session");
DEFINE_string(lang, "", "Game language code, e.g. es or pt-BR, or qps for pseudo-localization (default: the saved choice, then the system language)");

namespace bdg::genie::app {

namespace {

using bdg::bison::operator""_key;
namespace bison = bdg::bison;

constexpr const char* kFlagNames[] = {"project", "mode", "game", "scene", "renderer", "width", "height",
    "packages_url", "fullscreen", "vsync", "max_fps", "title", "log_level", "mute", "rebake", "exit_after_frames", "screenshot", "perf",
    "list_scenes", "build", "clean_build", "new_project", "font_size", "platform", "config", "mcp_port", "mcp_bind", "mcp_token", "net_host", "net_connect", "net_mode", "net_name", "lang",
    "script_debug_port", "script_debug_bind", "script_debug_wait"};

/// Config-backed flags: flag name -> dotted genie::config key.
struct config_key {
  const char* flag;
  const char* path;
};
constexpr config_key kConfigKeys[] = {{"width", "video.width"}, {"height", "video.height"},
    {"fullscreen", "video.fullscreen"}, {"vsync", "video.vsync"}, {"max_fps", "render.fps"}, {"mute", "audio.mute"},
    {"mcp_port", "mcp.port"}, {"mcp_token", "mcp.token"}, {"script_debug_port", "script_debug.port"},
    {"script_debug_bind", "script_debug.bind"}};

[[noreturn]] void bad(const std::string& flag, const std::string& value, const std::string& why) {
  throw app_error(kExitBadOption, "--" + flag + "=" + value + ": " + why);
}

const flag_value& get(const flag_map& flags, const char* name) {
  static const flag_value empty;
  auto it = flags.find(name);
  return it == flags.end() ? empty : it->second;
}

std::string str(const flag_map& flags, const char* name, const std::string& dflt) {
  auto it = flags.find(name);
  return it == flags.end() ? dflt : it->second.value;
}

bool boolean(const flag_map& flags, const char* name, bool dflt) {
  auto it = flags.find(name);
  if (it == flags.end())
    return dflt;
  const std::string& v = it->second.value;
  if (v == "true" || v == "1" || v == "yes")
    return true;
  if (v == "false" || v == "0" || v == "no")
    return false;
  bad(name, v, "expected true or false");
}

int32_t integer(const flag_map& flags, const char* name, int32_t dflt) {
  auto it = flags.find(name);
  if (it == flags.end())
    return dflt;
  const std::string& v = it->second.value;
  int32_t out = 0;
  auto [end, ec] = std::from_chars(v.data(), v.data() + v.size(), out);
  if (ec != std::errc{} || end != v.data() + v.size())
    bad(name, v, "expected an integer");
  return out;
}

void validate(const app_options& o) {
  if (o.width <= 0)
    bad("width", std::to_string(o.width), "must be positive");
  if (o.height <= 0)
    bad("height", std::to_string(o.height), "must be positive");
  if (o.max_fps < 0)
    bad("max_fps", std::to_string(o.max_fps), "must be 0 (uncapped) or positive");
  if (o.exit_after_frames < 0)
    bad("exit_after_frames", std::to_string(o.exit_after_frames), "must not be negative");
  if (!o.screenshot.empty() && o.exit_after_frames == 0)
    bad("screenshot", o.screenshot, "needs --exit_after_frames");
  if (o.font_size <= 0)
    bad("font_size", std::to_string(o.font_size), "must be positive");
  if (o.mcp_port < 0 || o.mcp_port > 65535)
    bad("mcp_port", std::to_string(o.mcp_port), "must be a TCP port or 0");
  if (o.script_debug_port < 0 || o.script_debug_port > 65535)
    bad("script_debug_port", std::to_string(o.script_debug_port), "must be a TCP port or 0");
  if (o.script_debug_wait && o.script_debug_port == 0)
    bad("script_debug_wait", "true", "needs --script_debug_port");
  if (o.renderer != "sdl3_gpu" && o.renderer != "sdl3_gl")
    bad("renderer", o.renderer, "expected sdl3_gpu or sdl3_gl");
  if (o.net_port < 0 || o.net_port > 65535)
    bad(o.net_host ? "net_host" : "net_connect", std::to_string(o.net_port), "must be a UDP port");
}

/// Parses a UDP port ("" or "0": config net.port).
int32_t port_value(const char* flag, const std::string& full, const std::string& text) {
  if (text.empty())
    return 0;
  int32_t out = 0;
  auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
  if (ec != std::errc{} || end != text.data() + text.size() || out < 0 || out > 65535)
    bad(flag, full, "expected a UDP port (0-65535)");
  return out;
}

/// The multiplayer flags (DESIGN 13.3): at most one of host/connect; mode
/// only when hosting; name only in a session; all imply game mode.
void parse_net(const flag_map& flags, app_options& o) {
  const std::string host = str(flags, "net_host", "");
  const std::string connect = str(flags, "net_connect", "");
  const bool hosting = get(flags, "net_host").from_command_line && !host.empty();
  const bool joining = !connect.empty();
  if (hosting && joining)
    bad("net_connect", connect, "conflicts with --net_host");
  if (hosting) {
    o.net_host = true;
    o.net_port = port_value("net_host", host, host);
  } else if (joining) {
    // address[:port]; an IPv6 address goes in brackets: [::1]:27015.
    std::string address = connect;
    std::string port;
    if (address.front() == '[') {
      const size_t close = address.find(']');
      if (close == std::string::npos)
        bad("net_connect", connect, "unclosed '['");
      if (close + 1 < address.size()) {
        if (address[close + 1] != ':')
          bad("net_connect", connect, "expected address[:port]");
        port = address.substr(close + 2);
      }
      address = address.substr(1, close - 1);
    } else if (const size_t colon = address.rfind(':'); colon != std::string::npos) {
      if (address.find(':') != colon)
        bad("net_connect", connect, "put an IPv6 address in brackets: [address]:port");
      port = address.substr(colon + 1);
      address = address.substr(0, colon);
    }
    if (address.empty())
      bad("net_connect", connect, "missing the host's address");
    o.net_connect = address;
    o.net_port = port_value("net_connect", connect, port);
  }
  o.net_mode = str(flags, "net_mode", "client_server");
  if (o.net_mode != "client_server" && o.net_mode != "p2p")
    bad("net_mode", o.net_mode, "expected client_server or p2p");
  if (get(flags, "net_mode").from_command_line && !hosting)
    bad("net_mode", o.net_mode, "only with --net_host (joiners use the host's mode)");
  o.lang = str(flags, "lang", "");
  if (!wish::is_valid_language_code(o.lang))
    bad("lang", o.lang, "letters, digits, - and _ only");
  o.net_name = str(flags, "net_name", "");
  if (!o.net_name.empty() && !hosting && !joining)
    bad("net_name", o.net_name, "only with --net_host or --net_connect");
  if (!hosting && !joining)
    return;
  const char* flag = hosting ? "net_host" : "net_connect";
  if (get(flags, "mode").from_command_line && o.mode == app_mode::editor)
    bad(flag, hosting ? host : connect, "multiplayer runs in game mode only; conflicts with --mode=editor");
  o.mode = app_mode::game;
}

/// Sets dotted @p path in @p root to @p value (creating parent objects).
template <typename T>
void set_path(bison::dynamic& root, const std::string& path, T value) {
  bison::dynamic* cur = &root;
  size_t start = 0;
  while (true) {
    size_t dot = path.find('.', start);
    bison::key_t key{path.substr(start, dot == std::string::npos ? std::string::npos : dot - start)};
    if (dot == std::string::npos) {
      (*cur)[key] = value;
      return;
    }
    auto* child = cur->findField<bison::dynamic_ptr>(key);
    if (!child || !*child) {
      (*cur)[key] = bison::dynamic_ptr{};
      child = cur->findField<bison::dynamic_ptr>(key);
    }
    cur = child->get();
    start = dot + 1;
  }
}

} // namespace

std::vector<std::string> expand_optional_flag_values(const std::vector<std::string>& args) {
  std::vector<std::string> out = args;
  for (size_t i = 1; i < out.size(); ++i) {
    if (out[i] == "--")
      break;
    if (out[i] != "--net_host" && out[i] != "-net_host")
      continue;
    const bool has_value = i + 1 < out.size() && !out[i + 1].empty() && out[i + 1][0] != '-';
    if (!has_value)
      out[i] += "=0";
  }
  return out;
}

flag_map collect_flags() {
  flag_map out;
  for (const char* name : kFlagNames) {
    gflags::CommandLineFlagInfo info;
    if (gflags::GetCommandLineFlagInfo(name, &info))
      out[name] = flag_value{info.current_value, !info.is_default};
  }
  return out;
}

app_options parse_app_options(const flag_map& flags) {
  app_options o;
  o.project = str(flags, "project", "");
#ifdef GENIE_PLAYER_ONLY
  const std::string mode = str(flags, "mode", "game");
  if (mode != "game")
    bad("mode", mode, "this build is a player only; expected game");
#else
  const std::string mode = str(flags, "mode", "editor");
#endif
  if (mode == "editor")
    o.mode = app_mode::editor;
  else if (mode == "game")
    o.mode = app_mode::game;
  else
    bad("mode", mode, "expected editor or game");
  if (boolean(flags, "game", false)) {
    if (get(flags, "mode").from_command_line && o.mode != app_mode::game)
      bad("game", "true", "conflicts with --mode=editor");
    o.mode = app_mode::game;
    o.warnings.push_back("--game is deprecated; use --mode=game");
  }
  parse_net(flags, o);
  o.scene = str(flags, "scene", "");
  o.packages_url = str(flags, "packages_url", "");
#ifdef __EMSCRIPTEN__
  o.renderer = str(flags, "renderer", "sdl3_gl");
#else
  o.renderer = str(flags, "renderer", "sdl3_gpu");
#endif
  o.width = integer(flags, "width", o.width);
  o.height = integer(flags, "height", o.height);
  o.fullscreen = boolean(flags, "fullscreen", o.fullscreen);
  o.vsync = boolean(flags, "vsync", o.vsync);
  o.max_fps = integer(flags, "max_fps", o.max_fps);
  o.title = str(flags, "title", "");
  const std::string level = str(flags, "log_level", "warning");
  auto parsed_level = parse_log_level(level);
  if (!parsed_level)
    bad("log_level", level, "expected debug, info, warning or error");
  o.echo_level = *parsed_level;
  o.mute = boolean(flags, "mute", o.mute);
  // Editor mode rebakes by default; the player opens what is baked.
  o.rebake = get(flags, "rebake").from_command_line ? boolean(flags, "rebake", true) : o.mode == app_mode::editor;
  o.exit_after_frames = integer(flags, "exit_after_frames", 0);
  o.screenshot = str(flags, "screenshot", "");
  o.perf = boolean(flags, "perf", false);
  o.list_scenes = boolean(flags, "list_scenes", false);
  o.build = boolean(flags, "build", false) || boolean(flags, "clean_build", false);
  o.clean_build = boolean(flags, "clean_build", false);
  o.new_project = str(flags, "new_project", "");
  if (!o.new_project.empty() && !o.project.empty())
    bad("new_project", o.new_project, "conflicts with --project (the new project is opened)");
  o.font_size = integer(flags, "font_size", o.font_size);
  o.config = str(flags, "config", o.config);
  o.platform = str(flags, "platform", "");
  o.mcp_port = integer(flags, "mcp_port", o.mcp_port);
  o.mcp_bind = str(flags, "mcp_bind", o.mcp_bind);
  o.mcp_token = str(flags, "mcp_token", "");
  o.script_debug_port = integer(flags, "script_debug_port", o.script_debug_port);
  o.script_debug_bind = str(flags, "script_debug_bind", o.script_debug_bind);
  o.script_debug_wait = boolean(flags, "script_debug_wait", false);
  validate(o);
  return o;
}

bison::dynamic_ptr command_line_config_layer(const flag_map& flags) {
  bison::dynamic_ptr layer{};
  const app_options parsed = parse_app_options(flags);
  for (const auto& k : kConfigKeys) {
    if (!get(flags, k.flag).from_command_line)
      continue;
    const std::string flag = k.flag;
    if (flag == "width")
      set_path(*layer, k.path, parsed.width);
    else if (flag == "height")
      set_path(*layer, k.path, parsed.height);
    else if (flag == "fullscreen")
      set_path(*layer, k.path, parsed.fullscreen);
    else if (flag == "vsync")
      set_path(*layer, k.path, parsed.vsync);
    else if (flag == "max_fps")
      set_path(*layer, k.path, parsed.max_fps);
    else if (flag == "mute")
      set_path(*layer, k.path, parsed.mute);
    else if (flag == "mcp_port")
      set_path(*layer, k.path, parsed.mcp_port);
    else if (flag == "mcp_token")
      set_path(*layer, k.path, parsed.mcp_token);
    else if (flag == "script_debug_port")
      set_path(*layer, k.path, parsed.script_debug_port);
    else if (flag == "script_debug_bind")
      set_path(*layer, k.path, parsed.script_debug_bind);
  }
  return layer;
}

void apply_packaged_project(app_options& o, const flag_map& flags) {
  if (get(flags, "mode").from_command_line && o.mode == app_mode::editor)
    bad("mode", "editor", "a packaged (built) project runs in game mode only; open the source project to edit");
  if (o.build)
    throw app_error(kExitBadOption, "--build: the project is already a packaged build");
  o.mode = app_mode::game;
  o.rebake = false;
}

platform::info resolve_platform(const app_options& o, const platform::info& machine) {
  try {
    return platform::with_tags(machine, o.platform);
  } catch (const std::runtime_error& e) {
    bad("platform", o.platform, e.what());
  }
}

std::vector<bison::dynamic_ptr> config_layers(
    const project& p, const platform::info& platform, bison::dynamic_ptr config_file, const flag_map& flags) {
  std::vector<bison::dynamic_ptr> layers{p.settings};
  for (auto& layer : platform::settings_layers(p.platforms, platform))
    layers.push_back(std::move(layer));
  layers.push_back(std::move(config_file));
  layers.push_back(command_line_config_layer(flags));
  return layers;
}

void resolve_from_config(app_options& o) {
  o.width = config::get_as<int32_t>("video.width", o.width);
  o.height = config::get_as<int32_t>("video.height", o.height);
  o.fullscreen = config::get_as<bool>("video.fullscreen", o.fullscreen);
  o.vsync = config::get_as<bool>("video.vsync", o.vsync);
  o.max_fps = config::get_as<int32_t>("render.fps", o.max_fps);
  o.mute = config::get_as<bool>("audio.mute", o.mute);
  o.mcp_port = config::get_as<int32_t>("mcp.port", o.mcp_port);
  o.mcp_token = config::get_as<std::string>("mcp.token", o.mcp_token);
  o.script_debug_port = config::get_as<int32_t>("script_debug.port", o.script_debug_port);
  o.script_debug_bind = config::get_as<std::string>("script_debug.bind", o.script_debug_bind);
  validate(o);
}

std::string resolve_project_path(
    const std::string& option, const std::string& working_dir, const std::string& fallback) {
  std::error_code ec;
  if (!option.empty()) {
    if (!std::filesystem::exists(option, ec))
      throw app_error(kExitBadOption, "--project=" + option + ": no such file or directory");
    return option;
  }
  const auto here = std::filesystem::path{working_dir} / kProjectManifestName;
  if (std::filesystem::exists(here, ec))
    return here.string();
  if (!fallback.empty() && std::filesystem::exists(fallback, ec))
    return fallback;
  throw app_error(kExitBadOption,
      "no project: pass --project=<dir>, or run from a directory holding a genie.project");
}

std::string player_run_command(const std::filesystem::path& executable, const std::filesystem::path& build_dir) {
  const std::string command = "\"" + executable.string() + "\" --project=\"" + build_dir.string() + "\" --mode=game";
#if defined(_WIN32)
  return "\"" + command + "\"";
#else
  return command;
#endif
}

} // namespace bdg::genie::app
