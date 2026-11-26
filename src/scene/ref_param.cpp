// MIT License © 2026 Binary Dice Games
/// @file ref_param.cpp
/// @brief Implementation of genie::resolve_ref_param (ref_param.hpp).
#include "src/scene/ref_param.hpp"

#include <context/context.hpp>

#include "src/rmi/shared/ids.hpp"

#include <stdexcept>
#include <string>

namespace bdg::genie {

using namespace bdg::bison;

dynamic_ptr resolve_ref_param(const dynamic& params, key_t field) {
  const auto* f = params.findField(field);
  if (!f)
    return dynamic_ptr{nullptr};
  if (f->is<dynamic_ptr>())
    return f->as<dynamic_ptr>();
  if (f->is<key_t>()) {
    auto* ctx = wish::detail::current_context;
    if (!ctx)
      return dynamic_ptr{nullptr};
    auto it = ctx->objects.find(f->as<key_t>().id);
    return it != ctx->objects.end() ? it->second : dynamic_ptr{nullptr};
  }
  return dynamic_ptr{nullptr};
}

key_t key_param(const dynamic& params, key_t field) {
  const auto* f = params.findField(field);
  if (f) {
    if (f->is<key_t>())
      return f->as<key_t>();
    if (f->is<std::string>()) {
      // Remember the readable name so tools (the editor, MCP) can show it.
      const auto& name = f->as<std::string>();
      register_key_name(hash(name.c_str()), name);
      return key_t{name};
    }
    if (f->is<int32_t>())
      return key_t{static_cast<hash_t>(f->as<int32_t>())};
  }
  throw std::runtime_error("genie: missing or non-key parameter");
}

bool in_rmi_dispatch() {
  return wish::detail::current_context != nullptr;
}

void set_ref_result(dynamic& result, key_t field, const dynamic_ptr& obj) {
  if (!obj)
    return;
  auto* ctx = wish::detail::current_context;
  if (!ctx) {
    result[field] = obj;
    return;
  }
  // Always a fresh entry, even if @p obj is already in the table under
  // another id: bison proxies own their id ("exactly one live proxy per
  // remote object"), so a second proxy sharing an id would destroy the
  // first one's entry.
  key_t id = rmi::shared::generate_id();
  ctx->put_object(id, obj);
  result[field] = id;
}

} // namespace bdg::genie
