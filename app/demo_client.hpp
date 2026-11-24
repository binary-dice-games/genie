// MIT License © 2026 Binary Dice Games
/**
 * @file demo_client.hpp
 * @brief genie app's client half: builds the demo scene and the editor UI
 *        on a genie::server purely through RMI.
 */
#pragma once

#include "src/client/genie_client.hpp"

#include <filesystem>
#include <functional>
#include <vector>

namespace bdg::genie::app {

/**
 * @brief The genie app's application logic, as a `genie::client`.
 *
 * Everything the app shows is set up from here, over the RMI connection, the
 * same way any wish client builds its UI:
 *  1. upload the demo's baked content (texture atlas, material shader) and
 *     its authored content (`.mat` material files, the serialized demo
 *     scene) into the session sandbox;
 *  2. load the shader and materials through `asset_manager`, then the scene
 *     through `scene_manager` (registered as `"Demo"`);
 *  3. instantiate the dock space and the Viewport window from JSON templates,
 *     plus the editor windows (Hierarchy, Inspector, Transform Tools, Assets,
 *     Nav Mesh).
 *
 * `run()` (inherited) connects, calls `setup()` and then waits until
 * @p should_quit returns `true`, keeping every proxy alive so the server
 * doesn't destroy the windows.
 */
class demo_client : public genie::client {
 public:
  /**
   * @param transport      Connected client transport (e.g.
   *                       `memory_server_transport::connect()`).
   * @param resources_dir  Local directory holding the baked `resources/`
   *                       tree (`textures/demo.*`, `shaders/demo_tint.*`).
   * @param should_quit    Polled by `on_session()` every 16 ms; return
   *                       `true` to disconnect.
   */
  template <typename Transport>
  demo_client(
      Transport transport,
      std::filesystem::path resources_dir,
      std::function<bool()> should_quit)
      : genie::client(std::move(transport)),
        resources_dir_(std::move(resources_dir)),
        should_quit_(std::move(should_quit)) {}

  /**
   * @brief Upload the demo content, load it and instantiate the UI.
   *
   * Requires a connected client. Public so a test can drive it without the
   * blocking wait in `on_session()`.
   * @throws std::runtime_error if an upload or a server-side call fails.
   */
  void setup();

  /// @brief Lookup name the demo scene is registered under (`"Demo"`).
  static constexpr const char* kSceneName = "Demo";

  /// @brief Number of objects the demo scene's single layer holds.
  static size_t object_count();

 protected:
  void on_session() override;

 private:
  void upload_resources();
  void upload_materials();
  void upload_scene();
  void load_content();
  void build_ui();

  std::filesystem::path resources_dir_;
  std::function<bool()> should_quit_;
  // Kept alive for the whole session: the server destroys an RMI-created
  // object once its last proxy is released.
  std::vector<bison::rmi::proxy::dynamic> proxies_;
  std::vector<wish::proxy_map> templates_;
};

} // namespace bdg::genie::app
