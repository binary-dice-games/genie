// MIT License © 2026 Binary Dice Games
/**
 * @file editor_ui_util.hpp
 * @brief Small helpers shared by the editor's server-side forms: running
 *        form code under an already-held session lock, and stamping
 *        dynamically built wish elements with both registrations automation
 *        needs (spec/09_editor/DESIGN.md section 3, "Automation
 *        observability").
 */
#pragma once

#include "src/events/event_manager.hpp"
#include "src/perf/perf_monitor.hpp"
#include "src/server/genie_context.hpp"

#include "src/rmi/shared/ids.hpp"

#include <context/context.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

/**
 * @brief Installs @p s as wish's active dispatch context for this scope, so
 *        form helpers that require it (`sess()`, `remove_objects_at()`,
 *        `request_close_at()`) work from an event handler or event-manager
 *        subscription that already holds the session's write lock (they
 *        would otherwise try to take it again and self-deadlock).
 *
 * The time it lives is reported as `perf::background_id::editor_panels`: a
 * frame that needs the lock meanwhile waits for it. Nested scopes count once.
 */
class dispatch_scope {
 public:
  explicit dispatch_scope(wish::context& s) : prior_(wish::detail::current_context) {
    wish::detail::current_context = &s;
    if (!prior_)
      time_.emplace(perf::background_id::editor_panels);
  }
  ~dispatch_scope() {
    wish::detail::current_context = prior_;
  }
  dispatch_scope(const dispatch_scope&) = delete;
  dispatch_scope& operator=(const dispatch_scope&) = delete;

 private:
  wish::context* prior_;
  std::optional<perf::background_scope> time_;
};

/**
 * @brief Subscribe a form's @p handler (`void(context&, const event&)`) to
 *        @p channel; it runs with the session locked.
 *
 * Events are dispatched by the server's pump thread, without the session
 * lock, while a client may destroy the form on another thread. A handler
 * that waited for the lock during that must not touch the form, so
 * @p handler only runs if the form has not unsubscribed meanwhile (form
 * destructors do, under the lock).
 *
 * @param gs        The session; the caller holds its lock (`on_init()`).
 * @param sync_ctx  The form's `sync_ctx_`.
 * @return An id for `event_manager::unsubscribe()`.
 */
template <typename Handler>
subscription_id subscribe_locked(context& gs, const wish::sync_context_ptr& sync_ctx, bison::key_t channel,
                                 Handler handler) {
  auto id = std::make_shared<subscription_id>();
  // The event manager owns the handler and outlives the call: a raw pointer.
  // The session owns the event manager: a weak one.
  event_manager* events = gs.event_manager.get();
  *id = events->subscribe(channel, [id, events, session = std::weak_ptr{sync_ctx}, handler](const event& e) {
    const auto locked = session.lock();
    if (!locked)
      return;
    auto sess = wish::context_wlock{*locked};
    if (!events->is_subscribed(*id))
      return;
    dispatch_scope scope{*sess};
    handler(static_cast<context&>(*sess), e);
  });
  return *id;
}

/**
 * @brief Tracks the wish elements a form builds dynamically (rows, menu
 *        items, ...) so a rebuild can drop the previous generation.
 *
 * `stamp()` creates an element of its real registered type
 * (`ui_element_ptr::create()`), registers it in the session object table
 * under a fresh `__wish_id` (event routing, hit testing) and in
 * `ui_objects` under @p path (automation's `get_tree()`); `clear()` undoes
 * both for every element stamped since the last clear.
 */
class stamped_elements {
 public:
  wish::ui_element_ptr stamp(bison::rmi::context& c, wish::context& s, bison::key_t klass, const std::string& path) {
    wish::ui_element_ptr elem = wish::ui_element_ptr::create(bison::key_t{bison::hash("wish")}, klass);
    bison::key_t id = bison::rmi::shared::generate_id();
    c.put_object(id, elem);
    elem[bison::key_t{bison::hash("__wish_id")}] = id;
    // ImGui keys a widget by "__path__" (else the fresh per-stamp "__wish_id"):
    // a path that is the same across rebuilds keeps widget identity, so a
    // press or drag in progress survives the rebuild the click itself triggers.
    elem[bison::key_t{bison::hash("__path__")}] = path;
    ids_.push_back(id);
    s.ui_objects[path] = elem;
    paths_.push_back(path);
    return elem;
  }

  void clear(bison::rmi::context& c, wish::context& s) {
    for (bison::key_t id : ids_)
      c.objects.erase(id.id);
    ids_.clear();
    for (const auto& path : paths_)
      s.ui_objects.erase(path);
    paths_.clear();
  }

 private:
  std::vector<bison::key_t> ids_;
  std::vector<std::string> paths_;
};

/// @brief The `__wish_id` of @p element.
inline bison::key_t element_id(const wish::ui_element_ptr& element) {
  return element->as<bison::key_t>(bison::key_t{bison::hash("__wish_id")});
}

/// An instance of a class registered with exactly these fields, for
/// object_inspector to reflect over; @p signature must differ when they do.
inline bison::dynamic_ptr make_view(const std::string& signature, const std::vector<std::pair<std::string, bison::field>>& fields) {
  using namespace bison;
  register_key_name(hash(signature.c_str()), signature);
  const key_t view_class{signature};
  const key_t ns{hash("genie")};
  dynamic_ptr view = dynamic::create_instance(ns, view_class);
  if (!view || view->as<key_t>(dynamic::CLASS).id != view_class.id) {
    auto proto = dynamic_ptr{view_class, {}};
    for (const auto& [name, f] : fields) {
      register_key_name(hash(name.c_str()), name);
      proto->addField(key_t{name}, field{f});
    }
    dynamic::addClass(ns, std::move(proto), key_t{0U});
    view = dynamic::create_instance(ns, view_class);
  }
  for (const auto& [name, f] : fields)
    static_cast<field_base&>((*view)[key_t{name}]) = static_cast<const field_base&>(f);
  return view;
}

/// @brief Word-wrap every multiline text input under @p node (wish does not
///        ask ImGui to).
inline void wrap_multiline_inputs(bison::dynamic& node) {
  const bison::key_t children_key{bison::hash("children")};
  auto* children = node.findField<bison::dynamic_ptr>(children_key);
  if (!children || !*children)
    return;
  (*children)->forEach([&](bison::key_t, const bison::field& f) {
    if (!f.is<bison::dynamic_ptr>() || !f.as<bison::dynamic_ptr>())
      return;
    bison::dynamic& child = *f.as<bison::dynamic_ptr>();
    if (child.get_as<bool>(bison::key_t{bison::hash("multiline")}, false)) {
      constexpr int32_t kWordWrap = 1 << 24; // ImGuiInputTextFlags_WordWrap
      const bison::key_t flags{bison::hash("flags")};
      child[flags] = child.get_as<int32_t>(flags, 0) | kWordWrap;
    }
    wrap_multiline_inputs(child);
  });
}

} // namespace bdg::genie
