// MIT License © 2026 Binary Dice Games
/// @file script_bridge.cpp
/// @brief Reflection bridge between bison objects and PocketPy scripts
///        (spec/23_scripting/DESIGN.md section 7).
#include "src/scripting/script_bridge.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/scripting/script_vm.hpp"

#include "src/scene/component.hpp"
#include "src/scene/object.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <mutex>
#include <new>
#include <optional>
#include <unordered_map>

namespace bdg::genie::script_bridge {

using namespace bdg::bison;

namespace {

constexpr int kMaxVms = 16;

/// Userdata of a `genie.Ref`.
struct script_ref {
  enum class kind : std::uint8_t { strong, object, component };
  kind k = kind::strong;
  dynamic_ptr strong{nullptr}; // a default dynamic_ptr allocates an object
  std::uint32_t object_id = 0;
  key_t component_class{0U};
};

/// Userdata of a bound bison method (`ref.some_method`).
struct bound_method {
  script_ref target;
  key_t method{0U};
  std::string name;
};

struct bridge_state {
  script_bridge_host* host = nullptr;
  py_Type ref_type = 0;
  py_Type method_type = 0;
};

std::array<bridge_state, kMaxVms> g_state{};

bridge_state& state() {
  int index = py_currentvm();
  return g_state[(index >= 0 && index < kMaxVms) ? index : 0];
}

std::string key_name(key_t k) {
  if (auto name = lookup_registered_key_name(k.id)) {
    return *name;
  }
  return std::to_string(k.id);
}

bool raise(py_Type type, const std::string& msg) {
  return py_exception(type, "%s", msg.c_str());
}

// ── Class / member policy (DESIGN 7.4) ──────────────────────────────────────

/// Cached per (namespace, class) since bison classes register once.
struct class_key_hash {
  std::size_t operator()(
      const std::pair<std::uint32_t, std::uint32_t>& p) const {
    return (static_cast<std::size_t>(p.first) << 32) ^ p.second;
  }
};
std::mutex g_policy_mutex;
std::
    unordered_map<std::pair<std::uint32_t, std::uint32_t>, bool, class_key_hash>
        g_class_scriptable;

key_t class_of(const dynamic& d) {
  return d.get_as<key_t>(key_t{dynamic::CLASS}, key_t{0U});
}

key_t namespace_of(const dynamic& d) {
  return d.get_as<key_t>(key_t{dynamic::NAMESPACE}, key_t{0U});
}

/// Visit the prototypes of @p d's class chain (most-derived first) until
/// @p fn returns true.
template <typename F>
bool walk_class_chain(const dynamic& d, F&& fn) {
  key_t klass = class_of(d);
  if (klass.id == 0) {
    return false;
  }
  key_t ns = namespace_of(d);
  auto lp = dynamic::getRegistry().rlock();
  auto ns_it = lp->find(ns);
  if (ns_it == lp->end()) {
    return false;
  }
  const auto& col = ns_it->second;
  for (int guard = 0; guard < 64; ++guard) {
    auto it = col.find(klass);
    if (it == col.end() || !it->second) {
      return false;
    }
    const dynamic& proto = *it->second;
    if (fn(proto)) {
      return true;
    }
    key_t parent = proto.get_as<key_t>(key_t{dynamic::PARENT}, key_t{0U});
    if (parent.id == 0 || parent.id == klass.id) {
      return false;
    }
    klass = parent;
  }
  return false;
}

bool is_reserved(key_t name) {
  if (name.id == dynamic::CLASS || name.id == dynamic::PARENT ||
      name.id == dynamic::NAMESPACE) {
    return true;
  }
  if (auto s = lookup_registered_key_name(name.id)) {
    return s->size() >= 2 && (*s)[0] == '_' && (*s)[1] == '_';
  }
  return false;
}

template <typename Member>
bool member_exposed(const dynamic& target, const Member& m) {
  if (m.template findAttribute<ScriptHidden>() != nullptr) {
    return false;
  }
  if (m.template findAttribute<Scriptable>() != nullptr) {
    return true;
  }
  return class_scriptable(target);
}

/// Positional-argument names (and optional ":type" hints) of a method.
std::vector<std::pair<std::string, std::string>> method_args(const method& m) {
  std::vector<std::pair<std::string, std::string>> out;
  if (const auto* args = m.findAttribute<ScriptArgs>()) {
    for (const std::string& entry : args->names()) {
      auto colon = entry.find(':');
      if (colon == std::string::npos) {
        out.emplace_back(entry, std::string{});
      } else {
        out.emplace_back(entry.substr(0, colon), entry.substr(colon + 1));
      }
    }
  }
  return out;
}

/// Class key of the component a `ScriptAlias` names, searching the "genie"
/// namespace once and caching the result.
std::optional<key_t> alias_class(const std::string& alias) {
  static std::once_flag once;
  static std::unordered_map<std::string, key_t> aliases;
  std::call_once(once, [] {
    auto lp = dynamic::getRegistry().rlock();
    auto ns_it = lp->find(key_t{"genie"});
    if (ns_it == lp->end()) {
      return;
    }
    for (const auto& [klass, proto] : ns_it->second) {
      if (!proto) {
        continue;
      }
      const field* cls = proto->findField(key_t{dynamic::CLASS});
      if (cls == nullptr) {
        continue;
      }
      if (const auto* a = cls->findAttribute<ScriptAlias>()) {
        aliases.emplace(a->name(), klass);
      }
    }
  });
  auto it = aliases.find(alias);
  if (it == aliases.end()) {
    return std::nullopt;
  }
  return it->second;
}

/// The class key @p obj stores its @p klass component under: @p klass itself
/// or a subclass standing in for it (`component::alias_class()`, a tile sprite
/// for a tilemap). Null key without one.
key_t attached_class(const object& obj, key_t klass) {
  const component* c = obj.find_component(klass);
  return c != nullptr ? class_of(*c) : key_t{0U};
}

// ── Ref resolution ──────────────────────────────────────────────────────────

script_ref make_ref_data(const dynamic_ptr& target) {
  script_ref r;
  if (auto* obj = dynamic_cast<object*>(target.get())) {
    if (obj->id().id != 0) {
      r.k = script_ref::kind::object;
      r.object_id = obj->id().id;
      return r;
    }
  }
  if (auto* comp = dynamic_cast<component*>(target.get())) {
    auto owner_ud =
        std::dynamic_pointer_cast<component_owner>(comp->getUserdata());
    object* owner = owner_ud ? owner_ud->owner : nullptr;
    if (owner != nullptr && owner->id().id != 0) {
      r.k = script_ref::kind::component;
      r.object_id = owner->id().id;
      r.component_class = class_of(*comp);
      return r;
    }
  }
  r.k = script_ref::kind::strong;
  r.strong = target;
  return r;
}

/// Component Ref addressed through its known owner (aliases, get_component):
/// never trusts the component's own owner back-pointer, which a cloned
/// subtree shares with its original until relinked.
void push_component_ref(py_OutRef out, std::uint32_t object_id, key_t klass) {
  bridge_state& st = state();
  void* ud = py_newobject(out, st.ref_type, 0, sizeof(script_ref));
  auto* r = new (ud) script_ref();
  r->k = script_ref::kind::component;
  r->object_id = object_id;
  r->component_class = klass;
}

dynamic_ptr resolve(const script_ref& r) {
  switch (r.k) {
    case script_ref::kind::strong:
      return r.strong;
    case script_ref::kind::object: {
      bridge_state& st = state();
      return st.host ? st.host->find_object(r.object_id) : dynamic_ptr{nullptr};
    }
    case script_ref::kind::component: {
      bridge_state& st = state();
      dynamic_ptr obj =
          st.host ? st.host->find_object(r.object_id) : dynamic_ptr{nullptr};
      if (!obj) {
        return dynamic_ptr{nullptr};
      }
      auto* comps = obj->findField<dynamic_ptr>(key_t{"components"});
      if (comps == nullptr || !*comps) {
        return dynamic_ptr{nullptr};
      }
      auto* comp = (*comps)->findField<dynamic_ptr>(r.component_class);
      return comp ? *comp : dynamic_ptr{nullptr};
    }
  }
  return dynamic_ptr{nullptr};
}

script_ref* ref_of(py_Ref value) {
  bridge_state& st = state();
  if (st.ref_type == 0 || !py_istype(value, st.ref_type)) {
    return nullptr;
  }
  return static_cast<script_ref*>(py_touserdata(value));
}

/// Live target of argv[0] or raises `genie.DeadRefError`-style RuntimeError.
bool live_target(py_Ref self, dynamic_ptr& out) {
  script_ref* r = ref_of(self);
  if (r == nullptr) {
    return TypeError("expected a genie.Ref");
  }
  out = resolve(*r);
  if (!out) {
    return raise(
        tp_RuntimeError,
        "DeadRefError: the engine object this reference pointed to no longer exists");
  }
  return true;
}

void new_bound_method(
    py_OutRef out,
    const script_ref& target,
    key_t method,
    std::string name) {
  bridge_state& st = state();
  void* ud = py_newobject(out, st.method_type, 0, sizeof(bound_method));
  new (ud) bound_method{target, method, std::move(name)};
}

/// @brief The `"object_id"` field of a method's result, e.g. of a ray cast (0
///        without a hit); empty if @p result has none.
std::optional<key_t> result_object_id(const dynamic& result) {
  const field* f = result.findField("object_id"_key);
  if (f == nullptr || !f->is<key_t>() || !field_readable(result, "object_id"_key))
    return std::nullopt;
  return f->as<key_t>();
}

/// @brief `obj.find_child(name)`: a Ref, or `None`.
bool ref_find_child(int argc, py_StackRef argv) {
  PY_CHECK_ARGC(2);
  PY_CHECK_ARG_TYPE(1, tp_str);
  dynamic_ptr target;
  if (!live_target(py_arg(0), target))
    return false;
  const auto* obj = dynamic_cast<object*>(target.get());
  if (obj == nullptr)
    return TypeError("find_child() is a method of objects");
  if (const object* child = obj->find_child(py_tostr(py_arg(1))))
    push_object_ref(py_retval(), child->id().id);
  else
    py_newnone(py_retval());
  return true;
}

/// @brief A list of Refs to @p obj's children, in the Hierarchy's order.
void push_children(py_OutRef out, const object& obj) {
  const std::vector<object*> children = obj.ordered_children();
  py_newlistn(out, static_cast<int>(children.size()));
  for (std::size_t i = 0; i < children.size(); ++i)
    push_object_ref(py_list_getitem(out, static_cast<int>(i)), children[i]->id().id);
}

// ── Python magic methods of genie.Ref ───────────────────────────────────────

bool ref_getattr(int argc, py_StackRef argv) {
  PY_CHECK_ARGC(2);
  dynamic_ptr target;
  if (!live_target(py_arg(0), target)) {
    return false;
  }
  py_Name pname =
      py_tosv(py_arg(1)).size > 0 ? py_namev(py_tosv(py_arg(1))) : nullptr;
  std::string name{
      py_tosv(py_arg(1)).data,
      static_cast<std::size_t>(py_tosv(py_arg(1)).size)};
  key_t k{name};
  if (auto* obj = dynamic_cast<object*>(target.get())) {
    if (name == "children") {
      push_children(py_retval(), *obj);
      return true;
    }
    if (name == "parent") {
      const object* parent = obj->linked_parent();
      if (parent != nullptr)
        push_object_ref(py_retval(), parent->id().id);
      else
        py_newnone(py_retval());
      return true;
    }
  }
  if (!is_reserved(k)) {
    if (const field* f = target->findField(k)) {
      if (member_exposed(*target, *f)) {
        return to_python(*f, py_retval());
      }
    } else if (const method* m = target->findMethod(k)) {
      if (member_exposed(*target, *m)) {
        new_bound_method(py_retval(), *ref_of(py_arg(0)), k, name);
        return true;
      }
    }
  }
  if (name == "object") {
    // The object a result names by its id, e.g. what a ray cast hit.
    if (const std::optional<key_t> id = result_object_id(*target)) {
      if (id->id != 0)
        push_object_ref(py_retval(), id->id);
      else
        py_newnone(py_retval());
      return true;
    }
  }
  if (dynamic_cast<object*>(target.get()) != nullptr) {
    if (name == "net" && state().host != nullptr) {
      auto* obj = static_cast<object*>(target.get());
      if (state().host->push_net_proxy(py_retval(), obj->id().id))
        return true;
    }
    if (auto klass = alias_class(name)) {
      auto* obj = static_cast<object*>(target.get());
      const key_t attached = attached_class(*obj, *klass);
      if (attached.id != 0 && obj->id().id != 0) {
        push_component_ref(py_retval(), obj->id().id, attached);
      } else {
        py_newnone(py_retval());
      }
      return true;
    }
  }
  (void)pname;
  return raise(
      tp_AttributeError,
      "'" + key_name(class_of(*target)) +
          "' has no script-visible attribute '" + name + "'");
}

// Engine arrays are dynamics keyed 0..n-1 (e.g. find_path()'s "points").
bool ref_len(int argc, py_StackRef argv) {
  PY_CHECK_ARGC(1);
  dynamic_ptr target;
  if (!live_target(py_arg(0), target)) {
    return false;
  }
  std::uint32_t n = 0;
  while (field_readable(*target, key_t{n})) {
    ++n;
  }
  py_newint(py_retval(), n);
  return true;
}

bool ref_getitem(int argc, py_StackRef argv) {
  PY_CHECK_ARGC(2);
  PY_CHECK_ARG_TYPE(1, tp_int);
  dynamic_ptr target;
  if (!live_target(py_arg(0), target)) {
    return false;
  }
  const py_i64 i = py_toint(py_arg(1));
  const key_t k{static_cast<std::uint32_t>(i)};
  if (i < 0 || i > std::numeric_limits<std::int32_t>::max() ||
      !field_readable(*target, k)) {
    return raise(tp_IndexError, "engine array index out of range");
  }
  return to_python(*target->findField(k), py_retval());
}

bool ref_setattr(py_Ref self, py_Name pname, py_Ref value) {
  dynamic_ptr target;
  if (!live_target(self, target)) {
    return false;
  }
  std::string name = py_name2str(pname);
  key_t k{name};
  field* f = is_reserved(k) ? nullptr : target->findField(k);
  if (f == nullptr || !member_exposed(*target, *f)) {
    return raise(
        tp_AttributeError,
        "cannot set '" + name + "' on '" + key_name(class_of(*target)) +
            "': not a script-visible field (scripts cannot add fields)");
  }
  if (f->findAttribute<ScriptReadOnly>() != nullptr) {
    return raise(tp_AttributeError, "'" + name + "' is read-only for scripts");
  }
  if (const auto* setter = f->findAttribute<ScriptSetter>()) {
    // Spread the value over the setter's positional arguments.
    py_Ref args = py_pushtmp();
    if (py_istype(value, tp_vec2)) {
      c11_vec2 v = py_tovec2(value);
      py_newtuple(args, 2);
      py_newfloat(py_tuple_getitem(args, 0), v.data[0]);
      py_newfloat(py_tuple_getitem(args, 1), v.data[1]);
    } else if (py_istype(value, tp_vec3)) {
      c11_vec3 v = py_tovec3(value);
      py_newtuple(args, 3);
      for (int i = 0; i < 3; ++i) {
        py_newfloat(py_tuple_getitem(args, i), v.data[i]);
      }
    } else if (py_islist(value) || py_istuple(value)) {
      int n = py_islist(value) ? py_list_len(value) : py_tuple_len(value);
      py_newtuple(args, n);
      for (int i = 0; i < n; ++i) {
        py_assign(
            py_tuple_getitem(args, i),
            py_islist(value) ? py_list_getitem(value, i)
                             : py_tuple_getitem(value, i));
      }
    } else {
      py_newtuple(args, 1);
      py_assign(py_tuple_getitem(args, 0), value);
    }
    bool ok = call_method(target, key_t{setter->method()}, args, nullptr);
    py_pop();
    return ok;
  }
  field converted;
  if (!from_python(value, converted, f)) {
    return false;
  }
  if (converted.is<dynamic_ptr>() && f->is<dynamic_ptr>()) {
    return raise(
        tp_AttributeError,
        "'" + name +
            "' holds an engine object: use the owner's methods to change it");
  }
  static_cast<field_base&>(*f) = static_cast<field_base&&>(converted);
  // A plain write is not reported: re-cull what moves or changes size.
  if (auto* comp = dynamic_cast<component*>(target.get()))
    comp->note_field_write(k);
  return true;
}

bool ref_eq(int argc, py_StackRef argv) {
  PY_CHECK_ARGC(2);
  script_ref* a = ref_of(py_arg(0));
  script_ref* b = ref_of(py_arg(1));
  if (a == nullptr || b == nullptr) {
    py_newbool(py_retval(), false);
    return true;
  }
  bool same;
  if (a->k != script_ref::kind::strong || b->k != script_ref::kind::strong) {
    same = a->k == b->k && a->object_id == b->object_id &&
        a->component_class.id == b->component_class.id;
  } else {
    same = a->strong.get() == b->strong.get();
  }
  py_newbool(py_retval(), same);
  return true;
}

bool ref_ne(int argc, py_StackRef argv) {
  if (!ref_eq(argc, argv)) {
    return false;
  }
  py_newbool(py_retval(), !py_tobool(py_retval()));
  return true;
}

bool ref_hash(int argc, py_StackRef argv) {
  PY_CHECK_ARGC(1);
  script_ref* r = ref_of(py_arg(0));
  py_i64 h = 0;
  if (r != nullptr) {
    h = r->k == script_ref::kind::strong
        ? static_cast<py_i64>(reinterpret_cast<std::uintptr_t>(r->strong.get()))
        : (static_cast<py_i64>(r->object_id) << 20) ^ r->component_class.id;
  }
  py_newint(py_retval(), h);
  return true;
}

bool ref_bool(int argc, py_StackRef argv) {
  PY_CHECK_ARGC(1);
  script_ref* r = ref_of(py_arg(0));
  py_newbool(py_retval(), r != nullptr && static_cast<bool>(resolve(*r)));
  return true;
}

bool ref_repr(int argc, py_StackRef argv) {
  PY_CHECK_ARGC(1);
  script_ref* r = ref_of(py_arg(0));
  dynamic_ptr target = r ? resolve(*r) : dynamic_ptr{nullptr};
  std::string text;
  if (!target) {
    text = "<genie.Ref dead>";
  } else {
    text = "<genie.Ref " + key_name(class_of(*target));
    if (const auto* n = target->findField<std::string>(key_t{"name"})) {
      text += " '" + *n + "'";
    }
    text += ">";
  }
  py_newstr(py_retval(), text.c_str());
  return true;
}

bool ref_class_name(int argc, py_StackRef argv) {
  PY_CHECK_ARGC(1);
  dynamic_ptr target;
  if (!live_target(py_arg(0), target)) {
    return false;
  }
  py_newstr(py_retval(), key_name(class_of(*target)).c_str());
  return true;
}

bool ref_alive(int argc, py_StackRef argv) {
  return ref_bool(argc, argv);
}

bool ref_object_id(int argc, py_StackRef argv) {
  PY_CHECK_ARGC(1);
  dynamic_ptr target;
  if (!live_target(py_arg(0), target)) {
    return false;
  }
  if (auto* obj = dynamic_cast<object*>(target.get())) {
    py_newint(py_retval(), obj->id().id);
    return true;
  }
  // A result with a field of this name (a ray cast's hit), which this property
  // would hide.
  const std::optional<key_t> id = result_object_id(*target);
  id && id->id != 0 ? py_newint(py_retval(), id->id) : py_newnone(py_retval());
  return true;
}

bool ref_is_a(int argc, py_StackRef argv) {
  PY_CHECK_ARGC(2);
  PY_CHECK_ARG_TYPE(1, tp_str);
  dynamic_ptr target;
  if (!live_target(py_arg(0), target)) {
    return false;
  }
  key_t wanted{std::string{py_tostr(py_arg(1))}};
  bool found = walk_class_chain(*target, [&](const dynamic& proto) {
    return proto.get_as<key_t>(key_t{dynamic::CLASS}, key_t{0U}).id ==
        wanted.id;
  });
  py_newbool(py_retval(), found);
  return true;
}

bool ref_members(int argc, py_StackRef argv) {
  PY_CHECK_ARGC(1);
  dynamic_ptr target;
  if (!live_target(py_arg(0), target)) {
    return false;
  }
  std::vector<std::string> names = member_names(*target);
  py_newlistn(py_retval(), static_cast<int>(names.size()));
  for (std::size_t i = 0; i < names.size(); ++i) {
    py_newstr(
        py_list_getitem(py_retval(), static_cast<int>(i)), names[i].c_str());
  }
  return true;
}

bool ref_get_component(int argc, py_StackRef argv) {
  PY_CHECK_ARGC(2);
  PY_CHECK_ARG_TYPE(1, tp_str);
  dynamic_ptr target;
  if (!live_target(py_arg(0), target)) {
    return false;
  }
  auto* obj = dynamic_cast<object*>(target.get());
  auto* comps = target->findField<dynamic_ptr>(key_t{"components"});
  if (obj == nullptr || obj->id().id == 0 || comps == nullptr || !*comps) {
    py_newnone(py_retval());
    return true;
  }
  std::string cls = py_tostr(py_arg(1));
  key_t klass = attached_class(*obj, key_t{cls});
  if (klass.id == 0) {
    auto alias = alias_class(cls);
    klass = alias ? attached_class(*obj, *alias) : key_t{0U};
  }
  auto* c = klass.id ? (*comps)->findField<dynamic_ptr>(klass) : nullptr;
  if (c != nullptr && *c) {
    push_component_ref(py_retval(), obj->id().id, klass);
  } else {
    py_newnone(py_retval());
  }
  return true;
}

void ref_dtor(void* ud) {
  static_cast<script_ref*>(ud)->~script_ref();
}

// ── bound method ────────────────────────────────────────────────────────────

bool method_call(int argc, py_StackRef argv) {
  // Declared as __call__(self, *args, **kwargs).
  PY_CHECK_ARGC(3);
  auto* bm = static_cast<bound_method*>(py_touserdata(py_arg(0)));
  dynamic_ptr target = resolve(bm->target);
  if (!target) {
    return raise(
        tp_RuntimeError,
        "DeadRefError: cannot call '" + bm->name +
            "' on an engine object that no longer exists");
  }
  return call_method(target, bm->method, py_arg(1), py_arg(2));
}

bool method_repr(int argc, py_StackRef argv) {
  PY_CHECK_ARGC(1);
  auto* bm = static_cast<bound_method*>(py_touserdata(py_arg(0)));
  std::string text = "<genie.Method " + bm->name + ">";
  py_newstr(py_retval(), text.c_str());
  return true;
}

void method_dtor(void* ud) {
  static_cast<bound_method*>(ud)->~bound_method();
}

bool to_float(py_Ref v, float& out) {
  if (py_isfloat(v)) {
    out = static_cast<float>(py_tofloat(v));
    return true;
  }
  if (py_isint(v)) {
    out = static_cast<float>(py_toint(v));
    return true;
  }
  if (py_isbool(v)) {
    out = py_tobool(v) ? 1.0f : 0.0f;
    return true;
  }
  return false;
}

bool to_int32(py_Ref v, std::int32_t& out) {
  py_i64 i;
  if (py_isint(v)) {
    i = py_toint(v);
  } else if (py_isbool(v)) {
    i = py_tobool(v) ? 1 : 0;
  } else if (py_isfloat(v) && std::floor(py_tofloat(v)) == py_tofloat(v)) {
    i = static_cast<py_i64>(py_tofloat(v));
  } else {
    return false;
  }
  if (i < std::numeric_limits<std::int32_t>::min() ||
      i > std::numeric_limits<std::int32_t>::max()) {
    return raise(tp_ValueError, "integer out of 32-bit range");
  }
  out = static_cast<std::int32_t>(i);
  return true;
}

std::string type_name_of(py_Ref v) {
  return py_tpname(py_typeof(v));
}

} // namespace

// ── public API ──────────────────────────────────────────────────────────────

void install(py_GlobalRef module, script_bridge_host* host) {
  bridge_state& st = state();
  st.host = host;
  st.ref_type = py_newtype("Ref", tp_object, module, &ref_dtor);
  py_tpsetfinal(st.ref_type);
  py_bindmagic(st.ref_type, py_name("__getattr__"), &ref_getattr);
  py_bindmagic(st.ref_type, py_name("__len__"), &ref_len);
  py_bindmagic(st.ref_type, py_name("__getitem__"), &ref_getitem);
  py_bindmagic(st.ref_type, py_name("__eq__"), &ref_eq);
  py_bindmagic(st.ref_type, py_name("__ne__"), &ref_ne);
  py_bindmagic(st.ref_type, py_name("__hash__"), &ref_hash);
  py_bindmagic(st.ref_type, py_name("__bool__"), &ref_bool);
  py_bindmagic(st.ref_type, py_name("__repr__"), &ref_repr);
  py_bindproperty(st.ref_type, "class_name", &ref_class_name, nullptr);
  py_bindproperty(st.ref_type, "alive", &ref_alive, nullptr);
  py_bindproperty(st.ref_type, "object_id", &ref_object_id, nullptr);
  py_bindmethod(st.ref_type, "is_a", &ref_is_a);
  py_bindmethod(st.ref_type, "members", &ref_members);
  py_bindmethod(st.ref_type, "find_child", &ref_find_child);
  py_bindmethod(st.ref_type, "get_component", &ref_get_component);
  py_tphookattributes(st.ref_type, nullptr, &ref_setattr, nullptr, nullptr);

  st.method_type = py_newtype("Method", tp_object, module, &method_dtor);
  py_tpsetfinal(st.method_type);
  py_bind(
      py_tpobject(st.method_type),
      "__call__(self, *args, **kwargs)",
      &method_call);
  py_bindmagic(st.method_type, py_name("__repr__"), &method_repr);
}

void uninstall() {
  state() = bridge_state{};
}

key_t script_key(const std::string& name) {
  static std::atomic<int> registered{0};
  key_t k{name};
  if (!lookup_registered_key_name(k.id) && registered.fetch_add(1) < 100000) {
    register_key_name(k.id, name);
  }
  return k;
}

void push_ref(py_OutRef out, const dynamic_ptr& target) {
  if (!target) {
    py_newnone(out);
    return;
  }
  bridge_state& st = state();
  void* ud = py_newobject(out, st.ref_type, 0, sizeof(script_ref));
  new (ud) script_ref(make_ref_data(target));
}

void push_object_ref(py_OutRef out, std::uint32_t id) {
  bridge_state& st = state();
  void* ud = py_newobject(out, st.ref_type, 0, sizeof(script_ref));
  auto* r = new (ud) script_ref();
  r->k = script_ref::kind::object;
  r->object_id = id;
}

dynamic_ptr ref_target(py_Ref value) {
  script_ref* r = ref_of(value);
  return r ? resolve(*r) : dynamic_ptr{nullptr};
}

bool is_ref(py_Ref value) {
  return ref_of(value) != nullptr;
}

bool class_scriptable(const dynamic& d) {
  key_t klass = class_of(d);
  if (klass.id == 0) {
    return true; // anonymous data reached through a scriptable member
  }
  std::pair<std::uint32_t, std::uint32_t> key{namespace_of(d).id, klass.id};
  {
    std::lock_guard lock(g_policy_mutex);
    auto it = g_class_scriptable.find(key);
    if (it != g_class_scriptable.end()) {
      return it->second;
    }
  }
  bool scriptable = walk_class_chain(d, [](const dynamic& proto) {
    const field* cls = proto.findField(key_t{dynamic::CLASS});
    return cls != nullptr && cls->findAttribute<Scriptable>() != nullptr;
  });
  std::lock_guard lock(g_policy_mutex);
  g_class_scriptable[key] = scriptable;
  return scriptable;
}

bool field_readable(const dynamic& target, key_t name) {
  if (is_reserved(name)) {
    return false;
  }
  const field* f = target.findField(name);
  return f != nullptr && member_exposed(target, *f);
}

bool method_callable(const dynamic& target, key_t name) {
  const method* m = target.findMethod(name);
  return m != nullptr && member_exposed(target, *m);
}

std::vector<std::string> member_names(const dynamic& target) {
  std::vector<std::string> names;
  auto add = [&](key_t k) {
    if (auto s = lookup_registered_key_name(k.id)) {
      if (std::find(names.begin(), names.end(), *s) == names.end()) {
        names.push_back(*s);
      }
    }
  };
  // Instance fields plus inherited prototype fields and methods.
  target.forEach([&](key_t k, const field&) {
    if (field_readable(target, k)) {
      add(k);
    }
  });
  target.forEachMethod([&](key_t k, const method&) {
    if (method_callable(target, k)) {
      add(k);
    }
  });
  std::vector<key_t> proto_fields;
  std::vector<key_t> proto_methods;
  walk_class_chain(target, [&](const dynamic& proto) {
    proto.forEach([&](key_t k, const field&) { proto_fields.push_back(k); });
    proto.forEachMethod(
        [&](key_t k, const method&) { proto_methods.push_back(k); });
    return false;
  });
  for (key_t k : proto_fields) {
    if (field_readable(target, k)) {
      add(k);
    }
  }
  for (key_t k : proto_methods) {
    if (method_callable(target, k)) {
      add(k);
    }
  }
  std::sort(names.begin(), names.end());
  return names;
}

bool to_python(const field& value, py_OutRef out) {
  return std::visit(
      [&](const auto& v) -> bool {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
          py_newnone(out);
        } else if constexpr (std::is_same_v<T, hash_t>) {
          py_newint(out, static_cast<py_i64>(v));
        } else if constexpr (std::is_same_v<T, key_t>) {
          if (auto s = lookup_registered_key_name(v.id)) {
            py_newstr(out, s->c_str());
          } else {
            py_newint(out, static_cast<py_i64>(v.id));
          }
        } else if constexpr (std::is_same_v<T, bool>) {
          py_newbool(out, v);
        } else if constexpr (std::is_same_v<T, std::int32_t>) {
          py_newint(out, v);
        } else if constexpr (std::is_same_v<T, float>) {
          py_newfloat(out, v);
        } else if constexpr (std::is_same_v<T, dynamic_ptr>) {
          push_ref(out, v);
        } else if constexpr (std::is_same_v<T, std::string>) {
          py_newstr(out, v.c_str());
        } else if constexpr (std::is_same_v<T, std::vector<float>>) {
          if (v.size() == 2) {
            c11_vec2 vec;
            vec.data[0] = v[0];
            vec.data[1] = v[1];
            py_newvec2(out, vec);
          } else if (v.size() == 3) {
            c11_vec3 vec;
            vec.data[0] = v[0];
            vec.data[1] = v[1];
            vec.data[2] = v[2];
            py_newvec3(out, vec);
          } else {
            py_newlistn(out, static_cast<int>(v.size()));
            for (std::size_t i = 0; i < v.size(); ++i) {
              py_newfloat(py_list_getitem(out, static_cast<int>(i)), v[i]);
            }
          }
        } else if constexpr (std::is_same_v<T, std::vector<std::int32_t>>) {
          py_newlistn(out, static_cast<int>(v.size()));
          for (std::size_t i = 0; i < v.size(); ++i) {
            py_newint(py_list_getitem(out, static_cast<int>(i)), v[i]);
          }
        } else if constexpr (std::is_same_v<T, std::vector<bool>>) {
          py_newlistn(out, static_cast<int>(v.size()));
          for (std::size_t i = 0; i < v.size(); ++i) {
            py_newbool(py_list_getitem(out, static_cast<int>(i)), v[i]);
          }
        } else if constexpr (std::is_same_v<T, std::vector<std::uint8_t>>) {
          unsigned char* bytes = py_newbytes(out, static_cast<int>(v.size()));
          std::copy(v.begin(), v.end(), bytes);
        }
        return true;
      },
      static_cast<const field_base&>(value));
}

