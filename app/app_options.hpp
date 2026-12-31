// MIT License © 2026 Binary Dice Games
/**
 * @file app_options.hpp
 * @brief The `genie` application's options: command-line flags, their
 *        precedence over project settings and the `--config` file, and
 *        validation (spec/26_genie_app_and_demos/DESIGN.md section 3.2).
 *
 * Flags are gflags (defined in app_options.cpp). Nothing else in the app
 * reads `FLAGS_*`: `collect_flags()` snapshots them into a `flag_map`, and
 * everything after that is plain, testable functions over it.
 */
#pragma once

#include "src/bison/bison_object.hpp"
#include "src/logging/genie_log.hpp"
#include "src/platform/platform.hpp"

#include <map>
#include <stdexcept>
#include <filesystem>
#include <string>
#include <vector>

namespace bdg::genie {
struct project;
}

namespace bdg::genie::app {

/// @name Process exit codes
/// @{
inline constexpr int kExitOk = 0;           ///< Normal shutdown.
inline constexpr int kExitError = 1;        ///< Unexpected runtime error.
inline constexpr int kExitBadOption = 2;    ///< Invalid option or project.
inline constexpr int kExitSceneLoad = 3;    ///< The scene failed to load.
inline constexpr int kExitRenderer = 4;     ///< Renderer unavailable or failed to start.
/// @}

/// @brief An error that ends the app with a specific exit code.
class app_error : public std::runtime_error {
 public:
  app_error(int code, const std::string& message) : std::runtime_error(message), code_(code) {}
  /// @brief One of the `kExit*` codes.
  int code() const { return code_; }

