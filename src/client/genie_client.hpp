// MIT License © 2026 Binary Dice Games
/**
 * @file genie_client.hpp
 * @brief genie::client -- genie's application-facing client, built on
 *        wish::client.
 */
#pragma once

#include <client/client.hpp>

#include "src/rmi/client/proxy.hpp"

#include <future>
#include <optional>
#include <string>

namespace bdg::genie {

/**
 * @brief Base class for genie application clients.
 *
 * The client half of every genie application: it holds the application
 * logic and drives a `genie::server` purely through RMI -- uploading its
 * content into the session sandbox (`upload_file()`), loading scenes and
 * assets through the session's managers, and instantiating UI (templates,
 * editor windows) -- exactly like any other wish client. Inherits all of
 * `wish::client` unchanged and adds manager lookup.
 *
 * ## Usage
 *
 * ```cpp
 * class my_game_client : public genie::client {
 *  public:
 *   using genie::client::client;
 *
 *  protected:
 *   void on_session() override {
 *     upload_file("levels/one.bin", level_bytes).get();
 *     auto scenes = find_manager("scene_manager").get();
 *     auto loaded = scenes.call("load"_key, {{"path"_key,
 * std::string{"levels/one.bin"}},
 *                                            {"name"_key, "One"_key}}).get();
 *     auto scene = ref_proxy(loaded, "scene"_key); // the live server scene
 *     ...
 *   }
 * };
 * ```
 */
class client : public wish::client {
 public:
  using wish::client::client;

  /**
   * @brief Get a proxy to one of the session's managers.
   *
   * Instantiates the manager's class key (e.g. `"__GenieSceneManager"`),
   * which `genie::server::on_create_object()` resolves to the session's one
   * existing instance rather than a new object.
   * @param name  Friendly manager name: `"scene_manager"`, `"asset_manager"`,
   *              `"event_manager"`, `"editor_manager"`, `"audio_manager"`,
   *              `"physics_manager"`, `"nav_manager"`, `"input_manager"`,
   *              `"animation_manager"`, `"particle_manager"`,
   *              `"video_manager"`, `"coroutine_manager"` or `"vision_manager"`.
   * @return Future resolved with the manager's proxy.
   * @throws std::invalid_argument if @p name is not a known manager.
   */
  std::future<bison::rmi::proxy::dynamic> find_manager(const std::string& name);

  /**
   * @brief Wrap an object a server method returned by reference in a proxy.
   *
   * Methods that return scene graph objects or assets (`scene_manager.load`/
   * `create`/`find`, `asset_manager.load`/`find`, `Scene.find_object`,
   * `Object.find_component`) return them over RMI as an object id (see
   * `src/scene/ref_param.hpp`), not a copy. This turns @p result[@p field]
   * into a proxy driving that live server object. Destroy it when done
   * (`proxy.destroy()`): that only drops it from the session's RMI object
   * table, not from the scene/asset cache that owns it.
   * @return The proxy, or `std::nullopt` if @p field is absent (e.g. a
   *         `find` that found nothing).
   */
  std::optional<bison::rmi::proxy::dynamic> ref_proxy(
      const bison::dynamic& result,
      bison::key_t field);

  /**
   * @brief Map a friendly manager name to its registered class key.
   * @return The class key, or `key_t{0}` if @p name is unknown.
   */
  static bison::key_t manager_class_key(const std::string& name);
};

} // namespace bdg::genie
