// MIT License © 2026 Binary Dice Games
/**
 * @file script_bridge.hpp
 * @brief The bison bridge: exposes bison objects to PocketPy scripts by
 *        reflection (spec/23_scripting/DESIGN.md section 7).
 *
 * Internal to the scripting runtime: includes `pocketpy.h`, so only
 * scripting sources include it. Every function must be called inside a
 * `script_vm::entry` for the VM the bridge was installed into.
 *
 * Scripts never hold an engine pointer. A `genie.Ref` stores either
 *  - an **object id** (scene objects) or object id + component class
 *    (components), re-resolved through the host on every access, so a
 *    destroyed object reads as dead and a reloaded one (same id) rebinds; or
 *  - a strong `dynamic_ptr` for everything else (managers, assets, method
 *    results, nested data).
 */
#pragma once

#include "src/scripting/script_attributes.hpp"

// The public py_TValue definition (needed by py_assign); never defined in
// PocketPy's own C sources, which use the internal one.
#ifndef PK_IS_PUBLIC_INCLUDE
#define PK_IS_PUBLIC_INCLUDE
#endif
#include "pocketpy/pocketpy.h"
#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <functional>
#include <string>

namespace bdg::genie {

/// @brief What the bridge needs from the scripting runtime.
struct script_bridge_host {
  virtual ~script_bridge_host() = default;
  /// @brief Live object with this `"id"`, or null if it no longer exists.
  virtual bison::dynamic_ptr find_object(std::uint32_t id) = 0;
  /// @brief Push object @p object_id's NetVar proxy (`obj.net`) into
  ///        @p out; false when the host has none.
  virtual bool push_net_proxy(py_OutRef out, std::uint32_t object_id) {
    (void)out;
    (void)object_id;
    return false;
  }
};

namespace script_bridge {

/**
 * @brief Register the `genie.Ref`/bound-method types in the current VM, in
 *        module @p module (normally `_genie`), and remember @p host for it.
 */
void install(py_GlobalRef module, script_bridge_host* host);

/// @brief Forget the current VM's host (VM teardown).
void uninstall();

/// @brief The key of a script-supplied @p name, registered so that it turns
///        back into the name. Bounded, so a script cannot grow the
///        process-wide name registry without limit.
bison::key_t script_key(const std::string& name);

/// @brief Wrap @p target as a `genie.Ref` in @p out (`None` if null).
void push_ref(py_OutRef out, const bison::dynamic_ptr& target);

/// @brief Wrap object @p id as an object Ref (resolved lazily).
void push_object_ref(py_OutRef out, std::uint32_t id);

/// @brief Live target of a `genie.Ref`, or null if @p value is not a Ref or
///        its target is gone.
bison::dynamic_ptr ref_target(py_Ref value);

/// @brief True if @p value is a `genie.Ref`.
bool is_ref(py_Ref value);

/// @brief Convert a bison field value to Python in @p out (DESIGN 7.3).
bool to_python(const bison::field& value, py_OutRef out);

/**
 * @brief Convert a Python value to a bison field.
 * @param like  When non-null, the result must have the same alternative as
 *              this field (a typed write); numeric types are coerced.
 * @param type_hint  Optional "float"/"int"/"bool"/"str"/"key" coercion.
 * @return false with a Python `TypeError` set on failure.
 */
bool from_python(
    py_Ref value,
    bison::field& out,
    const bison::field* like = nullptr,
    std::string_view type_hint = {});

/**
 * @brief Call bison method @p name on @p target with Python arguments
 *        @p args (a tuple) and @p kwargs (a dict, or null); result in
 *        `py_retval()` (DESIGN 7.5).
 */
bool call_method(
    const bison::dynamic_ptr& target,
    bison::key_t name,
    py_Ref args,
    py_Ref kwargs);

/// @brief Whether scripts may read @p target's field @p name.
bool field_readable(const bison::dynamic& target, bison::key_t name);

/// @brief Whether scripts may call @p target's method @p name.
bool method_callable(const bison::dynamic& target, bison::key_t name);

/// @brief Whether @p d's class (or a base) carries `Scriptable`.
bool class_scriptable(const bison::dynamic& d);

/// @brief Script-visible names of @p target's fields, methods and aliases.
std::vector<std::string> member_names(const bison::dynamic& target);

} // namespace script_bridge

} // namespace bdg::genie