 private:
  int code_;
};

/// @brief Editor workspace or player.
enum class app_mode { editor, game };

/// @brief One flag's value as text, and whether the command line set it.
struct flag_value {
  std::string value;
  bool from_command_line = false;
};

/// @brief Flag name (without dashes) -> value.
using flag_map = std::map<std::string, flag_value>;

/// @brief Every option, after precedence and validation.
struct app_options {
  std::string project;            ///< `--project`; empty: resolve_project_path() decides.
  app_mode mode = app_mode::editor;
  std::string scene;              ///< `--scene`; empty: the project's startup scene.
  std::string renderer;           ///< `--renderer`.
  std::string packages_url;       ///< `--packages_url`; empty: the manifest's.
  int32_t width = 1280;           ///< `--width` / `video.width`.
  int32_t height = 720;           ///< `--height` / `video.height`.
  bool fullscreen = false;        ///< `--fullscreen` / `video.fullscreen`.
  bool vsync = false;             ///< `--vsync` / `video.vsync` (opt-in).
  int32_t max_fps = 60;           ///< `--max_fps` / `render.fps`.
  std::string title;              ///< `--title`; empty: the project's name.
  log_level echo_level = log_level::warning; ///< `--log_level`.
  bool mute = false;              ///< `--mute` / `audio.mute`.
  bool rebake = true;             ///< `--rebake`; default: editor yes, game no.
  int32_t exit_after_frames = 0;  ///< `--exit_after_frames`, from the project being ready (0 = never).
  std::string screenshot;         ///< `--screenshot` (needs exit_after_frames).
  bool perf = false;              ///< `--perf`: the player starts with the compact performance overlay.
  bool list_scenes = false;       ///< `--list_scenes`.
  bool build = false;             ///< `--build`: build packages and exit.
  bool clean_build = false;       ///< `--clean_build`: with `--build`, no build cache.
  /// `--new_project=<dir>`: create a project there (create_project()),
  /// then open it as if it were `--project`. Conflicts with `--project`.
  std::string new_project;
  int32_t font_size = 16;         ///< `--font_size`.
  std::string config = "./genie.json"; ///< `--config`.
  std::string platform;           ///< `--platform`: tags to run with instead of the machine's own.
  int32_t mcp_port = 0;           ///< `--mcp_port` / `mcp.port`.
  std::string mcp_bind = "127.0.0.1"; ///< `--mcp_bind`.
  std::string mcp_token;          ///< `--mcp_token` / `mcp.token`.
  /// `--script_debug_port` / `script_debug.port`: DAP port, 0 = off
  /// (spec/58_script_debugger). Only builds with
  /// GENIE_ENABLE_SCRIPT_DEBUGGER accept the flags.
  int32_t script_debug_port = 0;
  std::string script_debug_bind = "127.0.0.1"; ///< `--script_debug_bind` / `script_debug.bind`.
  bool script_debug_wait = false; ///< `--script_debug_wait`: hold scripts until configured.
  /// @name Multiplayer (spec/39_networking/DESIGN.md section 13.3)
  /// Any of them implies game mode; `--mode=editor` conflicts.
  /// @{
  bool net_host = false;          ///< `--net_host[=port]`: host a session.
  std::string net_connect;        ///< `--net_connect=address[:port]`: the host's address.
  int32_t net_port = 0;           ///< Host or connect port; 0 = config `net.port`.
  std::string net_mode = "client_server"; ///< `--net_mode`: client_server or p2p (host only).
  std::string net_name;           ///< `--net_name`: this peer's display name.
  /// @}
  std::string lang;               ///< `--lang`: game language (spec/44_game_ui section 7.3).
  std::vector<std::string> warnings; ///< Non-fatal notes for stderr (deprecated flags).
};

/**
 * @brief Rewrite a bare `--net_host` (no value) into `--net_host=0` so
 *        gflags does not take the next argument as its value.
 *
 * `--net_host 27015` and `--net_host=27015` are left alone.
 * @param args The command line, `args[0]` being the program.
 * @return The rewritten command line.
 */
std::vector<std::string> expand_optional_flag_values(const std::vector<std::string>& args);

/// @brief Snapshot of every app flag gflags parsed (call after
///        `gflags::ParseCommandLineFlags()`).
flag_map collect_flags();

/**
 * @brief Build options from @p flags, validating every value.
 *
 * Config-backed options (width, height, ...) hold their flag value here;
 * `resolve_from_config()` applies project settings and the config file
 * once those are loaded. `--game` is a deprecated alias of `--mode=game`:
 * it adds a note to `app_options::warnings`.
 * @throws app_error (`kExitBadOption`) naming the flag and the bad value.
 */
app_options parse_app_options(const flag_map& flags);

/**
 * @brief The `genie::config` layer of every config-backed flag the command
 *        line set explicitly (`--width=900` -> `{"video": {"width": 900}}`),
 *        loaded above the project settings and the config file so the
 *        command line wins. Flags left at their defaults are absent.
 */
bison::dynamic_ptr command_line_config_layer(const flag_map& flags);

/// @brief The platform to run as: @p machine with `--platform`'s tags.
/// @throws app_error for tags that do not exist or exclude each other.
platform::info resolve_platform(const app_options& o, const platform::info& machine);

/**
 * @brief The configuration's layers, later ones winning: the project's
 *        settings, its groups for @p platform's tags, @p config_file and the
 *        explicit command-line flags.
 */
std::vector<bison::dynamic_ptr> config_layers(
    const project& p, const platform::info& platform, bison::dynamic_ptr config_file, const flag_map& flags);

/**
 * @brief Read every config-backed option from the loaded `genie::config`
 *        (which already layers project settings, the config file and the
 *        command line), falling back to @p options' current value, then
 *        validate again.
 * @throws app_error (`kExitBadOption`) for an invalid configured value.
 */
void resolve_from_config(app_options& options);

/**
 * @brief Adjust @p options for a packaged (built) project
 *        (spec/36_asset_packages section 6.5): it runs in game mode, never
 *        rebakes and cannot be built again.
 * @throws app_error (`kExitBadOption`) for an explicit `--mode=editor` or
 *         `--build`.
 */
void apply_packaged_project(app_options& options, const flag_map& flags);

/**
 * @brief The project path to open: `--project` if set, else a
 *        `genie.project` in @p working_dir, else @p fallback.
 * @throws app_error (`kExitBadOption`) when none of them exists.
 */
std::string resolve_project_path(
    const std::string& option, const std::string& working_dir, const std::string& fallback);

/**
 * @brief The command line Build and Run passes to `std::system()` to start
 *        @p executable as a player on the build in @p build_dir. On Windows
 *        the whole line is wrapped in one more quote pair, because `cmd /c`
 *        strips the outermost pair and would otherwise break the paths.
 */
std::string player_run_command(const std::filesystem::path& executable, const std::filesystem::path& build_dir);

} // namespace bdg::genie::app
