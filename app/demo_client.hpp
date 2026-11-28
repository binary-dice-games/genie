// MIT License © 2026 Binary Dice Games
/**
 * @file demo_client.hpp
 * @brief genie app's client half: builds the demo scene and the editor UI
 *        on a genie::server purely through RMI.
 */
#pragma once

#include "src/client/genie_client.hpp"

#include <deque>
#include <filesystem>
#include <functional>
#include <vector>

namespace bdg::genie::app {

/**
 * @brief The genie app's application logic, as a `genie::client`.
 *
 * Everything the app shows is set up from here with RMI calls, the same way
 * any wish client builds its UI -- it links no engine code:
 *  1. upload the demo's baked binary content (texture atlas pages, the
 *     compiled material shader) into the session sandbox with
 *     `upload_file()`, and `asset_manager.load` the shader;
 *  2. `instantiate()` each `MaterialAsset`, `set()` its fields and register
 *     it with `asset_manager.add`;
 *  3. `instantiate()` the `Scene`, `Layer`, `Object`s and components, call
 *     their bison methods (`set_position`, `set_component`, `add_object`,
 *     ...) passing object ids to link them, and register the scene with
 *     `scene_manager.add` (as `"Demo"`);
 *  4. instantiate the dock space and the Viewport window from JSON templates,
 *     plus the editor windows (Hierarchy, Inspector, Transform Tools, Assets,
 *     Nav Mesh).
 *
 * `run()` (inherited) connects, calls `setup()` and then waits until
 * @p should_quit returns `true`, keeping the window proxies alive.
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

  /// @brief Build the player (`GameShell`: only the in-game view) instead of
  ///        the editor workspace. Call before `run()`/`setup()`.
  void set_game_mode(bool game_mode) { game_mode_ = game_mode; }

  /// @brief Lookup name the demo scene is registered under (`"Demo"`).
  static constexpr const char* kSceneName = "Demo";

  /// @brief Number of objects the demo scene holds, across all its layers.
  static size_t object_count();

  /// @brief Number of layers in the demo scene: the gameplay layer "L" plus
  ///        the parallax "Far"/"Near" layers and the screen-space "Hud"
  ///        layer (spec/24_camera_parallax/DESIGN.md).
  static size_t layer_count();

 protected:
  void on_session() override;

 private:
  /// A server object's RMI id token (`proxy::dynamic::object_id()`): what
  /// bison methods taking an object parameter accept over RMI.
  using remote_id = bison::key_t;

  struct quad {
    remote_id obj;
    remote_id pose;
  };

  void upload_resources();
  void load_shader();
  void build_materials();
  void build_scene();
  void build_ui();
  bool game_mode_ = false;

  /// A Text object (pose + TextComponent) in font @p font; returns its id.
  remote_id make_text(const char* name, const char* text, const char* font, float x, float y);
  /// @brief Attach a ScriptComponent running @p script (a sandbox path) to
  ///        @p obj (spec/23_scripting/DESIGN.md section 6.2).
  void attach_script(remote_id obj, const char* script);

  quad make_quad(
      const char* name,
      float x,
      float y,
      float width,
      float height,
      const char* material);

  /// Instantiate a "genie" class on the server; the proxy is kept in
  /// `scratch_` until `release_scratch()`.
  remote_id create(const char* klass, bison::dynamic params = bison::dynamic{});
  void call(remote_id target, bison::key_t method, bison::dynamic params);
  void set(remote_id target, bison::dynamic fields);
  /// Call @p method on @p owner with `{name_param: name, ref_param: ref}`.
  void attach(
      remote_id owner,
      bison::key_t method,
      const char* name_param,
      bison::key_t name,
      const char* ref_param,
      remote_id ref);
  bison::rmi::proxy::dynamic& find_scratch(remote_id id);
  void release_scratch();

  std::filesystem::path resources_dir_;
  std::function<bool()> should_quit_;
  // Kept alive for the whole session: the server destroys an RMI-created
  // object once its last proxy is released.
  std::vector<bison::rmi::proxy::dynamic> proxies_;
  // Proxies of scene/material objects under construction (see create()).
  std::vector<bison::rmi::proxy::dynamic> scratch_;
};

} // namespace bdg::genie::app