bool from_python(
    py_Ref value,
    field& out,
    const field* like,
    std::string_view type_hint) {
  // Typed write: match the existing alternative.
  if (like != nullptr && !like->is<std::monostate>()) {
    bool ok = std::visit(
        [&](const auto& current) -> bool {
          using T = std::decay_t<decltype(current)>;
          if constexpr (std::is_same_v<T, bool>) {
            if (!py_isbool(value)) {
              return false;
            }
            out = field{py_tobool(value)};
            return true;
          } else if constexpr (std::is_same_v<T, std::int32_t>) {
            std::int32_t i;
            if (py_isbool(value) || !to_int32(value, i)) {
              return false;
            }
            out = field{i};
            return true;
          } else if constexpr (std::is_same_v<T, float>) {
            float f;
            if (py_isbool(value) || !to_float(value, f)) {
              return false;
            }
            out = field{f};
            return true;
          } else if constexpr (std::is_same_v<T, std::string>) {
            if (!py_isstr(value)) {
              return false;
            }
            out = field{std::string{py_tostr(value)}};
            return true;
          } else if constexpr (std::is_same_v<T, key_t>) {
            if (py_isstr(value)) {
              out = field{key_t{std::string{py_tostr(value)}}};
              return true;
            }
            if (py_isint(value)) {
              out = field{key_t{static_cast<std::uint32_t>(py_toint(value))}};
              return true;
            }
            return false;
          } else if constexpr (std::is_same_v<T, std::vector<float>>) {
            std::vector<float> v;
            if (py_istype(value, tp_vec2)) {
              c11_vec2 vec = py_tovec2(value);
              v = {vec.data[0], vec.data[1]};
            } else if (py_istype(value, tp_vec3)) {
              c11_vec3 vec = py_tovec3(value);
              v = {vec.data[0], vec.data[1], vec.data[2]};
            } else if (py_islist(value) || py_istuple(value)) {
              int n =
                  py_islist(value) ? py_list_len(value) : py_tuple_len(value);
              for (int i = 0; i < n; ++i) {
                float f;
                if (!to_float(
                        py_islist(value) ? py_list_getitem(value, i)
                                         : py_tuple_getitem(value, i),
                        f)) {
                  return false;
                }
                v.push_back(f);
              }
            } else {
              return false;
            }
            // An (x, y) into an (x, y, z) field keeps its z, and an
            // (x, y, z) widens an older (x, y) one: a pose position
            // (spec/56_scene_grid).
            if (current.size() == 3 && v.size() == 2) {
              v.push_back(current[2]);
            }
            if (!current.empty() &&
                (current.size() == 2 || current.size() == 3) &&
                v.size() != current.size() &&
                !(current.size() == 2 && v.size() == 3)) {
              return false;
            }
            out = field{std::move(v)};
            return true;
          } else {
            // Other alternatives fall back to the untyped conversion below.
            return from_python(value, out, nullptr, type_hint) &&
                out.index() == like->index();
          }
        },
        static_cast<const field_base&>(*like));
    if (!ok && !py_checkexc()) {
      return raise(
          tp_TypeError,
          "expected a value like the field's current " +
              std::string(
                  like->is<float>()              ? "float"
                      : like->is<std::int32_t>() ? "int"
                      : like->is<bool>()         ? "bool"
                      : like->is<std::string>()  ? "str"
                                                 : "value") +
              ", got '" + type_name_of(value) + "'");
    }
    return ok;
  }

  // Hinted conversion (method arguments with ScriptArgs types).
  if (type_hint == "float") {
    float f;
    if (!to_float(value, f)) {
      return raise(
          tp_TypeError, "expected a number, got '" + type_name_of(value) + "'");
    }
    out = field{f};
    return true;
  }
  if (type_hint == "int") {
    std::int32_t i;
    if (!to_int32(value, i)) {
      return py_checkexc()
          ? false
          : raise(
                tp_TypeError,
                "expected an int, got '" + type_name_of(value) + "'");
    }
    out = field{i};
    return true;
  }
  if (type_hint == "key" && py_isstr(value)) {
    out = field{key_t{std::string{py_tostr(value)}}};
    return true;
  }
  if (type_hint == "str" && !py_isstr(value)) {
    return raise(
        tp_TypeError, "expected a str, got '" + type_name_of(value) + "'");
  }

  // Untyped conversion.
  if (py_isnone(value) || py_isnil(value)) {
    out = field{};
  } else if (py_isbool(value)) {
    out = field{py_tobool(value)};
  } else if (py_isint(value)) {
    std::int32_t i;
    if (!to_int32(value, i)) {
      return false;
    }
    out = field{i};
  } else if (py_isfloat(value)) {
    out = field{static_cast<float>(py_tofloat(value))};
  } else if (py_isstr(value)) {
    out = field{std::string{py_tostr(value)}};
  } else if (py_istype(value, tp_vec2)) {
    c11_vec2 v = py_tovec2(value);
    out = field{std::vector<float>{v.data[0], v.data[1]}};
  } else if (py_istype(value, tp_vec3)) {
    c11_vec3 v = py_tovec3(value);
    out = field{std::vector<float>{v.data[0], v.data[1], v.data[2]}};
  } else if (is_ref(value)) {
    dynamic_ptr target = ref_target(value);
    if (!target) {
      return raise(
          tp_RuntimeError,
          "DeadRefError: passed a reference to an engine object that no longer exists");
    }
    out = field{target};
  } else if (py_islist(value) || py_istuple(value)) {
    int n = py_islist(value) ? py_list_len(value) : py_tuple_len(value);
    bool all_int = true;
    std::vector<float> floats;
    std::vector<std::int32_t> ints;
    for (int i = 0; i < n; ++i) {
      py_Ref item = py_islist(value) ? py_list_getitem(value, i)
                                     : py_tuple_getitem(value, i);
      float f;
      if (!to_float(item, f)) {
        return raise(
            tp_TypeError, "only lists of numbers can be passed to the engine");
      }
      floats.push_back(f);
      if (py_isint(item)) {
        ints.push_back(static_cast<std::int32_t>(py_toint(item)));
      } else {
        all_int = false;
      }
    }
    if (all_int && n > 0) {
      out = field{std::move(ints)};
    } else {
      out = field{std::move(floats)};
    }
  } else if (py_isdict(value)) {
    auto d = std::make_shared<dynamic>();
    struct ctx_t {
      dynamic* d;
      bool ok;
    } ctx{d.get(), true};
    bool ok = py_dict_apply(
        value,
        [](py_Ref k, py_Ref v, void* c) -> bool {
          auto* cx = static_cast<ctx_t*>(c);
          if (!py_isstr(k)) {
            cx->ok = false;
            return TypeError(
                "only dicts with str keys can be passed to the engine");
          }
          field f;
          if (!from_python(v, f)) {
            cx->ok = false;
            return false;
          }
          (*cx->d)[script_key(std::string{py_tostr(k)})] = std::move(f);
          return true;
        },
        &ctx);
    if (!ok || !ctx.ok) {
      return false;
    }
    out = field{dynamic_ptr{d}};
  } else {
    return raise(
        tp_TypeError,
        "cannot pass a '" + type_name_of(value) + "' to the engine");
  }
  return true;
}

