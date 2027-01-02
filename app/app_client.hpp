// MIT License © 2026 Binary Dice Games
/**
 * @file app_client.hpp
 * @brief The `genie` application's client half: opens a project's scene
 *        and shows it in the editor workspace or the player, purely over
 *        RMI (spec/26_genie_app_and_demos/DESIGN.md section 3.3).
 */
#pragma once

#include "app/app_options.hpp"
#include "src/client/genie_client.hpp"

#include <functional>
#include <string>
#include <vector>

namespace bdg::genie::app {

/// @brief The multiplayer session the player starts once its scene is
///        loaded (`--net_host` / `--net_connect`, spec/39_networking).
struct net_request {
  enum kind { none, host, connect };
  kind action = none;
  std::string address;               ///< connect: the host's address.
  int32_t port = 0;                  ///< 0: config `net.port`.
  std::string mode = "client_server"; ///< host: client_server or p2p.
  std::string name;                  ///< This peer's display name ("" = default).
};

/// @brief What `app_client` opens.
struct app_client_options {
  /// Resource-relative scene file, e.g. `scenes/hub.scene`.
  std::string scene_path;
  app_mode mode = app_mode::editor;
  /// Input action-map files to load and enable, in order.
  std::vector<std::string> input_maps;
  /// Config "loading.scene": shown while the first scene loads (game mode).
  std::string loading_scene{};
  /// Game mode: start with the compact performance overlay (`--perf`).
  bool perf = false;
  /// Game mode: host or join a network session after the scene loads.
  net_request net{};
  /// `--lang`; empty: the saved choice, then the system language.
  std::string language{};
  /// Called once setup() is over, before the first wait for the quit.
  std::function<void()> on_ready{};
};

/**
 * @brief A `genie::client` with no content of its own: everything it shows
 *        comes from the project the server runs on.
 *
 * `setup()`:
 *  1. `scene_manager.load(scene_path, <file stem>)`;
 *  2. `input_manager.load_action_maps` + `enable_action_map` for every map
 *     of every listed file;
 *  3. instantiates `EditorShell` (with `"scene"` and `"scene_path"`, so Save
 *     writes back to the file) or `GameShell` (with `"scene"`);
 *  4. with a `net_request`, `network_manager.host` or `.connect` on the
 *     loaded scene (joining is asynchronous: the scene is replaced by the
 *     host's once connected).
 *
 * In game mode it returns once the scene runs, its assets loaded, so the
 * ready marker and `--exit_after_frames` count from there.
 *
 * `run()` (inherited) connects, calls `setup()`, prints
 * `[genie] project ready`, then waits until @p should_quit returns true.
 */
class app_client : public genie::client {
 public:
  /// @brief Marker printed to stdout once the scene and shell are up.
  static constexpr const char* kReadyMarker = "[genie] project ready";

  template <typename Transport>
  app_client(
      Transport transport,
      app_client_options options,
      std::function<bool()> should_quit,
      bison::rmi::shared::serializer_ptr serializer = bison::rmi::shared::default_serializer())
      : genie::client(std::move(transport), std::move(serializer)),
        options_(std::move(options)),
        should_quit_(std::move(should_quit)) {}

  /**
   * @brief Load the scene and input maps and instantiate the shell.
   *
   * Requires a connected client. Public so tests can drive it without the
   * blocking wait in `on_session()`.
   * @throws app_error `kExitSceneLoad` if the scene does not load;
   *         `kExitError` if an input map, the shell or hosting fails.
   */
  void setup();

  /// @brief Name the scene is registered under: the scene file's stem
  ///        (`scenes/hub.scene` -> `hub`).
  static std::string scene_name_for(const std::string& scene_path);

 protected:
  void on_session() override;

 private:
  /// Loads the first scene in the background while the loading screen shows.
  void load_behind_screen(const std::string& name);
  /// Game mode: returns once the scene runs, all it needs loaded.
  void wait_for_start();
  void start_network();

  app_client_options options_;
  std::function<bool()> should_quit_;
  std::vector<bison::rmi::proxy::dynamic> proxies_; // keeps the shell alive
};

} // namespace bdg::genie::app
