// MIT License © 2026 Binary Dice Games
/**
 * @file ref_param.hpp
 * @brief Object-valued bison method parameters and results that work both
 *        in-process and over RMI.
 */
#pragma once

#include "src/bison/bison_object.hpp"

namespace bdg::genie {

/**
 * @brief Resolve the object a bison method parameter refers to.
 *
 * Methods that attach one object to another (`Layer.add_object`,
 * `Object.set_component`, `__GenieSceneManager.add`, ...) are called two
 * ways:
 *  - in-process (server-side code, the embedded C ABI's `bison_call()`),
 *    where @p field holds the object itself as a `dynamic_ptr`;
 *  - over RMI by a `genie::client`, where it holds the object's id token
 *    (`proxy::dynamic::object_id()`, a `key_t`), the same convention wish
 *    uses for a widget's `"children"`. The id is looked up in the calling
 *    session's object table (`wish::detail::current_context`, set for the
 *    duration of every RMI dispatch).
 *
 * @param params  The method's parameter object.
 * @param field   Name of the parameter.
 * @return The object, or `nullptr` if the field is missing, null, holds
 *         another type, or names an id unknown to the current session (or
 *         no session is dispatching).
 */
bison::dynamic_ptr resolve_ref_param(
    const bison::dynamic& params,
    bison::key_t field);

/**
 * @brief Read a `key_t`-valued method parameter (a name, an id, a class)
 *        that any client can send.
 *
 * Accepts a `key_t`, a string (hashed like `"name"_key`) or an `int32`
 * hash (what a dynamic-language binding's `key()` produces when put in a
 * plain dict) -- over RMI, a client without a native `key_t` type can't
 * send the first.
 * @throws std::runtime_error if @p field is missing or of another type.
 */
bison::key_t key_param(const bison::dynamic& params, bison::key_t field);

/// @brief Whether the calling thread is dispatching an RMI request (so a
///        method's object results must go back as references).
bool in_rmi_dispatch();

/**
 * @brief Store an object a bison method returns in @p result[@p field].
 *
 * Over RMI (`in_rmi_dispatch()`), a returned object would otherwise travel
 * back as a serialized *copy*, so mutating it would change nothing on the
 * server. Instead @p obj is registered in the calling session's object
 * table under a fresh id (one per returned reference, since each proxy
 * owns its id) and that id token is stored; the client wraps it with
 * `bison::rmi::client::make_proxy()` and drives the live object, then destroys
 * the proxy when done (which only drops the table entry). In-process callers
 * get @p obj itself.
 *
 * @param obj  Must own the object (not a no-op-deleter view) when called
 *             over RMI, since the session table keeps it alive. Null leaves
 *             @p field unset.
 */
void set_ref_result(
    bison::dynamic& result,
    bison::key_t field,
    const bison::dynamic_ptr& obj);

} // namespace bdg::genie
