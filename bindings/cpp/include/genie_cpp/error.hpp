// MIT License © 2026 Binary Dice Games
/**
 * @file error.hpp
 * @brief Exception type raised for non-`_OK` `genie_*`/`bison_*` return
 *        codes.
 *
 * genie's own C ABI functions (`genie_object_get()`/`_set()`/`_call()`,
 * `genie_load_scene()`, ...) already map any underlying `rmi_error` onto
 * `genie_error` at the library boundary (see genie_client_c.cpp's
 * `map_rmi_error()`), so this binding -- unlike wish_cpp's error.hpp -- only
 * needs to know about two error domains: `genie_error` and `bison_error`.
 */
#pragma once

#include <genie_client_c.h>

#include <stdexcept>
#include <string>

namespace bdg::genie::binding {

/** @brief Raised when a `genie_*`/`bison_*` C ABI call returns a non-zero error code. */
class error : public std::runtime_error {
 public:
  error(int code, const std::string& context) : std::runtime_error(context), code_(code) {}

  /** @brief The raw `genie_error`/`bison_error` code. */
  int code() const noexcept { return code_; }

 private:
  int code_;
};

namespace detail {

inline const char* genie_error_message(genie_error rc) {
  switch (rc) {
    case GENIE_ERR_NULL:
      return "null handle or pointer";
    case GENIE_ERR_NOT_FOUND:
      return "unknown manager name, or nothing to find";
    case GENIE_ERR_EXCEPTION:
      return "internal C++ exception";
    default:
      return "unknown error";
  }
}

inline const char* bison_error_message(bison_error rc) {
  switch (rc) {
    case BISON_ERR_NULL:
      return "null handle or pointer";
    case BISON_ERR_TYPE:
      return "field holds a different type than requested";
    case BISON_ERR_NOT_FOUND:
      return "method or field not found";
    case BISON_ERR_DUPLICATE:
      return "duplicate class or method";
    case BISON_ERR_EXCEPTION:
      return "internal C++ exception";
    case BISON_ERR_PARSE:
      return "input string failed to parse (JSON / YAML)";
    default:
      return "unknown error";
  }
}

// Appends session-specific detail (genie_last_error()) when a session handle
// is available, since it is more precise than the generic per-code message.
inline void throw_if_genie_error(genie_error rc, const std::string& context, genie_handle g = nullptr) {
  if (rc == GENIE_OK) return;
  std::string msg = context + ": " + genie_error_message(rc);
  if (g) {
    const char* detail = genie_last_error(g);
    if (detail && *detail) msg += " (" + std::string(detail) + ")";
  }
  throw error(rc, msg);
}

inline void throw_if_bison_error(bison_error rc, const std::string& context) {
  if (rc == BISON_OK) return;
  throw error(rc, context + ": " + bison_error_message(rc));
}

}  // namespace detail
}  // namespace bdg::genie::binding
