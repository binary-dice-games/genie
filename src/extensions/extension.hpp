// MIT License © 2026 Binary Dice Games
/**
 * @file extension.hpp
 * @brief genie::extension -- C++ game code compiled in from a project's
 *        `src/` folder (spec/41_project_extensions/DESIGN.md).
 */
#pragma once

#include "src/bison/bison_object.hpp"

namespace bdg::genie {

class context;
class scene;
struct project;

/// @brief What an extension learns about the application at start.
struct extension_app_info {
  const project* current_project = nullptr; ///< Null without a project.
  bool editor = false;                      ///< The editor workspace, not the player.
};

/**
 * @brief Base class of an extension. Every hook is a no-op by default.
 *
 * One instance exists per process; keep per-session state in
 * `context.extensions->state<T>(*this)` (extension_host.hpp). Session, scene
 * and tick hooks run with the session write lock held: do not block or lock
 * again. See DESIGN section 5.1 for when each runs.
 */
class extension {
 public:
  virtual ~extension() = default;

  /// @brief Name used in logs and error messages.
  virtual const char* name() const = 0;

  /// @brief Register classes, with `register_component_class()`. Once per
  ///        process; throwing stops startup.
  virtual void register_classes() {}
  /// @brief The server is starting; throwing stops startup.
  virtual void on_app_init(const extension_app_info&) {}
  /// @brief The server stopped. Only after a successful on_app_init().
  virtual void on_app_close() {}
  /// @brief A session and its managers exist.
  virtual void on_session_created(context&) {}
  virtual void on_session_destroyed(context&) {}
  /// @brief Before the first simulated frame of an active scene instance.
  virtual void on_scene_start(context&, scene&) {}
  /// @brief Each simulated frame, before scripts and physics.
  /// @param dt  Seconds since the previous simulated frame, at most 0.1.
  virtual void on_tick(context&, scene&, float dt) { (void)dt; }
  /// @brief The started scene is no longer simulated (switch, unload, Stop,
  ///        session end). The scene may already be gone.
  virtual void on_scene_stop(context&) {}
};

/**
 * @brief Register an extension's component class in the `"genie"` namespace,
 *        with parent `"Component"`.
 *
 * Call from `extension::register_classes()`.
 * @param proto    Prototype named with the class key (`"X"_rkey`).
 * @param factory  `bison::dynamic::make_factory<T>("genie"_key, "X"_key)`.
 * @throws std::runtime_error naming both owners when the name is taken.
 */
void register_component_class(bison::dynamic_ptr proto, bison::dynamic::factory_fn factory);

} // namespace bdg::genie

#ifdef GENIE_EXTENSION_ENTRY
/// @brief Define an extension's entry point; once per extension. CMake names
///        it through the per-target `GENIE_EXTENSION_ENTRY` definition.
#define GENIE_DEFINE_EXTENSION(Class)                           \
  extern "C" ::bdg::genie::extension* GENIE_EXTENSION_ENTRY() { \
    return new Class();                                         \
  }
#endif
