// MIT License © 2026 Binary Dice Games
/**
 * @file object.hpp
 * @brief RAII wrapper around `genie_object_handle`.
 */
#pragma once

#include "error.hpp"
#include "key.hpp"
#include "value.hpp"

#include <genie_client_c.h>

namespace bdg::genie::binding {

/**
 * @brief RAII wrapper around a handle to a live genie server object
 *        (`genie_object_handle`) -- returned by `session::instantiate()`,
 *        `session::find_manager()`, `session::ref()` and the scene lookups.
 *
 * To pass this object to a method (e.g. `Layer.add_object`'s `"object"`),
 * put `id()` in the parameter with `value::set_key()`.
 *
 * Built directly on `genie_object_get()`/`genie_object_set()`/
 * `genie_object_call()`/`genie_object_release()`, never the lower-level
 * `rmi_proxy_*()` functions `genie_object_handle` happens to reuse
 * internally -- the two are interchangeable, but genie-facing code keeps
 * genie's own vocabulary.
 */
class object {
 public:
  object() = default;
  explicit object(genie_object_handle h) : h_(h) {}  // adopts ownership

  object(const object&) = delete;
  object& operator=(const object&) = delete;

  object(object&& other) noexcept : h_(other.h_) { other.h_ = nullptr; }
  object& operator=(object&& other) noexcept {
    if (this != &other) {
      if (h_) genie_object_release(h_);
      h_ = other.h_;
      other.h_ = nullptr;
    }
    return *this;
  }

  ~object() {
    if (h_) genie_object_release(h_);
  }

  bool valid() const noexcept { return h_ != nullptr; }
  genie_object_handle handle() const noexcept { return h_; }

  /** @brief Server-side object id, for passing this object as a method
   * parameter. */
  key_t id() const noexcept {
    return genie_object_id(h_);
  }

  /** @brief Retrieves a full field snapshot. */
  value get(int64_t timeout_ms = -1) const {
    bison_handle out = nullptr;
    detail::throw_if_genie_error(genie_object_get(h_, nullptr, &out, timeout_ms), "object::get");
    return value::adopt(out);
  }

  /** @brief Retrieves only the fields named in @p projection. */
  value get(const value& projection, int64_t timeout_ms = -1) const {
    bison_handle out = nullptr;
    detail::throw_if_genie_error(genie_object_get(h_, projection.handle(), &out, timeout_ms), "object::get");
    return value::adopt(out);
  }

  /** @brief Applies a partial field update. */
  void set(const value& fields, int64_t timeout_ms = -1) {
    detail::throw_if_genie_error(genie_object_set(h_, fields.handle(), timeout_ms), "object::set");
  }

  /** @brief Calls a method on this object, returning its result. */
  value call(key_t method, const value& params = value{}, int64_t timeout_ms = -1) {
    bison_handle out = nullptr;
    detail::throw_if_genie_error(
        genie_object_call(h_, method, params.handle(), &out, timeout_ms), "object::call");
    return value::adopt(out);
  }

 private:
  genie_object_handle h_ = nullptr;
};

}  // namespace bdg::genie::binding
