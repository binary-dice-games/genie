// MIT License © 2026 Binary Dice Games
/**
 * @file session.hpp
 * @brief RAII wrapper around `genie_handle` -- the entry point of the
 *        header-only C++ binding to genie's C ABI.
 *
 * Built entirely on `genie_client_c.h` (plus `bison_c.h`/`rmi_c.h`) and the
 * prebuilt `genie_client_dll` shared library -- no genie/wish/bison C++
 * source needs to be compiled into the consuming application, mirroring
 * `wish_cpp::client` (wish's own bindings/cpp/include/wish_cpp/client.hpp)
 * as closely as genie's standalone-only, non-RMI ABI allows: there is no
 * `run()`/session callback here, since a genie session is never connected to
 * anything remote (see the root DESIGN.md's "standalone-only" architectural
 * decision) -- `session()` boots a full in-process `genie::standalone`
 * synchronously and every call below is immediately usable.
 */
#pragma once

#include "error.hpp"
#include "key.hpp"
#include "object.hpp"
#include "value.hpp"

#include <genie_client_c.h>

#include <optional>
#include <string>

namespace bdg::genie::binding {

/**
 * @brief RAII wrapper around a `genie_handle` -- a headless, in-process
 *        genie session (scene graph, assets, physics, ... -- no window, no
 *        render backend, no `--renderer` choice; see `genie_create()`'s own
 *        doc comment).
 */
class session {
 public:
  session() : h_(genie_create()) {
    if (!h_) throw error(GENIE_ERR_EXCEPTION, "session::session: genie_create failed");
  }

  session(const session&) = delete;
  session& operator=(const session&) = delete;

  session(session&& other) noexcept : h_(other.h_) { other.h_ = nullptr; }
  session& operator=(session&& other) noexcept {
    if (this != &other) {
      destroy();
      h_ = other.h_;
      other.h_ = nullptr;
    }
    return *this;
  }

  ~session() { destroy(); }

  /** @brief Last error message recorded for this session (empty if none). */
  std::string last_error() const {
    const char* msg = genie_last_error(h_);
    return msg ? msg : "";
  }

  genie_handle handle() const noexcept { return h_; }

  // ── Generic object model ────────────────────────────────────────────

  /**
   * @brief Instantiates a registered genie (or wish) class by key.
   *
   * @param klass   Class key (use `"Name"_key`, or `genie_key()` for a name
   *                only known at runtime).
   * @param ns      Namespace key -- `"genie"_key` for genie's own classes,
   *                `"wish"_key` for `Viewport` (see src/server/DESIGN.md's
   *                "Class registration").
   * @param params  Constructor parameters.
   */
  object instantiate(key_t klass, key_t ns = key_t{0u}, const value& params = value{}) {
    genie_object_handle h = genie_instantiate(h_, ns, klass, params.handle());
    if (!h) throw error(GENIE_ERR_EXCEPTION, "session::instantiate: " + last_error());
    return object(h);
  }

  /**
   * @brief Reaches one of genie's per-session singleton managers by its
   *        plain, friendly name (e.g. `"scene_manager"`) -- see
   *        genie_client_c.h's `genie_find_manager()` for the full list.
   */
  object find_manager(const std::string& name) {
    genie_object_handle h = genie_find_manager(h_, name.c_str());
    if (!h) throw error(GENIE_ERR_NOT_FOUND, "session::find_manager(" + name + "): " + last_error());
    return object(h);
  }

  // ── Scene lifecycle ─────────────────────────────────────────────────
  //
  // Once you have a scene, everything reachable inside it (layers, objects,
  // components) is an ordinary `value` (bison_handle) tree, walked with
  // value::get_*/set_*/call() like any other object -- see find_object()
  // below for the one further convenience this binding adds on top of that.

  /**
   * @brief Loads a scene from a sandboxed path and registers it under
   *        @p name, replacing any scene already registered under that name.
   */
  value load_scene(const std::string& path, const std::string& name) {
    bison_handle out = nullptr;
    detail::throw_if_genie_error(
        genie_load_scene(h_, path.c_str(), name.c_str(), &out), "session::load_scene(" + path + ")", h_);
    return value::adopt(out);
  }

  /** @brief Removes a previously loaded scene; a no-op if @p name was never loaded. */
  void unload_scene(const std::string& name) {
    detail::throw_if_genie_error(
        genie_unload_scene(h_, name.c_str()), "session::unload_scene(" + name + ")", h_);
  }

  /** @brief Saves a previously loaded scene to a sandboxed path. */
  void save_scene(const std::string& name, const std::string& path) {
    detail::throw_if_genie_error(
        genie_save_scene(h_, name.c_str(), path.c_str()), "session::save_scene(" + name + ")", h_);
  }

  /** @brief Looks up a previously loaded scene; empty optional if @p name is not currently loaded. */
  std::optional<value> find_scene(const std::string& name) {
    bison_handle out = nullptr;
    detail::throw_if_genie_error(
        genie_find_scene(h_, name.c_str(), &out), "session::find_scene(" + name + ")", h_);
    if (!out) return std::nullopt;
    return value::adopt(out);
  }

 private:
  void destroy() {
    if (h_) genie_destroy(h_);
    h_ = nullptr;
  }

  genie_handle h_;
};

/**
 * @brief O(1) lookup of an object inside @p scene by its stable `"id"` field.
 *
 * Thin wrapper over `genie_find_object()` -- requires
 * `Scene::reindex_objects()` to have been called since the last structural
 * change to @p scene's object tree (already true immediately after
 * `session::load_scene()`/`find_scene()` -- loading reindexes
 * automatically).
 *
 * @param scene  A scene value from `session::load_scene()`/`find_scene()`.
 * @param id     Value of the target object's `"id"` field (a pre-hashed
 *               `key_t`; use `session::find_manager()`'s sibling
 *               `value::get_key("id"_key)` to read one back, or
 *               `"name"_key`/`genie_key()` to compute one from a name).
 */
inline std::optional<value> find_object(const value& scene, key_t id) {
  bison_handle out = nullptr;
  detail::throw_if_genie_error(genie_find_object(scene.handle(), id, &out), "find_object");
  if (!out) return std::nullopt;
  return value::adopt(out);
}

}  // namespace bdg::genie::binding
