// MIT License © 2026 Binary Dice Games
/**
 * @file value.hpp
 * @brief Header-only RAII wrapper around `bison_handle`.
 *
 * `bdg::bison::dynamic` (compiled/linked library code) is not usable from a
 * binding that only depends on headers plus the prebuilt `genie_client_dll`
 * shared library, so -- mirroring `wish_cpp::value`
 * (wish's own bindings/cpp/include/wish_cpp/value.hpp) -- this is a thin,
 * header-only stand-in built directly on the `bison_*` C ABI declared in
 * `bison_c.h` (reachable transitively via `genie_client_c.h`, which
 * `#include`s it).
 *
 * Every object genie hands back below a session's first handle (a scene, and
 * everything reachable inside it -- layers, objects, components) is a plain
 * `bison_handle` tree, walked with the field accessors and `call()` below
 * (see genie_client_c.h's own top comment on why `bison_handle` -- not
 * `genie_object_handle` -- is the right type for that).
 */
#pragma once

#include "error.hpp"
#include "key.hpp"

#include <genie_client_c.h>

#include <optional>
#include <string>
#include <utility>

namespace bdg::genie::binding {

/**
 * @brief RAII wrapper around a `bison_handle` -- a reference-counted map/array
 *        of typed fields, used for object trees, method-call payloads, and
 *        `genie_object_get()`/`_set()`/`_call()` arguments and results.
 */
class value {
 public:
  /** @brief A new, empty object (mirrors `bison::dynamic{}`). */
  value() : h_(bison_create(0)) {}

  /** @brief Adopts ownership of an existing handle (may be `nullptr`). */
  static value adopt(bison_handle h) { return value(h); }

  /** @brief `nullptr`-handle value -- distinct from an empty object; used where the C ABI treats `NULL` specially (e.g. "no projection"). */
  static value null() { return value(nullptr); }

  /**
   * @brief Instantiates a registered class as a plain, session-untracked
   *        `bison_handle` -- for content nested inside a tree you already
   *        hold (a `Layer`/`Object`/component to attach into a scene), as
   *        opposed to `session::instantiate()`'s session-tracked
   *        `genie_object_handle` (see genie_client_c.h's "Which handle kind,
   *        and why").
   */
  static value instantiate(key_t ns, key_t klass) {
    bison_handle h = bison_instantiate(ns, klass);
    if (!h) throw error(BISON_ERR_NOT_FOUND, "value::instantiate: unregistered class");
    return value(h);
  }

  value(const value& other) : h_(other.h_ ? bison_add_ref(other.h_) : nullptr) {}
  value(value&& other) noexcept : h_(other.h_) { other.h_ = nullptr; }

  value& operator=(const value& other) {
    if (this != &other) {
      bison_handle new_h = other.h_ ? bison_add_ref(other.h_) : nullptr;
      bison_release(h_);
      h_ = new_h;
    }
    return *this;
  }

  value& operator=(value&& other) noexcept {
    if (this != &other) {
      bison_release(h_);
      h_ = other.h_;
      other.h_ = nullptr;
    }
    return *this;
  }

  ~value() { bison_release(h_); }

  bool valid() const noexcept { return h_ != nullptr; }
  bison_handle handle() const noexcept { return h_; }

  /** @brief Releases ownership to the caller (e.g. to hand off to a C ABI call that takes ownership); this value becomes null. */
  bison_handle release() noexcept {
    bison_handle h = h_;
    h_ = nullptr;
    return h;
  }

  value clone() const { return value(h_ ? bison_clone(h_) : nullptr); }

  // ── Import / export ───────────────────────────────────────────────────

  static value parse_json(const std::string& json) {
    bison_handle h = bison_from_json(json.c_str());
    if (!h) throw error(BISON_ERR_PARSE, "value::parse_json: invalid JSON");
    return value(h);
  }

  static value parse_yaml(const std::string& yaml) {
    bison_handle h = bison_from_yaml(yaml.c_str());
    if (!h) throw error(BISON_ERR_PARSE, "value::parse_yaml: invalid YAML");
    return value(h);
  }

  std::string to_json(int indent = -1) const {
    char* out = nullptr;
    detail::throw_if_bison_error(bison_to_json(h_, indent, &out), "value::to_json");
    std::string result = out ? out : "";
    bison_free_string(out);
    return result;
  }

  std::string to_yaml() const {
    char* out = nullptr;
    detail::throw_if_bison_error(bison_to_yaml(h_, &out), "value::to_yaml");
    std::string result = out ? out : "";
    bison_free_string(out);
    return result;
  }

  // ── Method calls ────────────────────────────────────────────────────

  /** @brief Invokes a registered bison method directly on this handle (see `bison_call()`). */
  value call(key_t method, const value& params = value{}) const {
    bison_handle out = nullptr;
    detail::throw_if_bison_error(bison_call(h_, method, params.h_, &out), "value::call");
    return value(out);
  }

  // ── Scalar field setters ──────────────────────────────────────────────

  value& set_int(key_t name, int32_t v) {
    detail::throw_if_bison_error(bison_set_int(h_, name, v), "value::set_int");
    return *this;
  }
  value& set_float(key_t name, float v) {
    detail::throw_if_bison_error(bison_set_float(h_, name, v), "value::set_float");
    return *this;
  }
  value& set_bool(key_t name, bool v) {
    detail::throw_if_bison_error(bison_set_bool(h_, name, v ? 1 : 0), "value::set_bool");
    return *this;
  }
  value& set_string(key_t name, const std::string& v) {
    detail::throw_if_bison_error(bison_set_string(h_, name, v.c_str()), "value::set_string");
    return *this;
  }
  value& set_object(key_t name, const value& v) {
    detail::throw_if_bison_error(bison_set_object(h_, name, v.h_), "value::set_object");
    return *this;
  }