bool call_method(
    const dynamic_ptr& target,
    key_t name,
    py_Ref args,
    py_Ref kwargs) {
  const method* m = target->findMethod(name);
  std::string method_name = key_name(name);
  if (m == nullptr || !member_exposed(*target, *m)) {
    return raise(
        tp_AttributeError,
        "'" + method_name + "' is not a script-callable method");
  }
  auto arg_specs = method_args(*m);
  auto hint_for = [&](const std::string& n) -> std::string_view {
    for (const auto& [an, at] : arg_specs) {
      if (an == n) {
        return at;
      }
    }
    return {};
  };

  dynamic params;
  int argc = (args != nullptr && py_istuple(args)) ? py_tuple_len(args) : 0;
  if (argc > 0) {
    if (static_cast<std::size_t>(argc) > arg_specs.size()) {
      std::string expected;
      for (const auto& [an, at] : arg_specs) {
        expected += (expected.empty() ? "" : ", ") + an;
      }
      return raise(
          tp_TypeError,
          method_name + "() takes keyword arguments" +
              (expected.empty() ? std::string{}
                                : " (positional: " + expected + ")"));
    }
    for (int i = 0; i < argc; ++i) {
      field f;
      if (!from_python(
              py_tuple_getitem(args, i), f, nullptr, arg_specs[i].second)) {
        return false;
      }
      params[key_t{arg_specs[i].first}] = std::move(f);
    }
  }
  if (kwargs != nullptr && py_isdict(kwargs)) {
    struct ctx_t {
      dynamic* params;
      decltype(hint_for)* hint;
    } ctx{&params, &hint_for};
    bool ok = py_dict_apply(
        kwargs,
        [](py_Ref k, py_Ref v, void* c) -> bool {
          auto* cx = static_cast<ctx_t*>(c);
          std::string n = py_tostr(k);
          field f;
          if (!from_python(v, f, nullptr, (*cx->hint)(n))) {
            return false;
          }
          (*cx->params)[script_key(n)] = std::move(f);
          return true;
        },
        &ctx);
    if (!ok) {
      return false;
    }
  }

  dynamic result;
  try {
    std::optional<script_vm::limits_pause> untimed;
    if (script_vm* vm = m->findAttribute<ScriptUntimed>() ? script_vm::current() : nullptr)
      untimed.emplace(*vm);
    result = target->call(name, params);
  } catch (const std::exception& e) {
    return raise(tp_RuntimeError, method_name + "(): " + e.what());
  } catch (...) {
    return raise(tp_RuntimeError, method_name + "(): unknown engine error");
  }

  // Unwrap: no fields -> None; exactly one field -> its value.
  const field* only = nullptr;
  int count = 0;
  result.forEach([&](key_t k, const field& f) {
    if (is_reserved(k)) {
      return;
    }
    ++count;
    only = &f;
  });
  if (count == 0) {
    py_newnone(py_retval());
    return true;
  }
  if (count == 1) {
    return to_python(*only, py_retval());
  }
  push_ref(
      py_retval(), dynamic_ptr{std::make_shared<dynamic>(std::move(result))});
  return true;
}

} // namespace bdg::genie::script_bridge