  /**
   * @brief Sets a `bdg::bison::key_t`-valued field (e.g. an object's `"id"`,
   *        or an enum-like selector such as `"nav_mode"`) -- distinct from
   *        `set_int()`: `bison_set_key()`/`bison_get_key()` (not
   *        `bison_set_int()`) are the only way to read or write a field the
   *        C++ side declares as `bison::key_t`, not `int32_t` (see
   *        `bison_c.h`'s own doc comment on `bison_set_key()`).
   */
  value& set_key(key_t name, key_t v) {
    detail::throw_if_bison_error(bison_set_key(h_, name, v), "value::set_key");
    return *this;
  }

  // ── Scalar field getters ──────────────────────────────────────────────

  std::optional<int32_t> get_int(key_t name) const {
    int32_t out = 0;
    if (bison_get_int(h_, name, &out) != BISON_OK) return std::nullopt;
    return out;
  }
  std::optional<float> get_float(key_t name) const {
    float out = 0.0f;
    if (bison_get_float(h_, name, &out) != BISON_OK) return std::nullopt;
    return out;
  }
  std::optional<bool> get_bool(key_t name) const {
    int out = 0;
    if (bison_get_bool(h_, name, &out) != BISON_OK) return std::nullopt;
    return out != 0;
  }
  std::optional<std::string> get_string(key_t name) const {
    size_t len = 0;
    if (bison_get_string(h_, name, nullptr, 0, &len) != BISON_OK) return std::nullopt;
    std::string out(len, '\0');
    if (len > 0 && bison_get_string(h_, name, out.data(), len + 1, nullptr) != BISON_OK) return std::nullopt;
    return out;
  }
  std::optional<value> get_object(key_t name) const {
    bison_handle out = nullptr;
    if (bison_get_object(h_, name, &out) != BISON_OK) return std::nullopt;
    return value(out);
  }

  /** @brief Reads a `bdg::bison::key_t`-valued field -- see `set_key()`. */
  std::optional<key_t> get_key(key_t name) const {
    bison_hash out = 0;
    if (bison_get_key(h_, name, &out) != BISON_OK) return std::nullopt;
    return key_t{out};
  }

  // ── Array-index field access ──────────────────────────────────────────

  value& set_int_at(size_t index, int32_t v) {
    detail::throw_if_bison_error(bison_set_int_at(h_, index, v), "value::set_int_at");
    return *this;
  }
  value& set_float_at(size_t index, float v) {
    detail::throw_if_bison_error(bison_set_float_at(h_, index, v), "value::set_float_at");
    return *this;
  }
  value& set_string_at(size_t index, const std::string& v) {
    detail::throw_if_bison_error(bison_set_string_at(h_, index, v.c_str()), "value::set_string_at");
    return *this;
  }

  std::optional<int32_t> get_int_at(size_t index) const {
    int32_t out = 0;
    if (bison_get_int_at(h_, index, &out) != BISON_OK) return std::nullopt;
    return out;
  }
  std::optional<float> get_float_at(size_t index) const {
    float out = 0.0f;
    if (bison_get_float_at(h_, index, &out) != BISON_OK) return std::nullopt;
    return out;
  }
  std::optional<std::string> get_string_at(size_t index) const {
    size_t len = 0;
    if (bison_get_string_at(h_, index, nullptr, 0, &len) != BISON_OK) return std::nullopt;
    std::string out(len, '\0');
    if (len > 0 && bison_get_string_at(h_, index, out.data(), len + 1, nullptr) != BISON_OK) return std::nullopt;
    return out;
  }

  /** @brief Number of array-like (numeric-key) elements. */
  size_t size() const { return bison_size(h_); }

  // ── Field-assignment sugar: `v["name"_key] = 1.0f;` ───────────────────
  //
  // No `key_t`-valued overload is offered here (unlike set_int/set_float/...
  // above) -- a bare integer literal would be ambiguous between "int32
  // field" and "key_t field", and silently picking the wrong one would
  // create a field of the wrong bison variant type. Use set_key()/get_key()
  // explicitly for a field the C++ side declares as `bison::key_t`.

  class field_ref {
   public:
    field_ref(value& owner, key_t name) : owner_(owner), name_(name) {}

    field_ref& operator=(int32_t v) { owner_.set_int(name_, v); return *this; }
    field_ref& operator=(float v) { owner_.set_float(name_, v); return *this; }
    field_ref& operator=(double v) { owner_.set_float(name_, static_cast<float>(v)); return *this; }
    field_ref& operator=(bool v) { owner_.set_bool(name_, v); return *this; }
    field_ref& operator=(const std::string& v) { owner_.set_string(name_, v); return *this; }
    field_ref& operator=(const char* v) { owner_.set_string(name_, v); return *this; }
    field_ref& operator=(const value& v) { owner_.set_object(name_, v); return *this; }

   private:
    value& owner_;
    key_t name_;
  };

  field_ref operator[](key_t name) { return field_ref(*this, name); }

 private:
  explicit value(bison_handle h) : h_(h) {}

  bison_handle h_;
};

}  // namespace bdg::genie::binding
