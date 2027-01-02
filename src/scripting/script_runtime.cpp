// MIT License © 2026 Binary Dice Games
/// @file script_runtime.cpp
/// @brief Live scripting state of one session (spec/23_scripting/DESIGN.md
///        section 8): VM, script modules, Behaviour instances, event routes,
///        generator coroutines, the `_genie` native API and deferred scene
///        operations.
#include "src/scene/object_ref.hpp"
#include "src/scene/prefab_links.hpp"
#include "src/scripting/script_runtime.hpp"
#include "src/perf/perf_monitor.hpp"
#include "src/packaging/vfs.hpp"
#include "src/platform/platform.hpp"

#include "src/loading/scene_loader.hpp"
#include "src/persistence/save_directory.hpp"
#include "src/persistence/save_manager.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/script_asset.hpp"
#include "src/config/config.hpp"
#include "src/events/event_manager.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/script_component.hpp"
#include "src/scripting/coroutine_manager.hpp"
#include "src/scripting/script_bridge.hpp"
#include "src/server/scene_manager.hpp"
#include "src/net/network_manager.hpp"
#include "src/scene/network_component.hpp"

#include "net/http_client.hpp"
#include "src/rmi/shared/ids.hpp"
#include <ui/ui_elements/object_inspector.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <future>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

#include "genie_module_py.inc" // const char* const kGenieModuleSource

constexpr int kMaxVms = 16;

/// Bookkeeping of one node of a standard map or set (links, colour or hash).
constexpr std::size_t kNodeOverhead = 4 * sizeof(void*);

std::size_t string_bytes(const std::string& s) {
  return s.capacity() > std::string{}.capacity() ? s.capacity() + 1 : 0;
}

/// Estimated size of @p d and the objects nested in it.
std::size_t estimate_bytes(const dynamic& d) {
  std::size_t bytes = sizeof(dynamic);
  d.forEach([&](key_t, const field& f) {
    bytes += sizeof(std::pair<const key_t, field>) + kNodeOverhead;
    if (f.is<std::string>())
      bytes += string_bytes(f.as<std::string>());
    else if (f.is<std::vector<float>>())
      bytes += f.as<std::vector<float>>().capacity() * sizeof(float);
    else if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>())
      bytes += estimate_bytes(*f.as<dynamic_ptr>());
  });
  return bytes;
}
constexpr const char* kLogComponent = "script";
/// A class that got stuck in so many objects has an endless loop: all its
/// instances stop.
constexpr int kStuckObjects = 2;
/// Warnings about slow scripts are at least this far apart.
constexpr double kSlowTellSeconds = 10.0;

/// Engine event channel -> script callback (DESIGN 8.6).
struct event_route {
  key_t channel;
  const char* callback;
  enum class args { other, animation, none, pointer, value, text, points, contact } kind;
};

const event_route kRoutes[] = {
    {key_t{"trigger_enter"}, "on_enter", event_route::args::other},
    {key_t{"trigger_exit"}, "on_exit", event_route::args::other},
    {key_t{"collision_begin"}, "on_collide", event_route::args::other},
    {key_t{"collision_begin"}, "on_contact", event_route::args::contact},
    {key_t{"collision_end"}, "on_collide_end", event_route::args::other},
    {key_t{"animation_start"},
     "on_animation_start",
     event_route::args::animation},
    {key_t{"animation_end"}, "on_animation_end", event_route::args::animation},
    {key_t{"sprite_points"}, "on_sprite_points", event_route::args::points},
    {key_t{"particle_burst_complete"},
     "on_particles_done",
     event_route::args::none},
    {key_t{"path_end"}, "on_path_end", event_route::args::none},
    {key_t{"pointer_click"}, "on_click", event_route::args::pointer},
    {key_t{"pointer_enter"}, "on_pointer_enter", event_route::args::pointer},
    {key_t{"pointer_exit"}, "on_pointer_exit", event_route::args::pointer},
    {key_t{"ui_click"}, "on_ui_click", event_route::args::pointer},
    {key_t{"ui_state_changed"},
     "on_ui_state_changed",
     event_route::args::pointer},
    {key_t{"ui_focus_changed"},
     "on_ui_focus_changed",
     event_route::args::pointer},
    {key_t{"ui_panel_opened"}, "on_ui_panel_opened", event_route::args::pointer},
    {key_t{"ui_panel_closed"}, "on_ui_panel_closed", event_route::args::pointer},
    {key_t{"ui_value_changed"}, "on_value_changed", event_route::args::value},
    {key_t{"ui_value_committed"},
     "on_value_committed",
     event_route::args::value},
    {key_t{"ui_submit"}, "on_ui_submit", event_route::args::text},
    // The widget's own handlers (spec/44_game_ui section 8.1).
    {key_t{"ui_click"}, "on_click", event_route::args::pointer},
    {key_t{"ui_toggle"}, "on_toggle", event_route::args::value},
    {key_t{"ui_submit"}, "on_submit", event_route::args::text},
    {key_t{"ui_scrolled"}, "on_scrolled", event_route::args::value},
    {key_t{"sight_visible"}, "on_became_visible", event_route::args::none},
    {key_t{"sight_hidden"}, "on_became_hidden", event_route::args::none},
    {key_t{"level_changed"}, "on_level_changed", event_route::args::value},
    {key_t{"falling"}, "on_falling", event_route::args::none},
    {key_t{"landed"}, "on_landed", event_route::args::value},
};

std::string key_name(key_t k) {
  if (auto s = lookup_registered_key_name(k.id))
    return *s;
  return std::to_string(k.id);
}

/// Attach one `_param_attributes()` tuple (genie_module.py), already
/// validated there: (name, arguments...).
void add_param_attribute(field& f, py_Ref tuple) {
  const std::string_view name = py_tostr(py_tuple_getitem(tuple, 0));
  auto text = [&](int i) {
    return std::string{py_tostr(py_tuple_getitem(tuple, i))};
  };
  auto number = [&](int i) {
    return static_cast<double>(py_tofloat(py_tuple_getitem(tuple, i)));
  };
  if (name == "hint") {
    f.addAttribute(attr<Description>(text(1)));
  } else if (name == "category") {
    f.addAttribute(attr<Category>(text(1)));
  } else if (name == "range") {
    f.addAttribute(attr<Range>(number(1), number(2)));
  } else if (name == "step") {
    f.addAttribute(attr<Step>(number(1)));
  } else if (name == "options") {
    py_Ref options = py_tuple_getitem(tuple, 1);
    Enum::table table;
    for (int i = 0; i < py_list_len(options); ++i) {
      py_Ref option = py_list_getitem(options, i);
      table.emplace_back(
          py_tostr(py_tuple_getitem(option, 0)),
          static_cast<std::int32_t>(py_toint(py_tuple_getitem(option, 1))));
    }
    f.addAttribute(attr<Enum>(std::move(table)));
  } else if (name == "color") {
    f.addAttribute(attr<ColorField>());
  } else if (name == "multiline") {
    f.addAttribute(attr<Multiline>(
        static_cast<std::int32_t>(py_toint(py_tuple_getitem(tuple, 1)))));
  } else if (name == "angle") {
    f.addAttribute(attr<wish::Angle>());
  } else if (name == "hidden") {
    f.addAttribute(attr<Hidden>());
  }
}

/// Python stack hygiene for host-side calls: remembers the stack top and
/// unwinds to it (clearing any pending exception, which callers have already
/// captured with take_error()) when it goes out of scope. Never used inside
/// a native function that is raising.
struct stack_mark {
  py_StackRef p0 = py_peek(0);
  stack_mark() = default;
  stack_mark(const stack_mark&) = delete;
  stack_mark& operator=(const stack_mark&) = delete;
  ~stack_mark() {
    py_clearexc(p0);
  }
};

void push_dynamic_as_dict(py_OutRef out, const dynamic* d) {
  py_newdict(out);
  if (d == nullptr)
    return;
  d->forEach([&](key_t k, const field& f) {
    if (k.id == dynamic::CLASS || k.id == dynamic::NAMESPACE ||
        k.id == dynamic::PARENT)
      return;
    py_Ref v = py_pushtmp();
    script_bridge::to_python(f, v);
    py_dict_setitem_by_str(out, key_name(k).c_str(), v);
    py_pop();
  });
}

std::vector<std::string> split_hosts(const std::string& list) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : list + ",") {
    if (c == ',' || c == ' ') {
      if (!cur.empty())
        out.push_back(cur);
      cur.clear();
    } else {
      cur += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
  }
  return out;
}

std::string url_host(const std::string& url) {
  auto scheme = url.find("://");
  if (scheme == std::string::npos)
    return {};
  std::string rest = url.substr(scheme + 3);
  std::string host = rest.substr(0, rest.find_first_of("/:?#"));
  std::transform(host.begin(), host.end(), host.begin(), [](unsigned char c) {
    return std::tolower(c);
  });
  return host;
}

/// What genie.open_url() accepts: http(s) with a host, printable characters
/// only. Nothing else may reach the system, e.g. `file:` or an option.
/// The groups of settings scripts may read: not those with tokens, folders and
/// allowed hosts. "game" is the game's own.
bool is_script_setting(const std::string& path) {
  for (const char* group : {"game.", "video.", "render.", "audio.", "controls."})
    if (path.rfind(group, 0) == 0)
      return true;
  return false;
}

/// The bool, number or string at dotted @p path of the configuration as JSON;
/// "null" when it is not set or is something else.
std::string config_scalar_json(const std::string& path) {
  const dynamic* group = &config::root();
  size_t start = 0;
  for (size_t dot; (dot = path.find('.', start)) != std::string::npos; start = dot + 1) {
    const auto* child = group->findField<dynamic_ptr>(key_t{path.substr(start, dot - start)});
    if (!child || !*child)
      return "null";
    group = child->get();
  }
  const field* f = group->findField(key_t{path.substr(start)});
  if (!f)
    return "null";
  nlohmann::json out;
  if (const auto* b = f->get<bool>())
    out = *b;
  else if (const auto* i = f->get<int32_t>())
    out = *i;
  else if (const auto* s = f->get<std::string>())
    out = *s;
  else if (const auto* x = f->get<float>())
    out = *x;
  return out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

bool is_web_address(const std::string& url) {
  std::string scheme = url.substr(0, url.find("://"));
  std::transform(scheme.begin(), scheme.end(), scheme.begin(), [](unsigned char c) { return std::tolower(c); });
  if ((scheme != "http" && scheme != "https") || url_host(url).empty() || url.size() > 2048)
    return false;
  return std::none_of(url.begin(), url.end(), [](unsigned char c) {
    return c <= 0x20 || c == 0x7f || std::strchr("\"'<>\\^`{|}", c) != nullptr;
  });
}

} // namespace

// ── impl ─────────────────────────────────────────────────────────────────────

struct script_runtime::impl
    : script_bridge_host,
      std::enable_shared_from_this<script_runtime::impl> {
  struct param_desc {
    std::string name;
    std::string kind;
    /// A parameter's default carries its Inspector attributes.
    field default_value;
    key_t key{0U}; ///< of the name, in a slot's params
  };

  /// Base class of a Behaviour: genie.Behaviour, ServerBehaviour or
  /// OwnerBehaviour.
  enum class script_role { any = 0, server = 1, owner = 2 };

  struct class_rec {
    std::int64_t handle = 0; ///< retained class object
    std::string name;
    std::set<std::string> callbacks;
    int stuck = 0; ///< So many of its instances were stopped in an endless loop.
    /// Membership of the two callbacks looked up every tick.
    bool ticks = false;
    bool late_ticks = false;
    std::vector<param_desc> params;
    /// Where instances exist (spec/39_networking section 12.1).
    script_role role = script_role::any;
    /// Declared NetVars (section 12.3); kind "object" holds a net ref.
    std::vector<param_desc> netvars;
    /// `@genie.rpc` methods (section 12.4).
    std::set<std::string> rpcs;
  };

  struct module_rec {
    std::string path;
    std::int32_t revision = -1;
    const void* asset_identity = nullptr;
    std::string module_name;
    bool ok = false;
    std::string error;
    std::map<std::string, std::shared_ptr<class_rec>>
        classes; ///< by requested class_name
  };

  enum class inst_state { ok, faulted, compile_error };

  struct instance_rec {
    std::uint32_t key = 0;
    key_t scene{0U};
    std::uint32_t object_id = 0;
    int32_t slot = 0;
    std::string object_name;
    std::string script;
    std::string class_name;
    std::int32_t revision = -1;
    std::shared_ptr<class_rec> cls;
    /// The value last applied of each of cls->params, in their order.
    std::vector<field> applied_params;
    std::int64_t handle = 0; ///< retained Python instance
    inst_state state = inst_state::ok;
    bool enabled = true;
    bool started = false;
    bool seen = false;
    std::string error;
    std::vector<coroutine_id> coroutines;
    std::set<std::int64_t> generators;
    std::vector<subscription_id> subscriptions;
    dynamic_ptr snapshot;
  };

  using inst_key = std::tuple<std::uint32_t, std::uint32_t, int32_t>;

  struct object_entry {
    std::weak_ptr<dynamic> obj;
    key_t scene{0U};
  };

  struct pending_message {
    std::uint32_t object_id;
    std::string name;
    dynamic_ptr params;
    int32_t slot = -1; ///< -1: every slot (send); otherwise one slot (call)
    bool rpc = false; ///< a remote call: only `@genie.rpc` methods run
    int32_t sender = 0; ///< remote call: the calling peer
  };

  /// An engine event for an object whose scripts have not started yet.
  struct early_event {
    const event_route* route;
    event what;
  };

  /// One NetVar of an object (spec/39_networking section 12.3).
  struct netvar_desc {
    std::string kind;
    script_role role = script_role::any;
    int32_t slot = 0;
  };

  struct pending_request {
    std::future<wish::net::http_response> result;
    std::uint32_t inst = 0;
    std::int64_t callback = 0;
  };

  script_services svc;
  script_limits limits;
  std::recursive_mutex mutex;
  std::shared_ptr<script_vm> vm;
  bool vm_failed = false;

  std::map<std::string, std::shared_ptr<module_rec>> modules;
  /// Revision of each script file when its module was loaded, by `import` or
  /// for an object.
  std::map<std::string, std::int32_t> imported_revisions;
  std::map<inst_key, std::shared_ptr<instance_rec>> instances;
  std::unordered_map<std::uint32_t, std::weak_ptr<instance_rec>> by_key;
  std::unordered_map<std::uint32_t, std::vector<std::shared_ptr<instance_rec>>>
      by_object;
  /// Objects whose scripts are still to be created: made by a script since
  /// the last reconcile, or a script asset is loading. Messages and engine
  /// events to them wait for on_start() instead of getting lost.
  std::unordered_set<std::uint32_t> awaiting_scripts;
  bool spawned = false; ///< a script made objects whose scripts have not started
  std::unordered_map<std::uint32_t, object_entry> objects;
  std::vector<std::uint32_t> object_order;
  /// The objects of the walked scenes that have a ScriptComponent, so a tick
  /// costs only the scripts while the structure is unchanged.
  struct script_holder {
    std::weak_ptr<dynamic> obj;
    key_t scene{0U};
    std::uint32_t id = 0;
  };
  std::vector<script_holder> holders;
  std::uint64_t walked_stamp = 0; ///< walk_stamp() of the last walk
  bool walk_stale = true; ///< `objects` was edited since the last walk
  std::uint64_t walks = 0; ///< full walks, for tests
  std::uint32_t next_inst_key = 1;
  std::int64_t next_handle = 1;

  std::vector<pending_message> messages;
  std::vector<early_event> early_events; ///< In the order they came.
  std::set<std::uint32_t> pending_destroy;
  /// Objects a save restore attached: on_restore after their on_start
  /// (spec/43_persistence section 6.3).
  std::set<std::uint32_t> pending_restore;
  struct scene_load {
    std::string path;
    key_t name;
    key_t asked_by; ///< Scene of the script that called genie.scene.load().
  };
  std::vector<scene_load> pending_loads;
  std::vector<key_t> pending_unloads;
  std::set<std::string> pending_reload;
  bool reload_all = false;
  std::vector<subscription_id> route_subscriptions;
  channel_set published;
  std::vector<pending_request> requests;

  float dt = 0.0f;
  float unscaled_dt = -1.0f; ///< < 0: same as dt (set_unscaled_dt())
  double time = 0.0;
  std::int64_t frame = 0;
  double slow_told = -kSlowTellSeconds; ///< time of the last warning about slow scripts
  py_GlobalRef internal = nullptr; ///< the `_genie` module
  py_GlobalRef api = nullptr; ///< the `genie` module
  key_t current_scene{0U}; ///< scene of the running script
  std::uint32_t current_instance = 0; ///< key of the running script
  /// Callback invoke() is running (script debugger frame label).
  const char* current_callback = nullptr;
#if GENIE_ENABLE_SCRIPT_DEBUGGER
  script_runtime::debug_hooks dbg_hooks; ///< spec/58_script_debugger
#endif
  int pointer_listeners = 0; ///< instances with pointer callbacks
  int32_t rpc_sender = 0; ///< peer of the remote call running, or 0
  /// NetVars by object id, rebuilt by reconcile().
  std::unordered_map<std::uint32_t, std::map<std::string, netvar_desc>> netvars;
  /// Slots whose NetVar names clash with an earlier slot's, and why.
  std::map<inst_key, std::string> netvar_conflicts;
  /// NetVar values scripts last saw (on_net_changed).
  std::unordered_map<std::uint32_t, std::map<std::string, field>> net_seen;
  /// The network manager the hooks are installed on.
  std::weak_ptr<network_manager> hooked_net;
  py_Type netvars_type = 0;

  impl(script_services s, script_limits l) : svc(std::move(s)), limits(l) {}

  // ── per-VM lookup for native functions ──────────────────────────────────

  static std::array<impl*, kMaxVms>& registry() {
    static std::array<impl*, kMaxVms> r{};
    return r;
  }
  static impl* current() {
    int i = py_currentvm();
    return (i > 0 && i < kMaxVms) ? registry()[i] : nullptr;
  }

  // ── bridge host ──────────────────────────────────────────────────────────

  dynamic_ptr find_object(std::uint32_t id) override {
    auto it = objects.find(id);
    if (it == objects.end())
      return dynamic_ptr{nullptr};
    return dynamic_ptr{it->second.obj.lock()};
  }

  /// One ScriptComponent slot found in the scene tree (reconcile).
  struct desired_slot {
    inst_key key;
    key_t scene;
    std::uint32_t object_id;
    std::string object_name;
    int32_t slot;
    dynamic_ptr slot_data;
  };

  // ── network roles (spec/39_networking section 12) ────────────────────────

  /// The live network manager, or null when there is none.
  std::shared_ptr<network_manager> net() const {
    return svc.network ? svc.network() : nullptr;
  }

  /// A network session exists.
  bool net_active() const {
    auto nm = net();
    return nm && nm->active();
  }

  bool net_is_host() const {
    auto nm = net();
    return !nm || nm->is_host();
  }

  int32_t net_local_peer() const {
    auto nm = net();
    return nm && nm->active() ? nm->local_peer() : 1;
  }

  /// Whether instances of @p cls run for object @p object_id on this app.
  bool role_allows(const class_rec& cls, std::uint32_t object_id) {
    if (cls.role == script_role::any)
      return true;
    auto nm = net();
    if (!nm || !nm->active())
      return true; // offline: all three run
    if (cls.role == script_role::server)
      return nm->is_host();
    auto it = objects.find(object_id);
    auto o = it == objects.end() ? nullptr : it->second.obj.lock();
    auto* obj = dynamic_cast<object*>(o.get());
    return obj == nullptr || nm->is_owner(*obj);
  }

  /// role_allows() for an object that may not be indexed yet.
  bool role_allows_on(const class_rec& cls, const object& obj) {
    if (cls.role == script_role::any)
      return true;
    auto nm = net();
    if (!nm || !nm->active())
      return true;
    return cls.role == script_role::server ? nm->is_host() : nm->is_owner(obj);
  }

  /// Install the NetVar-role and remote-call hooks on the session's network
  /// manager (again when it was replaced).
  void hook_net() {
    auto nm = net();
    if (!nm || nm == hooked_net.lock())
      return;
    hooked_net = nm;
    std::weak_ptr<impl> weak = weak_from_this();
    nm->set_netvar_role([weak](const object& obj, key_t name) -> std::uint8_t {
      auto self = weak.lock();
      return self ? self->netvar_role_of(obj, name) : 0;
    });
    nm->set_rpc_handler([weak](object& target, const std::string& name, dynamic_ptr args, std::uint8_t sender) {
      if (auto self = weak.lock())
        self->queue_rpc(target, name, std::move(args), sender);
    });
  }

  std::uint8_t netvar_role_of(const object& obj, key_t name) {
    std::lock_guard lock(mutex);
    auto it = netvars.find(obj.id().id);
    if (it == netvars.end())
      return 0;
    auto jt = it->second.find(key_name(name));
    return jt == it->second.end() ? 0 : static_cast<std::uint8_t>(jt->second.role);
  }

  // ── NetVar storage (spec/39_networking section 12.3) ──────────────────────

  static key_t net_key(const std::string& name) {
    key_t k{name};
    register_key_name(k.id, name);
    return k;
  }

  /// The object's NetVar map (ScriptComponent `"net"`), created on demand.
  static dynamic* net_map_of(object& obj, bool create) {
    component* sc = obj.find_component(key_t{"ScriptComponent"});
    if (sc == nullptr)
      return nullptr;
    auto* f = sc->findField<dynamic_ptr>("net"_key);
    if (f && *f)
      return f->get();
    if (!create)
      return nullptr;
    dynamic_ptr map{key_t{0U}, {}};
    (*sc)["net"_key] = map;
    return map.get();
  }

  /// A networked object as a net reference ([origin, serial]); offline,
  /// [0, local id]. False when @p obj is not networked.
  bool object_net_ref(const object& obj, std::vector<std::int32_t>& out) {
    auto nm = net();
    if (nm && nm->active()) {
      const net_id id = nm->id_of(obj);
      if (!id.valid())
        return false;
      out = {static_cast<std::int32_t>(id.origin), static_cast<std::int32_t>(id.serial)};
      return true;
    }
    if (const_cast<object&>(obj).find_component(key_t{"NetworkComponent"}) == nullptr)
      return false;
    out = {0, static_cast<std::int32_t>(obj.id().id)};
    return true;
  }

  /// The live object a net reference names, or null.
  dynamic_ptr resolve_net_ref(const std::vector<std::int32_t>& ref) {
    if (ref.size() != 2)
      return dynamic_ptr{nullptr};
    std::uint32_t local = 0;
    auto nm = net();
    if (nm && nm->active()) {
      object* obj = nm->object_of(net_id{static_cast<std::uint32_t>(ref[0]), static_cast<std::uint32_t>(ref[1])});
      local = obj ? obj->id().id : 0;
    } else if (ref[0] == 0) {
      local = static_cast<std::uint32_t>(ref[1]);
    }
    return local == 0 ? dynamic_ptr{nullptr} : find_object(local);
  }

  /// Push a stored NetVar value as Python.
  void push_netvar(const field& value, const std::string& kind, py_OutRef out) {
    if (kind == "object") {
      dynamic_ptr target = value.is<std::vector<std::int32_t>>()
          ? resolve_net_ref(value.as<std::vector<std::int32_t>>())
          : dynamic_ptr{nullptr};
      auto* obj = dynamic_cast<object*>(target.get());
      if (obj != nullptr)
        script_bridge::push_object_ref(out, obj->id().id);
      else
        py_newnone(out);
      return;
    }
    script_bridge::to_python(value, out);
  }

  /// A Python value as a NetVar of @p kind; false with a TypeError.
  bool netvar_from_python(py_Ref value, const std::string& kind, const std::string& name, field& out) {
    const auto bad = [&]() {
      return TypeError("NetVar '%s' holds a %s", name.c_str(), kind.c_str());
    };
    if (kind == "bool") {
      if (!py_isbool(value))
        return bad();
      out = field{py_tobool(value)};
    } else if (kind == "int") {
      if (!py_isint(value) || py_isbool(value))
        return bad();
      out = field{static_cast<std::int32_t>(py_toint(value))};
    } else if (kind == "float") {
      if (py_isbool(value) || !(py_isint(value) || py_isfloat(value)))
        return bad();
      out = field{static_cast<float>(py_isint(value) ? static_cast<double>(py_toint(value)) : py_tofloat(value))};
    } else if (kind == "str") {
      if (!py_isstr(value))
        return bad();
      out = field{std::string{py_tostr(value)}};
    } else if (kind == "vec2") {
      if (!py_istype(value, tp_vec2))
        return bad();
      c11_vec2 v = py_tovec2(value);
      out = field{std::vector<float>{v.data[0], v.data[1]}};
    } else if (kind == "vec3") {
      if (!py_istype(value, tp_vec3))
        return bad();
      c11_vec3 v = py_tovec3(value);
      out = field{std::vector<float>{v.data[0], v.data[1], v.data[2]}};
    } else if (kind == "object") {
      if (py_isnone(value)) {
        out = field{std::vector<std::int32_t>{}};
        return true;
      }
      dynamic_ptr target = script_bridge::is_ref(value) ? script_bridge::ref_target(value) : dynamic_ptr{nullptr};
      auto* obj = dynamic_cast<object*>(target.get());
      if (obj == nullptr)
        return bad();
      std::vector<std::int32_t> ref;
      if (!object_net_ref(*obj, ref))
        return ValueError("NetVar '%s': the object is not networked", name.c_str());
      out = field{std::move(ref)};
    } else {
      return bad();
    }
    return true;
  }

  static bool same_value(const field& a, const field& b) {
    if (a.index() != b.index())
      return false;
    if (a.is<bool>())
      return a.as<bool>() == b.as<bool>();
    if (a.is<std::int32_t>())
      return a.as<std::int32_t>() == b.as<std::int32_t>();
    if (a.is<float>())
      return std::memcmp(&a.as<float>(), &b.as<float>(), sizeof(float)) == 0;
    if (a.is<std::string>())
      return a.as<std::string>() == b.as<std::string>();
    if (a.is<std::vector<float>>())
      return a.as<std::vector<float>>() == b.as<std::vector<float>>();
    if (a.is<std::vector<std::int32_t>>())
      return a.as<std::vector<std::int32_t>>() == b.as<std::vector<std::int32_t>>();
    return a.is<std::monostate>();
  }

  /// Rebuild the NetVar table from @p desired and add missing entries with
  /// their declared defaults (a joiner keeps the values it received).
  void collect_netvars(const std::vector<desired_slot>& desired) {
    netvars.clear();
    netvar_conflicts.clear();
    for (const desired_slot& d : desired) {
      const std::string script = d.slot_data->get_as<std::string>("script"_key);
      if (script.empty())
        continue;
      std::string err;
      bool pending = false;
      auto mod = module_for(script, &err, &pending);
      if (!mod || !mod->ok)
        continue;
      auto cls = class_for(*mod, d.slot_data->get_as<std::string>("class_name"_key), &err);
      if (!cls || cls->netvars.empty())
        continue;
      auto& vars = netvars[d.object_id];
      auto o = find_object(d.object_id);
      auto* obj = dynamic_cast<object*>(o.get());
      dynamic* map = obj ? net_map_of(*obj, true) : nullptr;
      for (const param_desc& nv : cls->netvars) {
        auto it = vars.find(nv.name);
        if (it != vars.end()) {
          netvar_conflicts[d.key] =
              "NetVar '" + nv.name + "' is also declared by slot " + std::to_string(it->second.slot);
          continue;
        }
        vars[nv.name] = netvar_desc{nv.kind, cls->role, d.slot};
        const key_t k = net_key(nv.name);
        if (map && map->findField(k) == nullptr)
          (*map)[k] = nv.default_value;
      }
    }
  }

  /// on_net_changed(name, old, new) for NetVars changed by anything but this
  /// app's scripts (a remote value, RMI).
  void detect_net_changes() {
    for (auto it = net_seen.begin(); it != net_seen.end();)
      it = netvars.count(it->first) ? std::next(it) : net_seen.erase(it);
    for (auto& [oid, vars] : netvars) {
      auto o = find_object(oid);
      auto* obj = dynamic_cast<object*>(o.get());
      dynamic* map = obj ? net_map_of(*obj, false) : nullptr;
      if (!map)
        continue;
      auto& seen = net_seen[oid];
      for (auto& [name, desc] : vars) {
        const field* cur = map->findField(net_key(name));
        if (!cur)
          continue;
        auto st = seen.find(name);
        if (st == seen.end()) {
          seen.emplace(name, *cur);
          continue;
        }
        if (same_value(st->second, *cur))
          continue;
        const field old = st->second;
        const field now = *cur;
        st->second = now;
        auto bo = by_object.find(oid);
        if (bo == by_object.end())
          continue;
        auto targets = bo->second;
        const std::string kind = desc.kind;
        const std::string var = name;
        for (auto& inst : targets) {
          if (inst->state != inst_state::ok || !inst->cls || !inst->cls->callbacks.count("on_net_changed"))
            continue;
          invoke(*inst, "on_net_changed", [&] {
            py_newstr(py_pushtmp(), var.c_str());
            push_netvar(old, kind, py_pushtmp());
            push_netvar(now, kind, py_pushtmp());
            return 3;
          });
        }
      }
    }
  }

  // ── Remote calls (spec/39_networking section 12.4) ───────────────────────

  /// Check remote-call arguments and turn object refs into net refs; false
  /// with a Python exception.
  bool to_rpc_args(const dynamic* params, dynamic_ptr& out) {
    out = dynamic_ptr{key_t{0U}, {}};
    if (params == nullptr)
      return true;
    std::string bad;
    params->forEach([&](key_t k, const field& f) {
      if (!bad.empty() || k.id == dynamic::CLASS || k.id == dynamic::NAMESPACE || k.id == dynamic::PARENT)
        return;
      const bool plain = f.is<std::monostate>() || f.is<bool>() || f.is<std::int32_t>() || f.is<float>() ||
          f.is<std::string>() ||
          (f.is<std::vector<float>>() && (f.as<std::vector<float>>().size() == 2 || f.as<std::vector<float>>().size() == 3));
      if (plain) {
        (*out)[k] = f;
        return;
      }
      if (f.is<dynamic_ptr>()) {
        if (auto* obj = dynamic_cast<object*>(f.as<dynamic_ptr>().get())) {
          std::vector<std::int32_t> ref;
          if (!object_net_ref(*obj, ref)) {
            bad = "argument '" + key_name(k) + "' is an object that is not networked";
            return;
          }
          dynamic_ptr marker{key_t{0U}, {}};
          (*marker)["__net_ref__"_rkey] = ref;
          (*out)[k] = marker;
          return;
        }
      }
      bad = "argument '" + key_name(k) +
          "' of a remote call must be bool, int, float, str, vec2, vec3, None or a networked object";
    });
    if (!bad.empty())
      return TypeError("%s", bad.c_str());
    return true;
  }

  /// Turn net refs of received arguments back into objects (None when gone).
  void from_rpc_args(dynamic& args) {
    std::vector<key_t> refs;
    args.forEach([&](key_t k, const field& f) {
      if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>() && f.as<dynamic_ptr>()->findField("__net_ref__"_key))
        refs.push_back(k);
    });
    for (key_t k : refs) {
      const auto ref = args[k].as<dynamic_ptr>()->get_as<std::vector<std::int32_t>>("__net_ref__"_key, {});
      dynamic_ptr target = resolve_net_ref(ref);
      if (target)
        args[k] = target;
      else
        args[k] = field{};
    }
  }

  /// Peers a `genie.send` of @p name on @p obj must reach: the host or the
  /// owner, for `@rpc` methods of classes with no instance here.
  std::set<std::uint8_t> rpc_destinations(object& obj, const std::string& name, network_manager& nm) {
    std::set<std::uint8_t> out;
    auto* sc = dynamic_cast<script_component*>(obj.find_component(key_t{"ScriptComponent"}));
    if (sc == nullptr)
      return out;
    for (int32_t i = 0; i < sc->slot_count(); ++i) {
      dynamic_ptr slot = sc->slot(i);
      if (!slot)
        continue;
      const std::string script = slot->get_as<std::string>("script"_key);
      if (script.empty())
        continue;
      std::string err;
      bool pending = false;
      auto mod = module_for(script, &err, &pending);
      if (!mod || !mod->ok)
        continue;
      auto cls = class_for(*mod, slot->get_as<std::string>("class_name"_key), &err);
      if (!cls || !cls->rpcs.count(name) || role_allows_on(*cls, obj))
        continue;
      out.insert(cls->role == script_role::server ? std::uint8_t{1} : nm.owner_peer(obj));
    }
    return out;
  }

  void queue_rpc(object& target, const std::string& name, dynamic_ptr args, std::uint8_t sender) {
    std::lock_guard lock(mutex);
    if (args)
      from_rpc_args(*args);
    if (messages.size() >= 4096) {
      log_warning(kLogComponent, "remote call '" + name + "' dropped: too many queued messages");
      return;
    }
    pending_message m{target.id().id, name, std::move(args)};
    m.rpc = true;
    m.sender = sender;
    messages.push_back(std::move(m));
  }

  /// The NetVar proxy type's userdata.
  struct netvars_ud {
    std::uint32_t object_id = 0;
  };

  bool push_net_proxy(py_OutRef out, std::uint32_t object_id) override {
    if (netvars_type == 0)
      return false;
    auto* ud = static_cast<netvars_ud*>(py_newobject(out, netvars_type, 0, sizeof(netvars_ud)));
    ud->object_id = object_id;
    return true;
  }

  /// The NetVar @p name of the proxy's object, or raise AttributeError.
  const netvar_desc* netvar_of(std::uint32_t object_id, const std::string& name) {
    auto it = netvars.find(object_id);
    if (it == netvars.end())
      return nullptr;
    auto jt = it->second.find(name);
    return jt == it->second.end() ? nullptr : &jt->second;
  }

  bool netvar_get(std::uint32_t object_id, const std::string& name) {
    const netvar_desc* d = netvar_of(object_id, name);
    if (d == nullptr)
      return py_exception(tp_AttributeError, "the object has no NetVar '%s'", name.c_str());
    auto o = find_object(object_id);
    auto* obj = dynamic_cast<object*>(o.get());
    dynamic* map = obj ? net_map_of(*obj, false) : nullptr;
    const field* f = map ? map->findField(net_key(name)) : nullptr;
    if (f == nullptr) {
      py_newnone(py_retval());
      return true;
    }
    push_netvar(*f, d->kind, py_retval());
    return true;
  }

  bool netvar_set(std::uint32_t object_id, const std::string& name, py_Ref value) {
    const netvar_desc* d = netvar_of(object_id, name);
    if (d == nullptr)
      return py_exception(tp_AttributeError, "the object has no NetVar '%s'", name.c_str());
    auto o = find_object(object_id);
    auto* obj = dynamic_cast<object*>(o.get());
    if (obj == nullptr)
      return RuntimeError("DeadRefError: the object no longer exists");
    auto nm = net();
    if (nm && nm->active()) {
      const bool allowed = d->role == script_role::server ? nm->is_host()
          : d->role == script_role::owner                 ? nm->is_owner(*obj)
                                                          : nm->is_authority(*obj);
      if (!allowed)
        return py_exception(tp_PermissionError, "NetVar '%s' can only be written by %s", name.c_str(),
            d->role == script_role::server ? "the network host"
                : d->role == script_role::owner ? "the object's owner"
                                                : "the object's authority");
    }
    field converted;
    if (!netvar_from_python(value, d->kind, name, converted))
      return false;
    dynamic* map = net_map_of(*obj, true);
    if (map == nullptr)
      return RuntimeError("the object has no ScriptComponent");
    net_seen[object_id][name] = converted; // a local write: no on_net_changed
    (*map)[net_key(name)] = std::move(converted);
    return true;
  }

  // ── setup / teardown ─────────────────────────────────────────────────────

  void subscribe_routes() {
    if (!svc.events)
      return;
    std::weak_ptr<impl> weak = weak_from_this();
    for (const event_route& r : kRoutes) {
      const event_route* route = &r;
      route_subscriptions.push_back(
          svc.events->subscribe(r.channel, [weak, route](const event& e) {
            if (auto self = weak.lock())
              self->on_engine_event(*route, e);
          }));
    }
    // Save events go to every script that defines the callback.
    for (key_t channel : save_channels()) {
      route_subscriptions.push_back(svc.events->subscribe(channel, [weak](const event& e) {
        if (auto self = weak.lock())
          self->on_save_event(e);
      }));
    }
    // Language changes go to every script that defines on_language_changed.
    route_subscriptions.push_back(svc.events->subscribe("language_changed"_key, [weak](const event& e) {
      if (auto self = weak.lock())
        self->on_language_event(e);
    }));
    // Load events are not about one object: every script that asks gets them.
    for (key_t channel : scene_load_channels()) {
      route_subscriptions.push_back(svc.events->subscribe(channel, [weak](const event& e) {
        if (auto self = weak.lock())
          self->on_load_event(e);
      }));
    }
  }

  void on_save_event(const event& e) {
    std::lock_guard lock(mutex);
    if (!vm || !e.params || e.channel == "game_load_progress"_key)
      return;
    const bool saved = e.channel == "game_save_finished"_key || e.channel == "game_save_failed"_key;
    const char* callback = saved ? "on_game_saved" : "on_game_loaded";
    const std::string slot = e.params->get_as<std::string>("slot"_key, std::string{});
    std::string error = e.params->get_as<std::string>("error"_key, std::string{});
    if (e.channel == "game_load_cancelled"_key)
      error = "cancelled";
    const bool failed = e.channel == "game_save_failed"_key || e.channel == "game_load_failed"_key ||
        e.channel == "game_load_cancelled"_key;
    std::vector<std::shared_ptr<instance_rec>> targets;
    for (auto& [k, inst] : instances)
      if (inst->state == inst_state::ok && inst->enabled && inst->cls && inst->cls->callbacks.count(callback))
        targets.push_back(inst);
    for (auto& inst : targets) {
      invoke(*inst, callback, [&] {
        py_newstr(py_pushtmp(), slot.c_str());
        if (failed)
          py_newstr(py_pushtmp(), error.c_str());
        else
          py_newnone(py_pushtmp());
        return 2;
      });
    }
  }

  void on_language_event(const event& e) {
    std::lock_guard lock(mutex);
    if (!vm || !e.params)
      return;
    const std::string language = e.params->get_as<std::string>("language"_key, std::string{});
    std::vector<std::shared_ptr<instance_rec>> targets;
    for (auto& [k, inst] : instances)
      if (inst->state == inst_state::ok && inst->enabled && inst->cls &&
          inst->cls->callbacks.count("on_language_changed"))
        targets.push_back(inst);
    for (auto& inst : targets) {
      invoke(*inst, "on_language_changed", [&] {
        py_newstr(py_pushtmp(), language.c_str());
        return 1;
      });
    }
  }

  void on_load_event(const event& e) {
    std::lock_guard lock(mutex);
    if (!vm || !e.params)
      return;
    const char* callback = e.channel == "scene_load_started"_key ? "on_load_started"
        : e.channel == "scene_load_progress"_key                 ? "on_load_progress"
                                                                 : "on_load_finished";
    // _rkey: the dict's keys must be readable names on the Python side.
    dynamic info;
    for (key_t k : {"name"_rkey, "path"_rkey, "stage"_rkey, "previous"_rkey, "error"_rkey})
      info[k] = e.params->get_as<std::string>(k, std::string{});
    info["progress"_rkey] = e.channel == "scene_load_finished"_key ? 1.0f
                                                                   : e.params->get_as<float>("progress"_key, 0.0f);
    if (e.channel == "scene_load_cancelled"_key)
      info["error"_rkey] = std::string{"cancelled"};
    std::vector<std::shared_ptr<instance_rec>> targets;
    for (auto& [k, inst] : instances) {
      if (inst->state == inst_state::ok && inst->enabled && inst->cls && inst->cls->callbacks.count(callback))
        targets.push_back(inst);
    }
    for (auto& inst : targets) {
      invoke(*inst, callback, [&] {
        push_dynamic_as_dict(py_pushtmp(), &info);
        return 1;
      });
    }
  }

  void shutdown() {
    std::lock_guard lock(mutex);
    destroy_all(/*call_callbacks=*/false);
    if (svc.events) {
      for (subscription_id id : route_subscriptions)
        svc.events->unsubscribe(id);
    }
    route_subscriptions.clear();
    if (vm) {
      script_vm::entry e(*vm);
      script_bridge::uninstall();
      registry()[vm->index()] = nullptr;
    }
    vm.reset();
  }

  bool ensure_vm() {
    if (vm)
      return true;
    if (vm_failed)
      return false;
    try {
      vm = script_vm::create(limits, [this](const std::string& dotted) {
        return resolve_import(dotted);
      });
    } catch (const std::exception& e) {
      vm_failed = true;
      log_error(
          kLogComponent,
          std::string{"scripting disabled for this session: "} + e.what());
      return false;
    }
    vm->set_print_sink([this](std::string_view line) {
      log_info(kLogComponent, line);
#if GENIE_ENABLE_SCRIPT_DEBUGGER
      if (dbg_hooks.output)
        dbg_hooks.output("stdout", std::string{line} + "\n");
#endif
    });
    registry()[vm->index()] = this;
    script_vm::entry e(*vm, script_vm::budget::load);
    internal = py_newmodule("_genie");
    script_bridge::install(internal, this);
    install_natives();
    py_newdict(py_emplacedict(internal, py_name("__handles__")));
    load_storage();
    api = py_newmodule("genie");
    if (!py_exec(kGenieModuleSource, "<genie>", EXEC_MODE, api)) {
      script_result r = e.take_error();
      log_error(
          kLogComponent, "failed to load the genie script module:\n" + r.error);
      vm_failed = true;
      return false;
    }
    return true;
  }

  // ── handles: Python objects kept alive for C++ ───────────────────────────

  py_Ref handles() {
    return py_getdict(internal, py_name("__handles__"));
  }
  std::int64_t retain(py_Ref value) {
    std::int64_t h = next_handle++;
    py_Ref tmp = py_pushtmp();
    py_assign(tmp, value);
    py_dict_setitem_by_int(handles(), h, tmp);
    py_pop();
    return h;
  }
  /// Copies handle @p h's object into @p out; false if released.
  bool fetch(std::int64_t h, py_OutRef out) {
    if (h == 0 || py_dict_getitem_by_int(handles(), h) != 1)
      return false;
    py_assign(out, py_retval());
    return true;
  }
  void release(std::int64_t h) {
    if (h != 0 && internal != nullptr)
      py_dict_delitem_by_int(handles(), h);
  }

  // ── imports and script sources ───────────────────────────────────────────

  /// Script asset @p path, created and loaded synchronously if needed.
  std::shared_ptr<script_asset> acquire(
      const std::string& path,
      std::string* error) {
    if (!svc.assets) {
      if (error)
        *error = "no asset manager";
      return nullptr;
    }
    try {
      auto found = std::dynamic_pointer_cast<script_asset>(
          svc.assets->find(path, key_t{"ScriptAsset"}));
      if (found) {
        if (found->state() == key_t{"loaded"})
          return found;
        if (found->state() == key_t{"failed"}) {
          if (error)
            *error = "script asset '" + path + "' failed to load";
          return nullptr;
        }
        return nullptr; // still loading: retry next tick
      }
      auto fresh = dynamic::instantiate<script_asset>(
          key_t{"genie"}, key_t{"ScriptAsset"});
      (*fresh)["path"_key] = path;
      std::filesystem::path file = svc.assets->file_path(path);
      if (!fresh->load_contents(file)) {
        if (error)
          *error = "cannot read script '" + path +
              "' (missing, larger than 1 MiB, or not UTF-8)";
        return nullptr;
      }
      return std::dynamic_pointer_cast<script_asset>(
          svc.assets->add(path, fresh));
    } catch (const std::exception& e) {
      if (error)
        *error = "script path '" + path + "' is not allowed: " + e.what();
      return nullptr;
    }
  }

  /// `import a.b` -> script asset "a/b.py"; packages are directories.
  std::optional<std::string> resolve_import(const std::string& dotted) {
    // module_for() finds the module again when an object uses the script.
    const auto source_of = [this](const std::shared_ptr<script_asset>& a, const std::string& file) {
      imported_revisions[file] = a->revision();
      return a->source();
    };
    std::string path = dotted;
    std::replace(path.begin(), path.end(), '.', '/');
    const std::string init = "/__init__";
    if (path.size() > init.size() &&
        path.compare(path.size() - init.size(), init.size(), init) == 0) {
      std::string dir = path.substr(0, path.size() - init.size());
      if (auto a = acquire(dir + "/__init__.py", nullptr))
        return source_of(a, dir + "/__init__.py");
      if (svc.assets) {
        try {
          if (vfs::is_directory(svc.assets->file_path(dir)))
            return std::string{};
        } catch (const std::exception&) {
        }
      }
      return std::nullopt;
    }
    if (auto a = acquire(path + ".py", nullptr))
      return source_of(a, path + ".py");
    return std::nullopt;
  }

  /**
   * @brief The module of script asset @p path: the one `import` uses, so a
   *        script is one module whoever loads it first.
   *
   * A script that no import statement reaches gets a private name: its path
   * is not made of identifiers, is too long, or hides behind a built-in
   * module, or it is a package's `__init__.py`.
   */
  std::string module_name_for(const std::string& path) {
    char hidden[32];
    std::snprintf(hidden, sizeof(hidden), "_script_%08x", key_t{path}.id);
    constexpr std::string_view suffix = ".py";
    if (!path.ends_with(suffix) || path.ends_with("__init__.py"))
      return hidden;
    std::string name = path.substr(0, path.size() - suffix.size());
    if (name.find('.') != std::string::npos)
      return hidden;
    std::replace(name.begin(), name.end(), '/', '.');
    const auto& allowed = script_vm::allowed_modules();
    if (!script_vm::valid_module_name(name) || std::find(allowed.begin(), allowed.end(), name) != allowed.end())
      return hidden;
    if (vm->has_module(name) && imported_revisions.count(path) == 0)
      return hidden; // a package directory, or a module the sandbox emptied
    return name;
  }

  // ── modules and classes ──────────────────────────────────────────────────

  std::shared_ptr<module_rec>
  module_for(const std::string& path, std::string* error, bool* pending) {
    std::string err;
    auto asset = acquire(path, &err);
    if (!asset) {
      if (err.empty()) {
        if (pending)
          *pending = true;
      } else if (error) {
        *error = err;
      }
      return nullptr;
    }
    auto& rec = modules[path];
    bool force = reload_all || pending_reload.count(path) > 0;
    if (rec && rec->revision == asset->revision() &&
        rec->asset_identity == asset.get() && !force)
      return rec;
    pending_reload.erase(path);
    auto fresh = std::make_shared<module_rec>();
    fresh->path = path;
    fresh->revision = asset->revision();
    fresh->asset_identity = asset.get();
    fresh->module_name = rec ? rec->module_name : module_name_for(path);
    // A script that another one imported first is used as it is.
    const auto imported = imported_revisions.find(path);
    const bool loaded = (!rec || !rec->ok) && !force && imported != imported_revisions.end() &&
        imported->second == fresh->revision && vm->has_module(fresh->module_name);
    script_result r;
    r.ok = true;
    if (!loaded)
      r = vm->reload(asset->source(), path, fresh->module_name);
    // From here on `import` finds this module.
    imported_revisions[path] = fresh->revision;
    fresh->ok = r.ok;
    fresh->error = r.error;
    if (!r.ok)
      log_error(kLogComponent, "error in script '" + path + "':\n" + r.error);
    if (rec && !fresh->ok) {
      // Hot reload with an error: keep running the old code (DESIGN 8.5).
      rec->error = fresh->error;
      rec->revision = fresh->revision;
      if (error)
        *error = fresh->error;
      return rec;
    }
    rec = fresh;
    if (!rec->ok && error)
      *error = rec->error;
    return rec;
  }

  std::shared_ptr<class_rec> class_for(
      module_rec& mod,
      const std::string& class_name,
      std::string* error) {
    auto it = mod.classes.find(class_name);
    if (it != mod.classes.end())
      return it->second;
    script_vm::entry e(*vm);
    stack_mark mark;
    py_GlobalRef module = py_getmodule(mod.module_name.c_str());
    py_Ref find = py_getdict(api, py_name("_find_behaviour"));
    if (module == nullptr || find == nullptr) {
      *error = "script module not loaded";
      return nullptr;
    }
    py_Ref argv = py_pushtmp();
    py_assign(argv, module);
    py_newstr(py_pushtmp(), class_name.c_str());
    if (!py_call(find, 2, argv)) {
      *error = e.take_error().error;
      return nullptr;
    }
    py_Ref list = py_pushtmp();
    py_assign(list, py_retval());
    int n = py_list_len(list);
    if (n != 1) {
      *error = n == 0 ? "no Behaviour subclass" +
              (class_name.empty() ? std::string{}
                                  : " named '" + class_name + "'") +
              " in '" + mod.path + "'"
                      : "several Behaviour subclasses in '" + mod.path +
              "': set the slot's class_name";
      return nullptr;
    }
    auto rec = std::make_shared<class_rec>();
    py_Ref cls = py_list_getitem(list, 0);
    rec->handle = retain(cls);
    rec->name = class_name;
    // Callbacks the class defines.
    py_Ref cbs_fn = py_getdict(api, py_name("_callbacks"));
    py_Ref cls_tmp = py_pushtmp();
    py_assign(cls_tmp, cls);
    if (py_call(cbs_fn, 1, cls_tmp)) {
      py_Ref names = py_retval();
      for (int i = 0; i < py_list_len(names); ++i)
        rec->callbacks.insert(py_tostr(py_list_getitem(names, i)));
    } else {
      e.take_error();
    }
    rec->ticks = rec->callbacks.count("on_tick") != 0;
    rec->late_ticks = rec->callbacks.count("on_late_tick") != 0;
    // Parameter schema.
    py_Ref schema_fn = py_getdict(api, py_name("_param_schema"));
    if (py_call(schema_fn, 1, cls_tmp)) {
      py_Ref list2 = py_pushtmp();
      py_assign(list2, py_retval());
      for (int i = 0; i < py_list_len(list2); ++i) {
        py_Ref t = py_list_getitem(list2, i);
        param_desc d;
        d.name = py_tostr(py_tuple_getitem(t, 0));
        // The Inspector and the scene file go from the key back to the name.
        register_key_name(hash(d.name.c_str()), d.name);
        d.key = key_t{d.name};
        d.kind = py_tostr(py_tuple_getitem(t, 1));
        script_bridge::from_python(py_tuple_getitem(t, 2), d.default_value);
        d.default_value.addAttribute(
            attr<DisplayName>(py_tostr(py_tuple_getitem(t, 3))));
        d.default_value.addAttribute(attr<Order>(i));
        py_Ref attributes = py_tuple_getitem(t, 4);
        for (int a = 0; a < py_list_len(attributes); ++a)
          add_param_attribute(d.default_value, py_list_getitem(attributes, a));
        rec->params.push_back(std::move(d));
      }
    } else {
      *error = e.take_error().error;
      release(rec->handle);
      return nullptr;
    }
    py_Ref role_fn = py_getdict(api, py_name("_role"));
    if (role_fn && py_call(role_fn, 1, cls_tmp)) {
      rec->role = static_cast<script_role>(py_toint(py_retval()));
    } else {
      e.take_error();
    }
    py_Ref netvar_fn = py_getdict(api, py_name("_netvar_schema"));
    if (py_call(netvar_fn, 1, cls_tmp)) {
      py_Ref list3 = py_pushtmp();
      py_assign(list3, py_retval());
      for (int i = 0; i < py_list_len(list3); ++i) {
        py_Ref t = py_list_getitem(list3, i);
        param_desc d;
        d.name = py_tostr(py_tuple_getitem(t, 0));
        d.kind = py_tostr(py_tuple_getitem(t, 1));
        if (d.kind == "object")
          d.default_value = field{std::vector<std::int32_t>{}};
        else
          script_bridge::from_python(py_tuple_getitem(t, 2), d.default_value);
        rec->netvars.push_back(std::move(d));
      }
    } else {
      *error = e.take_error().error;
      return nullptr;
    }
    py_Ref rpc_fn = py_getdict(api, py_name("_rpc_names"));
    if (py_call(rpc_fn, 1, cls_tmp)) {
      py_Ref list4 = py_pushtmp();
      py_assign(list4, py_retval());
      for (int i = 0; i < py_list_len(list4); ++i)
        rec->rpcs.insert(py_tostr(py_list_getitem(list4, i)));
    } else {
      e.take_error();
    }
    mod.classes[class_name] = rec;
    return rec;
  }

  // ── invoking script code ─────────────────────────────────────────────────

  /// Fault @p inst with @p error (DESIGN 8.4); never throws.
  void fault(instance_rec& inst, const std::string& error) {
    if (inst.state == inst_state::faulted)
      return;
    inst.state = inst_state::faulted;
    inst.error = error;
    std::string message = "script '" + inst.script + "' on object '" + inst.object_name +
        "' (slot " + std::to_string(inst.slot) + ") stopped:\n" + error;
    log_error(kLogComponent, message);
#if GENIE_ENABLE_SCRIPT_DEBUGGER
    if (dbg_hooks.output)
      dbg_hooks.output("stderr", message + "\n");
#endif
  }

  /// As above, for the exception that ended a VM entry. A class that gets
  /// stuck in several objects has an endless loop: then none of its instances
  /// runs on, or each would hold up the game as long again.
  void fault(instance_rec& inst, const script_result& r) {
    if (!r.timed_out || vm->heap_cap_hit()) {
      fault(inst, r.error);
      return;
    }
    fault(inst, r.error + "\nIt ran for " + std::to_string(limits.stop_ms()) +
        " ms without coming back (scripting.stuck_ms)");
    if (!inst.cls || ++inst.cls->stuck < kStuckObjects)
      return;
    for (auto& [k, other] : instances)
      if (other->cls == inst.cls)
        refuse_stuck(*other);
  }

  /// @brief Stops @p inst if its class got stuck too often.
  void refuse_stuck(instance_rec& inst) {
    if (inst.cls && inst.cls->stuck >= kStuckObjects)
      fault(inst, std::string{"stopped with the other objects of this script: it got stuck in "} +
          std::to_string(kStuckObjects));
  }

  /// @brief Warns now and then when the scripts of the frame that ends ran over
  ///        its budget. All of them have run.
  void tell_slow_scripts() {
    if (vm->frame_budget_remaining_ms() >= 0.0 || time - slow_told < kSlowTellSeconds)
      return;
    slow_told = time;
    log_warning(kLogComponent,
        "scripts took " + std::to_string(static_cast<int>(vm->frame_used_ms())) +
            " ms in one frame, more than their budget of " + std::to_string(limits.frame_ms) +
            " ms (scripting.frame_ms); the Performance panel shows which");
  }

  /// Records which instance is running, for natives that default to the
  /// caller's scene (spawn, load) or own callbacks (net requests).
  struct caller_scope {
    impl& rt;
    std::uint32_t prev_instance;
    key_t prev_scene;
    caller_scope(impl& r, const instance_rec& inst)
        : rt(r),
          prev_instance(r.current_instance),
          prev_scene(r.current_scene) {
      rt.current_instance = inst.key;
      rt.current_scene = inst.scene;
    }
    ~caller_scope() {
      rt.current_instance = prev_instance;
      rt.current_scene = prev_scene;
    }
  };

  /**
   * @brief Call method @p name of @p inst with arguments pushed by
   *        @p push_args (returns argc). Faults the instance on error.
   */
  template <typename F>
  bool invoke(instance_rec& inst, const char* name, F&& push_args) {
    if (inst.state != inst_state::ok || inst.handle == 0)
      return false;
    perf::attributed_scope perf_scope(perf::system_id::scripts, perf::attribution_kind::script, inst.script);
    script_vm::entry e(*vm);
    stack_mark mark;
    caller_scope caller(*this, inst);
    const char* previous_callback = current_callback;
    current_callback = name;
    struct restore_callback {
      const char*& slot;
      const char* value;
      ~restore_callback() { slot = value; }
    } restore{current_callback, previous_callback};
    py_Ref self = py_pushtmp();
    if (!fetch(inst.handle, self))
      return false;
    if (!py_pushmethod(py_name(name)))
      return true; // the class does not define it
    int argc = push_args();
    bool ok = py_vectorcall(static_cast<uint16_t>(argc), 0);
    if (!ok) {
      script_result r = e.take_error();
      fault(inst, r);
      return false;
    }
    check_heap();
    return true;
  }

  bool invoke0(instance_rec& inst, const char* name) {
    return invoke(inst, name, [] { return 0; });
  }

  void check_heap() {
    if (!vm || !vm->heap_cap_hit())
      return;
    for (auto& [k, inst] : instances) {
      if (inst->state == inst_state::ok)
        fault(
            *inst,
            "MemoryError: the session's script heap limit (" +
                std::to_string(limits.heap_bytes) + " bytes) was exceeded");
    }
    vm->reset_heap_flag();
  }

  // ── reconcile instances with the scene tree (DESIGN 8.1) ──────────────────

  void walk_object(const dynamic_ptr& o, key_t scene_name) {
    auto* obj = dynamic_cast<object*>(o.get());
    if (obj == nullptr)
      return;
    std::uint32_t id = obj->id().id;
    if (id != 0) {
      objects[id] = object_entry{std::weak_ptr<dynamic>(o), scene_name};
      object_order.push_back(id);
      // Kept with no slots too: adding one does not change the structure.
      if (obj->find_component(key_t{"ScriptComponent"}) != nullptr)
        holders.push_back({std::weak_ptr<dynamic>(o), scene_name, id});
    }
    if (auto* children = obj->findField<dynamic_ptr>("children"_key);
        children && *children) {
      (*children)->forEach([&](key_t, const field& f) {
        if (f.is<dynamic_ptr>())
          walk_object(f.as<dynamic_ptr>(), scene_name);
      });
    }
  }

  /// @brief Changes when the objects of the walked scenes may have changed.
  std::uint64_t walk_stamp() const {
    std::uint64_t stamp = 1;
    const auto mix = [&stamp](std::uint64_t value) { stamp = (stamp ^ value) * 0x100000001b3ull; };
    if (scene_ptr global = svc.scenes->global_scene())
      mix(global->component_generation());
    if (scene_ptr sc = svc.scenes->active_scene()) {
      mix(svc.scenes->active().id);
      mix(sc->component_generation());
    }
    return stamp;
  }

  void walk_scenes() {
    const std::uint64_t stamp = svc.scenes ? walk_stamp() : 0;
    if (!walk_stale && stamp == walked_stamp)
      return;
    walk_stale = false;
    walked_stamp = stamp;
    ++walks;
    objects.clear();
    object_order.clear();
    holders.clear();
    if (!svc.scenes)
      return;
    // Only the active scene's scripts run (spec/35_async_loading section 4),
    // plus the global tree's (spec/43_persistence section 6.4), outside its
    // stash.
    auto walk_scene = [&](scene& sc, key_t name) {
      sc.for_each_layer_ordered([&](key_t layer_key, layer& lyr) {
        if (layer_key == key_t{"__stash"})
          return;
        auto* objs = lyr.findField<dynamic_ptr>("objects"_key);
        if (!objs || !*objs)
          return;
        (*objs)->forEach([&](key_t, const field& f) {
          if (f.is<dynamic_ptr>())
            walk_object(f.as<dynamic_ptr>(), name);
        });
      });
    };
    if (scene_ptr global = svc.scenes->global_scene())
      walk_scene(*global, scene_manager::global_key());
    if (scene_ptr sc = svc.scenes->active_scene())
      walk_scene(*sc, svc.scenes->active());
  }

  /// @brief The script slots there are now, in walk order. Read every tick:
  ///        slots are added and edited without a structural change.
  std::vector<desired_slot> desired_slots() {
    walk_scenes();
    std::vector<desired_slot> desired;
    for (const script_holder& h : holders) {
      const auto locked = h.obj.lock();
      auto* obj = dynamic_cast<object*>(locked.get());
      if (obj == nullptr)
        continue;
      auto* sc = dynamic_cast<script_component*>(obj->find_component(key_t{"ScriptComponent"}));
      if (sc == nullptr)
        continue;
      for (int32_t i = 0; i < sc->slot_count(); ++i) {
        if (auto s = sc->slot(i))
          desired.push_back({inst_key{h.scene.id, h.id, i}, h.scene, h.id, obj->get_as<std::string>("name"_key), i, s});
      }
    }
    return desired;
  }

  void reconcile() {
    awaiting_scripts.clear();
    spawned = false;
    std::vector<desired_slot> desired = desired_slots();
    if (desired.empty() && instances.empty())
      return;
    if (!ensure_vm())
      return;
#if GENIE_ENABLE_SCRIPT_DEBUGGER
    // Outside any VM entry: the debugger binds, serves queued requests and
    // may wait for its client here (spec/58_script_debugger section 4.1).
    if (dbg_hooks.vm_ready)
      dbg_hooks.vm_ready(vm);
#endif
    collect_netvars(desired);
    for (auto& [k, inst] : instances)
      inst->seen = false;
    for (desired_slot& d : desired) {
      std::string script = d.slot_data->get_as<std::string>("script"_key);
      std::string class_name =
          d.slot_data->get_as<std::string>("class_name"_key);
      bool enabled = d.slot_data->get_as<bool>("enabled"_key, true);
      auto it = instances.find(d.key);
      if (it != instances.end()) {
        auto& inst = it->second;
        inst->seen = true;
        inst->object_name = d.object_name;
        bool pending = false;
        std::string err;
        std::shared_ptr<module_rec> mod =
            script.empty() ? nullptr : module_for(script, &err, &pending);
        bool script_changed =
            inst->script != script || inst->class_name != class_name;
        bool revised = mod && mod->ok && mod->revision != inst->revision;
        if (enabled && !script_changed)
          apply_changed_params(d, *inst); // before a hot reload carries the values over
        if ((script_changed || revised) && !pending) {
          std::shared_ptr<instance_rec> old = inst;
          instances.erase(it);
          if (script_changed) {
            destroy_instance(*old, true, nullptr);
            create_instance(d, script, class_name, enabled, nullptr);
          } else {
            // Hot reload: the new instance takes over the old one's state;
            // the old one gets no on_disable/on_destroy.
            create_instance(d, script, class_name, enabled, old.get());
            destroy_instance(*old, false, nullptr);
          }
          continue;
        }
        if (inst->cls && !role_allows(*inst->cls, inst->object_id)) {
          // The role moved away (ownership transfer, joined a session):
          // destroyed like a disabled slot; recreated when it comes back.
          std::shared_ptr<instance_rec> old = inst;
          instances.erase(it);
          destroy_instance(*old, true, nullptr);
          continue;
        }
        if (enabled != inst->enabled) {
          inst->enabled = enabled;
          invoke0(*inst, enabled ? "on_enable" : "on_disable");
        }
        continue;
      }
      if (!script.empty())
        create_instance(d, script, class_name, enabled, nullptr);
    }
    std::vector<inst_key> gone;
    for (auto& [k, inst] : instances) {
      if (!inst->seen)
        gone.push_back(k);
    }
    for (const inst_key& k : gone) {
      auto inst = instances[k];
      instances.erase(k);
      destroy_instance(*inst, true, nullptr);
    }
    rebuild_object_index();
    reload_all = false;
  }

  static bool has_pointer_callback(const instance_rec& inst) {
    return inst.cls &&
        (inst.cls->callbacks.count("on_click") ||
         inst.cls->callbacks.count("on_pointer_enter") ||
         inst.cls->callbacks.count("on_pointer_exit"));
  }

  void rebuild_object_index() {
    by_object.clear();
    pointer_listeners = 0;
    for (auto& [k, inst] : instances) {
      by_object[inst->object_id].push_back(inst);
      if (has_pointer_callback(*inst))
        ++pointer_listeners;
    }
  }

  /// @brief The value the slot has for parameter @p p, a whole number for a
  ///        float included; its default if the slot has none.
  /// @param[out] wrong_type The slot has one of another type: the default.
  static field param_value(const desired_slot& d, const param_desc& p, bool* wrong_type = nullptr) {
    const auto* saved = d.slot_data->findField<dynamic_ptr>("params"_key);
    const field* value = (saved && *saved) ? (*saved)->findField(p.key) : nullptr;
    if (value == nullptr)
      return p.default_value;
    if (value->is<int32_t>() && p.default_value.is<float>())
      return field{static_cast<float>(value->as<int32_t>())};
    if (value->index() == p.default_value.index())
      return *value;
    if (wrong_type)
      *wrong_type = true;
    return p.default_value;
  }

  /// @brief Set the parameters whose value in the slot changed since they
  ///        were last applied, then tell a started script with
  ///        on_param_changed(name). What the script itself assigned stays
  ///        until the slot's value changes.
  void apply_changed_params(const desired_slot& d, instance_rec& inst) {
    if (!inst.cls || inst.state != inst_state::ok || inst.handle == 0 ||
        inst.applied_params.size() != inst.cls->params.size())
      return;
    std::vector<std::string> changed;
    for (size_t i = 0; i < inst.applied_params.size(); ++i) {
      const param_desc& p = inst.cls->params[i];
      bool wrong_type = false;
      field value = param_value(d, p, &wrong_type);
      if (same_value(inst.applied_params[i], value))
        continue;
      if (wrong_type)
        log_warning(
            kLogComponent,
            "script '" + inst.script + "': param '" + p.name + "' has the wrong type; using the default");
      script_vm::entry e(*vm);
      stack_mark mark;
      py_Ref self = py_pushtmp();
      if (!fetch(inst.handle, self))
        return;
      py_Ref v = py_pushtmp();
      script_bridge::to_python(value, v);
      inst.applied_params[i] = std::move(value);
      if (!py_setattr(self, py_name(p.name.c_str()), v)) {
        fault(inst, e.take_error());
        return;
      }
      changed.push_back(p.name);
    }
    if (!inst.started || !inst.cls->callbacks.count("on_param_changed"))
      return;
    for (const std::string& name : changed)
      invoke(inst, "on_param_changed", [&] {
        py_newstr(py_pushtmp(), name.c_str());
        return 1;
      });
  }

  void create_instance(
      const desired_slot& d,
      const std::string& script,
      const std::string& class_name,
      bool enabled,
      instance_rec* carry_from) {
    auto inst = std::make_shared<instance_rec>();
    inst->key = next_inst_key++;
    inst->scene = d.scene;
    inst->object_id = d.object_id;
    inst->slot = d.slot;
    inst->object_name = d.object_name;
    inst->script = script;
    inst->class_name = class_name;
    inst->enabled = enabled;
    inst->seen = true;
    std::string err;
    bool pending = false;
    std::shared_ptr<module_rec> mod = module_for(script, &err, &pending);
    if (pending) {
      awaiting_scripts.insert(d.object_id);
      return; // asset still loading: retry next tick
    }
    instances[d.key] = inst;
    by_key[inst->key] = inst;
    if (!mod || !mod->ok) {
      inst->state = inst_state::compile_error;
      inst->error =
          err.empty() ? (mod ? mod->error : "cannot load script") : err;
      if (!mod)
        log_error(kLogComponent, inst->error);
      return;
    }
    inst->revision = mod->revision;
    inst->cls = class_for(*mod, class_name, &err);
    if (!inst->cls) {
      inst->state = inst_state::compile_error;
      inst->error = err;
      log_error(kLogComponent, "script '" + script + "': " + err);
      return;
    }
    if (!role_allows(*inst->cls, d.object_id)) {
      instances.erase(d.key);
      by_key.erase(inst->key);
      return; // not this app's role: retried every reconcile
    }
    if (auto conflict = netvar_conflicts.find(d.key); conflict != netvar_conflicts.end()) {
      inst->state = inst_state::compile_error;
      inst->error = conflict->second;
      log_error(kLogComponent, "script '" + script + "': " + inst->error);
      return;
    }
    refuse_stuck(*inst);
    if (inst->state != inst_state::ok)
      return;

    {
      script_vm::entry e(*vm);
      stack_mark mark;
      py_Ref make = py_getdict(api, py_name("_make"));
      py_Ref argv = py_pushtmp();
      if (!fetch(inst->cls->handle, argv)) {
        py_pop();
        return;
      }
      script_bridge::push_object_ref(py_pushtmp(), d.object_id);
      scene_ptr sc = svc.scenes ? svc.scenes->find(d.scene) : nullptr;
      script_bridge::push_ref(
          py_pushtmp(), dynamic_ptr{std::static_pointer_cast<dynamic>(sc)});
      py_newint(py_pushtmp(), d.slot);
      py_Ref params = py_pushtmp();
      py_newdict(params);
      const auto* saved = d.slot_data->findField<dynamic_ptr>("params"_key);
      for (const param_desc& p : inst->cls->params) {
        const field* value =
            (saved && *saved) ? (*saved)->findField(key_t{p.name}) : nullptr;
        if (value == nullptr)
          continue;
        if (value->index() != p.default_value.index() &&
            !(value->is<int32_t>() && p.default_value.is<float>())) {
          log_warning(
              kLogComponent,
              "script '" + script + "': saved param '" + p.name +
                  "' has the wrong type; using the default");
          continue;
        }
        py_Ref v = py_pushtmp();
        if (value->is<int32_t>() && p.default_value.is<float>())
          py_newfloat(v, static_cast<float>(value->as<int32_t>()));
        else
          script_bridge::to_python(*value, v);
        py_dict_setitem_by_str(params, p.name.c_str(), v);
        py_pop();
      }
      // genie.Saved values (spec/43_persistence section 6.3).
      dynamic_ptr saved_map = saved_map_of(d.object_id);
      push_dynamic_as_dict(py_pushtmp(), saved_map.get());
      if (!py_call(make, 6, argv)) {
        script_result r = e.take_error();
        instances[d.key] = inst;
        fault(*inst, r);
        return;
      }
      py_Ref obj = py_pushtmp();
      py_assign(obj, py_retval());
      py_Ref key = py_pushtmp();
      py_newint(key, inst->key);
      py_setdict(obj, py_name("__genie_key__"), key);
      inst->handle = retain(obj);
    }
    for (const param_desc& p : inst->cls->params)
      inst->applied_params.push_back(param_value(d, p));
    invoke0(*inst, "on_create");
    // Hot reload (DESIGN 8.5): after the new on_create, copy the old
    // instance's attributes whose names and types still match, and do not
    // run on_start again.
    if (carry_from != nullptr && carry_from->handle != 0 &&
        carry_from->script == script && inst->state == inst_state::ok) {
      script_vm::entry e(*vm);
      stack_mark mark;
      py_Ref carry = py_getdict(api, py_name("_carry_state"));
      py_Ref cargs = py_pushtmp();
      if (fetch(carry_from->handle, cargs) &&
          fetch(inst->handle, py_pushtmp())) {
        if (!py_call(carry, 2, cargs))
          e.take_error();
      }
      inst->started = carry_from->started;
    }
    if (inst->enabled)
      invoke0(*inst, "on_enable");
  }

  void
  destroy_instance(instance_rec& inst, bool call_callbacks, instance_rec*) {
    if (call_callbacks && inst.state == inst_state::ok && vm) {
      if (inst.enabled)
        invoke0(inst, "on_disable");
      invoke0(inst, "on_destroy");
    }
    if (svc.coroutines) {
      for (coroutine_id id : inst.coroutines)
        svc.coroutines->stop(id);
    }
    inst.coroutines.clear();
    if (svc.events) {
      for (subscription_id id : inst.subscriptions)
        svc.events->unsubscribe(id);
    }
    inst.subscriptions.clear();
    if (vm) {
      script_vm::entry e(*vm);
      for (std::int64_t g : inst.generators)
        release(g);
      release(inst.handle);
    }
    inst.generators.clear();
    inst.handle = 0;
    inst.state = inst_state::faulted;
    by_key.erase(inst.key);
  }

  // ── saves (spec/43_persistence) ─────────────────────────────────────────

  /// @brief The "saved" map of an object's ScriptComponent, or null.
  dynamic_ptr saved_map_of(std::uint32_t object_id) {
    auto it = objects.find(object_id);
    auto o = it == objects.end() ? nullptr : it->second.obj.lock();
    auto* obj = dynamic_cast<object*>(o.get());
    auto* sc = obj ? dynamic_cast<script_component*>(obj->find_component(key_t{"ScriptComponent"})) : nullptr;
    const auto* f = sc ? sc->findField<dynamic_ptr>("saved"_key) : nullptr;
    return f ? *f : dynamic_ptr{nullptr};
  }

  /// @brief on_save, then write every genie.Saved value of the objects'
  ///        instances into their ScriptComponent's "saved" map.
  void prepare_save(const std::vector<std::uint32_t>& ids) {
    if (!vm)
      return;
    for (std::uint32_t id : ids) {
      auto it = by_object.find(id);
      if (it == by_object.end())
        continue;
      auto insts = it->second;
      for (auto& inst : insts)
        if (inst->state == inst_state::ok && inst->cls && inst->cls->callbacks.count("on_save"))
          invoke0(*inst, "on_save");
      auto oit = objects.find(id);
      auto o = oit == objects.end() ? nullptr : oit->second.obj.lock();
      auto* obj = dynamic_cast<object*>(o.get());
      auto* sc = obj ? dynamic_cast<script_component*>(obj->find_component(key_t{"ScriptComponent"})) : nullptr;
      if (!sc)
        continue;
      // A fresh map (never mutate a possibly shared default in place,
      // spec/04_scene_graph "Named-collection mutation pitfall").
      dynamic_ptr fresh{key_t{0U}, {}};
      if (const auto* old = sc->findField<dynamic_ptr>("saved"_key); old && *old)
        (*old)->forEach([&](key_t k, const field& f) { (*fresh)[k] = f; });
      bool any = false;
      for (auto& inst : insts) {
        if (inst->state != inst_state::ok || inst->handle == 0)
          continue;
        script_vm::entry e(*vm);
        stack_mark mark;
        py_Ref fn = py_getdict(api, py_name("_saved_state"));
        py_Ref arg = py_pushtmp();
        if (!fetch(inst->handle, arg))
          continue;
        if (!py_call(fn, 1, arg)) {
          fault(*inst, e.take_error());
          continue;
        }
        py_Ref dict = py_pushtmp();
        py_assign(dict, py_retval());
        struct ctx_t {
          dynamic* map;
          bool any;
        } ctx{fresh.get(), false};
        py_dict_apply(
            dict,
            [](py_Ref k, py_Ref v, void* c) -> bool {
              auto* cx = static_cast<ctx_t*>(c);
              field value;
              if (py_isstr(k) && script_bridge::from_python(v, value)) {
                const std::string name = py_tostr(k);
                register_key_name(hash(name.c_str()), name);
                (*cx->map)[key_t{name}] = value;
                cx->any = true;
              } else {
                py_clearexc(nullptr);
              }
              return true;
            },
            &ctx);
        any = any || ctx.any;
      }
      if (any)
        (*sc)["saved"_key] = fresh;
    }
  }

  /// @brief Destroy the instances of these objects now (a restore replaces
  ///        them): on_disable/on_destroy run while the objects still exist.
  void release_objects(const std::vector<std::uint32_t>& ids) {
    for (std::uint32_t id : ids) {
      auto it = by_object.find(id);
      if (it == by_object.end())
        continue;
      for (auto& inst : it->second) {
        for (auto iit = instances.begin(); iit != instances.end(); ++iit) {
          if (iit->second == inst) {
            instances.erase(iit);
            break;
          }
        }
        destroy_instance(*inst, true, nullptr);
      }
      objects.erase(id);
    }
    walk_stale = true;
    rebuild_object_index();
  }

  /// @brief Destroy the instances of one scene's objects (all but the global
  ///        tree's when @p keep is true, else only the global tree's).
  void destroy_scene_instances(bool global_only) {
    walk_stale = true;
    const key_t global = scene_manager::global_key();
    // A load the old scene still asked for does not replace the next one.
    std::erase_if(pending_loads, [&](const scene_load& l) { return (l.asked_by == global) == global_only; });
    std::vector<inst_key> gone;
    for (auto& [k, inst] : instances)
      if ((inst->scene == global) == global_only)
        gone.push_back(k);
    for (const inst_key& k : gone) {
      auto inst = instances[k];
      instances.erase(k);
      destroy_instance(*inst, true, nullptr);
    }
    rebuild_object_index();
  }

  void destroy_all(bool call_callbacks) {
    auto all = std::move(instances);
    instances.clear();
    for (auto& [k, inst] : all)
      destroy_instance(*inst, call_callbacks, nullptr);
    by_object.clear();
    awaiting_scripts.clear();
    early_events.clear();
    for (auto& [path, mod] : modules)
      for (auto& [name, cls] : mod->classes)
        cls->stuck = 0; // a new play session tries again
  }

  // ── frame ────────────────────────────────────────────────────────────────

  void start_instances() {
    std::vector<std::shared_ptr<instance_rec>> fresh; // an on_start may remove instances
    for (auto& [k, inst] : instances)
      if (inst->state == inst_state::ok && inst->enabled && !inst->started)
        fresh.push_back(inst);
    for (auto& inst : fresh) {
      if (inst->state != inst_state::ok || inst->started)
        continue;
      inst->started = true;
      invoke0(*inst, "on_start");
    }
  }

  /// @brief Start the scripts of the objects that scripts made this frame, so
  ///        none is drawn before its on_start. What an on_start makes starts
  ///        too, a few levels deep; the rest starts in the next tick.
  void start_spawned() {
    for (int round = 0; round < 4 && spawned; ++round) {
      reconcile();
      start_instances();
    }
  }

  void tick(float step) {
    dt = step;
    time += step;
    ++frame;
    if (vm) {
      tell_slow_scripts();
      vm->begin_frame();
    }
    hook_net();
    const bool made = spawned; // by handlers of events since the last late_tick()
    reconcile();
    // What the Viewport and the services queued since the last tick (DESIGN 8.6).
    static const channel_set kQueuedInput{
        key_t{"pointer_exit"},
        key_t{"pointer_enter"},
        key_t{"pointer_click"},
        key_t{"ui_state_changed"},
        key_t{"ui_click"},
        key_t{"ui_focus_changed"},
        key_t{"ui_panel_opened"},
        key_t{"ui_panel_closed"},
        key_t{"ui_value_changed"},
        key_t{"ui_value_committed"},
        key_t{"ui_submit"},
        key_t{"ui_toggle"},
        key_t{"ui_scrolled"},
        key_t{"language_changed"}};
    if (!vm) {
      // Nothing else drains these channels: without this they would pile up.
      if (svc.events)
        svc.events->dispatch(kQueuedInput);
      return;
    }
    detect_net_changes();
    if (svc.events)
      svc.events->dispatch(kQueuedInput);
    std::vector<std::shared_ptr<instance_rec>> live;
    for (auto& [k, inst] : instances) {
      if (inst->state == inst_state::ok && inst->enabled)
        live.push_back(inst);
    }
    start_instances();
    if (made)
      deliver_messages(); // a new object gets its messages before its first on_tick
    if (!pending_restore.empty()) {
      for (auto& inst : live)
        if (pending_restore.count(inst->object_id))
          invoke0(*inst, "on_restore");
      pending_restore.clear();
    }
    for (auto& inst : live) {
      if (inst->cls && inst->cls->ticks)
        invoke(*inst, "on_tick", [&] {
          py_newfloat(py_pushtmp(), step);
          return 1;
        });
    }
  }

  void late_tick(float step) {
    if (!vm) {
      apply_destroys(); // also asked for from C++
      return;
    }
    for (auto& [k, inst] : instances) {
      if (inst->state == inst_state::ok && inst->enabled && inst->started && inst->cls && inst->cls->late_ticks)
        invoke(*inst, "on_late_tick", [&] {
          py_newfloat(py_pushtmp(), step);
          return 1;
        });
    }
    deliver_messages();
    if (svc.events && !published.empty()) {
      channel_set channels = std::move(published);
      published.clear();
      svc.events->dispatch(channels);
    }
    poll_requests();
    if (spawned)
      deliver_messages();
    apply_destroys();
    apply_loads();
    update_snapshots();
    if (vm) {
      perf::scope perf_scope(perf::system_id::script_gc);
      vm->step_garbage_collection();
    }
  }

  void deliver_messages() {
    std::vector<pending_message> later;
    start_spawned();
    for (int round = 0; round < 4 && !messages.empty(); ++round) {
      auto batch = std::move(messages);
      messages.clear();
      for (pending_message& m : batch) {
        if (awaiting_scripts.count(m.object_id)) {
          later.push_back(std::move(m));
          continue;
        }
        auto it = by_object.find(m.object_id);
        if (it == by_object.end())
          continue;
        auto targets = it->second;
        for (auto& inst : targets) {
          if (inst->state != inst_state::ok ||
              (m.slot >= 0 && inst->slot != m.slot))
            continue;
          if (m.rpc) {
            // Remote and broadcast calls run only `@genie.rpc` methods.
            if (inst->cls && inst->cls->rpcs.count(m.name)) {
              const int32_t prev = rpc_sender;
              rpc_sender = m.sender;
              invoke_with_kwargs(*inst, m.name, m.params.get());
              rpc_sender = prev;
            }
            continue;
          }
          bool direct = inst->cls && call_has_method(*inst, m.name);
          if (direct) {
            invoke_with_kwargs(*inst, m.name, m.params.get());
          } else if (
              m.slot < 0 && inst->cls &&
              inst->cls->callbacks.count("on_message")) {
            invoke_on_message(*inst, m.name, m.params.get());
          }
        }
      }
      start_spawned();
    }
    messages.insert(messages.begin(), std::make_move_iterator(later.begin()), std::make_move_iterator(later.end()));
    deliver_early_events();
  }

  /// @brief What happened to objects before their scripts started, such as the
  ///        touch of a body that stood where they appeared. Comes after the
  ///        messages: whoever made an object sent them before it was simulated.
  void deliver_early_events() {
    auto held = std::move(early_events);
    early_events.clear();
    for (const early_event& e : held)
      on_engine_event(*e.route, e.what); // keeps it again while a script asset loads
  }

  /// @brief Whether events to object @p id wait for its scripts, or for its
  ///        earlier events.
  bool holds_events(std::uint32_t id) const {
    return awaiting_scripts.count(id) ||
        std::any_of(early_events.begin(), early_events.end(), [&](const early_event& e) { return e.what.source_id.id == id; });
  }

  bool call_has_method(instance_rec& inst, const std::string& name) {
    if (name.empty() || name[0] == '_' || inst.handle == 0)
      return false;
    script_vm::entry e(*vm);
    stack_mark mark;
    py_Ref self = py_pushtmp();
    return fetch(inst.handle, self) &&
        py_getattr(self, py_name(name.c_str())) && py_callable(py_retval());
  }

  /// Splits message params into positional ("0", "1", ...) and keyword
  /// fields (DESIGN 9.5).
  static void split_args(
      const dynamic* params,
      std::vector<const field*>& positional,
      std::vector<std::pair<std::string, const field*>>& keywords) {
    if (params == nullptr)
      return;
    std::map<int, const field*> by_index;
    params->forEach([&](key_t k, const field& f) {
      if (k.id == dynamic::CLASS || k.id == dynamic::NAMESPACE)
        return;
      std::string n = key_name(k);
      bool numeric = !n.empty() && n.size() < 4 &&
          std::all_of(
              n.begin(), n.end(), [](char c) { return c >= '0' && c <= '9'; });
      if (numeric && lookup_registered_key_name(k.id))
        by_index[std::stoi(n)] = &f;
      else
        keywords.emplace_back(n, &f);
    });
    for (auto& [i, f] : by_index)
      positional.push_back(f);
  }

  void invoke_with_kwargs(
      instance_rec& inst,
      const std::string& name,
      const dynamic* params) {
    std::vector<const field*> positional;
    std::vector<std::pair<std::string, const field*>> kwargs;
    split_args(params, positional, kwargs);
    if (inst.state != inst_state::ok)
      return;
    perf::attributed_scope perf_scope(perf::system_id::scripts, perf::attribution_kind::script, inst.script);
    script_vm::entry e(*vm);
    stack_mark mark;
    caller_scope caller(*this, inst);
    const char* previous_callback = current_callback;
    current_callback = name.c_str();
    struct restore_callback {
      const char*& slot;
      const char* value;
      ~restore_callback() { slot = value; }
    } restore{current_callback, previous_callback};
    py_Ref self = py_pushtmp();
    if (!fetch(inst.handle, self) || !py_pushmethod(py_name(name.c_str())))
      return;
    for (const field* f : positional)
      script_bridge::to_python(*f, py_pushtmp());
    for (auto& [k, f] : kwargs) {
      py_pushname(py_name(k.c_str()));
      script_bridge::to_python(*f, py_pushtmp());
    }
    if (!py_vectorcall(
            static_cast<uint16_t>(positional.size()),
            static_cast<uint16_t>(kwargs.size()))) {
      script_result r = e.take_error();
      fault(inst, r);
    }
  }

  void invoke_on_message(
      instance_rec& inst,
      const std::string& name,
      const dynamic* params) {
    std::vector<const field*> positional;
    std::vector<std::pair<std::string, const field*>> kwargs;
    split_args(params, positional, kwargs);
    invoke(inst, "on_message", [&] {
      py_newstr(py_pushtmp(), name.c_str());
      py_Ref args = py_pushtmp();
      py_newlistn(args, static_cast<int>(positional.size()));
      for (std::size_t i = 0; i < positional.size(); ++i)
        script_bridge::to_python(
            *positional[i], py_list_getitem(args, static_cast<int>(i)));
      py_Ref kw = py_pushtmp();
      py_newdict(kw);
      for (auto& [k, f] : kwargs) {
        py_Ref v = py_pushtmp();
        script_bridge::to_python(*f, v);
        py_dict_setitem_by_str(kw, k.c_str(), v);
        py_pop();
      }
      return 3;
    });
  }

  void on_engine_event(const event_route& route, const event& e) {
    std::lock_guard lock(mutex);
    if (!vm)
      return;
    if (holds_events(e.source_id.id)) {
      if (early_events.size() < 4096)
        early_events.push_back({&route, e});
      return;
    }
    auto it = by_object.find(e.source_id.id);
    if (it == by_object.end())
      return;
    auto targets = it->second;
    for (auto& inst : targets) {
      if (inst->state != inst_state::ok || !inst->enabled || !inst->cls ||
          !inst->cls->callbacks.count(route.callback))
        continue;
      invoke(*inst, route.callback, [&] {
        switch (route.kind) {
          case event_route::args::other: {
            std::uint32_t other = e.params
                ? e.params->get_as<key_t>("other_id"_key, key_t{0U}).id
                : 0;
            script_bridge::push_object_ref(py_pushtmp(), other);
            return 1;
          }
          case event_route::args::animation:
            py_newstr(
                py_pushtmp(),
                e.params
                    ? e.params->get_as<std::string>("animation"_key).c_str()
                    : "");
            return 1;
          case event_route::args::pointer:
            push_dynamic_as_dict(py_pushtmp(), e.params.get());
            return 1;
          case event_route::args::points: {
            // {"image", "animation", ["cell"], "points": {name: vec2}}
            // (spec/27_sprite_sorting/DESIGN.md section 3.6).
            py_Ref dict = py_pushtmp();
            push_dynamic_as_dict(dict, e.params.get());
            const auto* pts = e.params ? e.params->findField<dynamic_ptr>("points"_key) : nullptr;
            py_Ref inner = py_pushtmp();
            push_dynamic_as_dict(inner, pts ? pts->get() : nullptr);
            py_dict_setitem_by_str(dict, "points", inner);
            py_pop();
            return 1;
          }
          case event_route::args::contact: {
            // {"other": Ref, "speed", "point": vec2, "normal": vec2}
            // (spec/11_physics/DESIGN.md "Collision events").
            py_Ref dict = py_pushtmp();
            push_dynamic_as_dict(dict, e.params.get());
            script_bridge::push_object_ref(
                py_pushtmp(), e.params ? e.params->get_as<key_t>("other_id"_key, key_t{0U}).id : 0);
            py_dict_setitem_by_str(dict, "other", py_peek(-1));
            py_pop();
            return 1;
          }
          case event_route::args::value:
          case event_route::args::text: {
            const field* v = e.params ? e.params->findField(
                                            route.kind == event_route::args::text ? "text"_key : "value"_key)
                                      : nullptr;
            if (v)
              script_bridge::to_python(*v, py_pushtmp());
            else
              py_newnone(py_pushtmp());
            return 1;
          }
          case event_route::args::none:
            return 0;
        }
        return 0;
      });
    }
  }

  // ── deferred scene operations ────────────────────────────────────────────

  void apply_destroys() {
    if (pending_destroy.empty())
      return;
    auto ids = std::move(pending_destroy);
    pending_destroy.clear();
    for (std::uint32_t id : ids) {
      dynamic_ptr o = find_object(id);
      auto* obj = dynamic_cast<object*>(o.get());
      if (obj == nullptr)
        continue;
      // Scripts on the subtree see on_destroy while the object still exists.
      std::vector<std::uint32_t> subtree;
      collect_subtree(*obj, subtree);
      for (std::uint32_t sid : subtree) {
        auto it = by_object.find(sid);
        if (it == by_object.end())
          continue;
        for (auto& inst : it->second) {
          for (auto iit = instances.begin(); iit != instances.end(); ++iit) {
            if (iit->second == inst) {
              instances.erase(iit);
              break;
            }
          }
          destroy_instance(*inst, true, nullptr);
        }
      }
      detach_object(*obj, o);
      for (std::uint32_t sid : subtree)
        objects.erase(sid);
    }
    rebuild_object_index();
  }

  void collect_subtree(object& obj, std::vector<std::uint32_t>& out) {
    out.push_back(obj.id().id);
    if (auto* children = obj.findField<dynamic_ptr>("children"_key);
        children && *children) {
      (*children)->forEach([&](key_t, const field& f) {
        if (f.is<dynamic_ptr>())
          if (auto* c = dynamic_cast<object*>(f.as<dynamic_ptr>().get()))
            collect_subtree(*c, out);
      });
    }
  }

  static bool remove_entry_by_value(
      dynamic& owner,
      key_t field_name,
      const dynamic* value) {
    auto* coll = owner.findField<dynamic_ptr>(field_name);
    if (!coll || !*coll)
      return false;
    std::optional<key_t> found;
    (*coll)->forEach([&](key_t k, const field& f) {
      if (!found && f.is<dynamic_ptr>() && f.as<dynamic_ptr>().get() == value)
        found = k;
    });
    if (!found)
      return false;
    remove_collection_entry(owner, field_name, *found);
    return true;
  }

  void detach_object(object& obj, const dynamic_ptr& keep_alive) {
    (void)keep_alive;
    auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
    layer* lyr = ud ? ud->owning_layer : nullptr;
    if (lyr != nullptr)
      lyr->remove_subtree(obj);
    bool removed = false;
    if (ud && ud->parent != nullptr)
      removed = remove_entry_by_value(*ud->parent, "children"_key, &obj);
    if (!removed && lyr != nullptr)
      removed = remove_entry_by_value(*lyr, "objects"_key, &obj);
    if (auto it = objects.find(obj.id().id);
        it != objects.end() && svc.scenes) {
      if (auto sc = svc.scenes->find(it->second.scene))
        sc->unindex_subtree(obj);
    }
  }

  /// @brief Whether a load of @p name shows the project's loading screen
  ///        (config "loading.scene"), loading that on its first use. Only over
  ///        the active scene, and not in a network session: the joined players
  ///        would be sent to the loading screen's scene.
  bool shows_loading_screen(key_t name) {
    const std::string screen = config::get_as<std::string>("loading.scene", "");
    const key_t screen_name{kLoadingScreenName};
    if (screen.empty() || !svc.loader || name != svc.scenes->active() || name == screen_name ||
        !lookup_registered_key_name(name.id)) // the loader names scenes by their text
      return false;
    if (const auto net = svc.network ? svc.network() : nullptr; net && net->active())
      return false;
    try {
      if (!svc.scenes->find(screen_name))
        svc.scenes->load(screen, screen_name);
      return true;
    } catch (const std::exception& e) { // change the scene without it
      log_error(kLogComponent, "cannot load the loading screen " + screen + ": " + e.what());
      return false;
    }
  }

  void apply_loads() {
    if (!svc.scenes)
      return;
    for (key_t name : std::exchange(pending_unloads, {}))
      svc.scenes->unload(name);
    if (pending_loads.empty())
      return;
    auto loads = std::move(pending_loads);
    pending_loads.clear();
    for (const auto& [path, name, asked_by] : loads) {
      try {
        if (shows_loading_screen(name)) {
          scene_load_request request;
          request.path = path;
          request.name = key_name(name);
          request.loading_scene = kLoadingScreenName;
          svc.loader->load_async(request);
        } else {
          svc.scenes->load(path, name);
        }
      } catch (const std::exception& e) {
        log_error(
            kLogComponent,
            "genie.scene.load('" + path + "') failed: " + e.what());
      }
    }
  }

  void update_snapshots() {
    script_vm::entry e(*vm);
    py_Ref fn = py_getdict(api, py_name("_public_state"));
    for (auto& [k, inst] : instances) {
      if (inst->state != inst_state::ok || inst->handle == 0)
        continue;
      stack_mark mark;
      py_Ref self = py_pushtmp();
      if (!fetch(inst->handle, self) || !py_call(fn, 1, self)) {
        continue;
      }
      field f;
      if (script_bridge::from_python(py_retval(), f) && f.is<dynamic_ptr>())
        inst->snapshot = f.as<dynamic_ptr>();
    }
  }

  // ── storage (DESIGN 9.3) ─────────────────────────────────────────────────

  std::filesystem::path storage_path() const {
    // Next to the save slots (spec/43_persistence section 5.2).
    if (svc.saves)
      return svc.saves->directory() / "storage.json";
    return svc.resource_dir / "genie" / "saves" / "storage.json";
  }

  void load_storage() {
    std::string text = "{}";
    std::error_code ec;
    if (!svc.resource_dir.empty() &&
        std::filesystem::is_regular_file(storage_path(), ec)) {
      std::ifstream in(storage_path(), std::ios::binary);
      std::stringstream ss;
      ss << in.rdbuf();
      text = ss.str();
    }
    if (!py_json_loads(text.c_str()) || !py_isdict(py_retval())) {
      if (py_checkexc())
        py_clearexc(nullptr);
      py_newdict(py_retval());
    }
    py_setdict(internal, py_name("__storage__"), py_retval());
  }

  // ── network (DESIGN 9.4) ─────────────────────────────────────────────────

  void poll_requests() {
    for (auto it = requests.begin(); it != requests.end();) {
      if (it->result.wait_for(std::chrono::seconds(0)) !=
          std::future_status::ready) {
        ++it;
        continue;
      }
      wish::net::http_response resp = it->result.get();
      auto inst = by_key.count(it->inst) ? by_key[it->inst].lock() : nullptr;
      if (inst && inst->state == inst_state::ok) {
        perf::attributed_scope perf_scope(perf::system_id::scripts, perf::attribution_kind::script, inst->script);
        script_vm::entry e(*vm);
        stack_mark mark;
        py_Ref cb = py_pushtmp();
        if (fetch(it->callback, cb)) {
          py_Ref argv = py_pushtmp();
          py_newbool(argv, resp.ok);
          py_newstr(
              py_pushtmp(), resp.ok ? resp.body.c_str() : resp.error.c_str());
          if (!py_call(cb, 2, argv)) {
            script_result r = e.take_error();
            fault(*inst, r);
          } else {
          }
        }
        release(it->callback);
      }
      it = requests.erase(it);
    }
  }

  // ── coroutines (DESIGN 8.3) ──────────────────────────────────────────────

  struct step_result {
    enum class kind { done, frames, seconds, until, nested } k = kind::done;
    int32_t frames = 1;
    float seconds = 0.0f;
    std::int64_t handle = 0;
  };

  step_result step_generator(std::int64_t gen, std::uint32_t inst_key) {
    std::lock_guard lock(mutex);
    step_result out;
    auto inst = by_key.count(inst_key) ? by_key[inst_key].lock() : nullptr;
    if (!inst || inst->state != inst_state::ok || !vm)
      return out;
    script_vm::entry e(*vm);
    stack_mark mark;
    caller_scope caller(*this, *inst);
    py_Ref g = py_pushtmp();
    perf::attributed_scope perf_scope(perf::system_id::scripts, perf::attribution_kind::script, inst->script);
    if (!fetch(gen, g)) {
      py_pop();
      return out;
    }
    int res = py_next(g);
    if (res == -1) {
      script_result r = e.take_error();
      fault(*inst, r);
      release(gen);
      inst->generators.erase(gen);
      return out;
    }
    if (res == 0) {
      py_pop();
      release(gen);
      inst->generators.erase(gen);
      return out;
    }
    py_Ref v = py_retval();
    if (py_isnone(v)) {
      out.k = step_result::kind::frames;
    } else if (py_istype(v, tp_generator)) {
      out.k = step_result::kind::nested;
      out.handle = retain(v);
      inst->generators.insert(out.handle);
    } else if (
        py_istuple(v) && py_tuple_len(v) == 2 &&
        py_isstr(py_tuple_getitem(v, 0))) {
      std::string tag = py_tostr(py_tuple_getitem(v, 0));
      py_Ref arg = py_tuple_getitem(v, 1);
      if (tag == "frames") {
        out.k = step_result::kind::frames;
        out.frames = py_isint(arg)
            ? static_cast<int32_t>(std::max<py_i64>(1, py_toint(arg)))
            : 1;
      } else if (tag == "seconds") {
        out.k = step_result::kind::seconds;
        out.seconds = py_isfloat(arg) ? static_cast<float>(py_tofloat(arg))
            : py_isint(arg)           ? static_cast<float>(py_toint(arg))
                                      : 0.0f;
      } else if (tag == "until" && py_callable(arg)) {
        out.k = step_result::kind::until;
        out.handle = retain(arg);
        inst->generators.insert(out.handle);
      } else {
        out.k = step_result::kind::frames;
      }
    } else {
      fault(
          *inst,
          "TypeError: a coroutine yielded " +
              std::string(py_tpname(py_typeof(v))) +
              "; yield genie.next_frame(), wait_frames(n), wait_seconds(s), wait_until(fn) or a generator");
      release(gen);
      inst->generators.erase(gen);
      out.k = step_result::kind::done;
    }
    py_pop();
    return out;
  }

  bool eval_predicate(std::int64_t fn, std::uint32_t inst_key) {
    std::lock_guard lock(mutex);
    auto inst = by_key.count(inst_key) ? by_key[inst_key].lock() : nullptr;
    if (!inst || inst->state != inst_state::ok || !vm)
      return true; // resume so the coroutine notices and ends
    perf::attributed_scope perf_scope(perf::system_id::scripts, perf::attribution_kind::script, inst->script);
    script_vm::entry e(*vm);
    stack_mark mark;
    caller_scope caller(*this, *inst);
    py_Ref f = py_pushtmp();
    if (!fetch(fn, f))
      return true;
    if (!py_call(f, 0, nullptr)) {
      script_result r = e.take_error();
      fault(*inst, r);
      return true;
    }
    bool value = py_bool(py_retval()) == 1;
    if (value) {
      release(fn);
      inst->generators.erase(fn);
    }
    return value;
  }

  static coroutine
  drive(std::shared_ptr<impl> rt, std::int64_t gen, std::uint32_t inst_key) {
    while (true) {
      step_result s = rt->step_generator(gen, inst_key);
      switch (s.k) {
        case step_result::kind::done:
          co_return;
        case step_result::kind::frames:
          co_await wait_frames(s.frames);
          break;
        case step_result::kind::seconds:
          co_await wait_seconds(s.seconds);
          break;
        case step_result::kind::until: {
          std::int64_t h = s.handle;
          std::weak_ptr<impl> weak = rt;
          co_await wait_until([weak, h, inst_key] {
            auto self = weak.lock();
            return !self || self->eval_predicate(h, inst_key);
          });
          break;
        }
        case step_result::kind::nested:
          co_await drive(rt, s.handle, inst_key);
          break;
      }
    }
  }

  // ── `_genie` native functions ────────────────────────────────────────────

  /// Instance record of a Behaviour passed as argv[i], or raise.
  static std::shared_ptr<instance_rec> instance_arg(impl* rt, py_Ref value) {
    py_Ref key =
        (value->is_ptr) ? py_getdict(value, py_name("__genie_key__")) : nullptr;
    if (key == nullptr || !py_isint(key)) {
      TypeError("expected a genie.Behaviour instance attached to an object");
      return nullptr;
    }
    auto it = rt->by_key.find(static_cast<std::uint32_t>(py_toint(key)));
    auto inst = it == rt->by_key.end() ? nullptr : it->second.lock();
    if (!inst)
      RuntimeError("this script instance has been destroyed");
    return inst;
  }

  static std::optional<key_t>
  scene_arg(impl* rt, py_Ref value, const instance_rec* caller) {
    if (py_isnone(value))
      return caller ? std::optional<key_t>{caller->scene} : std::nullopt;
    if (py_isstr(value))
      return key_t{std::string{py_tostr(value)}};
    if (script_bridge::is_ref(value)) {
      dynamic_ptr target = script_bridge::ref_target(value);
      if (target && rt->svc.scenes) {
        std::optional<key_t> found;
        if (target == rt->svc.scenes->global_scene())
          return scene_manager::global_key();
        rt->svc.scenes->for_each_scene([&](key_t name, scene& sc) {
          if (&sc == target.get())
            found = name;
        });
        return found;
      }
    }
    return std::nullopt;
  }

  /// @brief Object ids from a list of Refs or ints (genie.save, stash).
  bool object_ids_arg(py_Ref list, std::vector<std::uint32_t>& out) {
    if (!py_checktype(list, tp_list))
      return false;
    for (int i = 0; i < py_list_len(list); ++i) {
      py_Ref item = py_list_getitem(list, i);
      if (py_isint(item)) {
        out.push_back(static_cast<std::uint32_t>(py_toint(item)));
        continue;
      }
      dynamic_ptr t = script_bridge::is_ref(item) ? script_bridge::ref_target(item) : dynamic_ptr{nullptr};
      auto* o = dynamic_cast<object*>(t.get());
      if (o == nullptr)
        return TypeError("objects must be live objects or object ids");
      out.push_back(o->id().id);
    }
    return true;
  }

  /// @brief A SaveInfo (plus slot/size/error) as a dict, meta as a dict.
  static void push_save_info(py_OutRef out, const dynamic& row) {
    py_newdict(out);
    for (key_t k : {"slot"_rkey, "created"_rkey, "game_version"_rkey, "project"_rkey, "active_scene"_rkey,
                    "active_scene_path"_rkey, "error"_rkey}) {
      py_Ref v = py_pushtmp();
      py_newstr(v, row.get_as<std::string>(k, std::string{}).c_str());
      py_dict_setitem_by_str(out, key_name(k).c_str(), v);
      py_pop();
    }
    py_Ref v = py_pushtmp();
    py_newfloat(v, row.get_as<float>("play_time"_key, 0.0f));
    py_dict_setitem_by_str(out, "play_time", v);
    py_newint(v, row.get_as<int32_t>("size"_key, 0));
    py_dict_setitem_by_str(out, "size", v);
    const auto* meta = row.findField<dynamic_ptr>("meta"_key);
    push_dynamic_as_dict(v, meta ? meta->get() : nullptr);
    py_dict_setitem_by_str(out, "meta", v);
    py_pop();
  }

  void install_natives() {
    py_GlobalRef m = internal;
    py_bindfunc(m, "start_coroutine", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(2);
      impl* rt = current();
      auto inst = instance_arg(rt, py_arg(0));
      if (!inst)
        return false;
      if (!py_istype(py_arg(1), tp_generator))
        return TypeError(
            "start() takes a generator: call the coroutine function, e.g. self.start(self.move())");
      if (!rt->svc.coroutines)
        return RuntimeError("no coroutine manager in this session");
      auto& ids = inst->coroutines;
      ids.erase(
          std::remove_if(
              ids.begin(),
              ids.end(),
              [&](coroutine_id id) {
                return !rt->svc.coroutines->is_running(id);
              }),
          ids.end());
      if (static_cast<int>(ids.size()) >= rt->limits.max_coroutines)
        return RuntimeError(
            "too many running coroutines on this script (limit %d)",
            rt->limits.max_coroutines);
      std::int64_t gen = rt->retain(py_arg(1));
      inst->generators.insert(gen);
      coroutine_id id = rt->svc.coroutines->start(
          drive(rt->shared_from_this(), gen, inst->key));
      if (id != 0)
        ids.push_back(id);
      py_newint(py_retval(), static_cast<py_i64>(id));
      return true;
    });
    py_bindfunc(m, "stop_coroutine", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      impl* rt = current();
      if (rt->svc.coroutines && py_isint(py_arg(0)))
        rt->svc.coroutines->stop(
            static_cast<coroutine_id>(py_toint(py_arg(0))));
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "coroutine_running", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      impl* rt = current();
      bool running = rt->svc.coroutines && py_isint(py_arg(0)) &&
          rt->svc.coroutines->is_running(
              static_cast<coroutine_id>(py_toint(py_arg(0))));
      py_newbool(py_retval(), running);
      return true;
    });
    py_bindfunc(m, "subscribe", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(4);
      impl* rt = current();
      auto inst = instance_arg(rt, py_arg(0));
      if (!inst)
        return false;
      PY_CHECK_ARG_TYPE(1, tp_str);
      if (!py_callable(py_arg(2)))
        return TypeError("subscribe() needs a callable");
      if (!rt->svc.events)
        return RuntimeError("no event manager in this session");
      if (static_cast<int>(inst->subscriptions.size()) >=
          rt->limits.max_subscriptions)
        return RuntimeError(
            "too many subscriptions on this script (limit %d)",
            rt->limits.max_subscriptions);
      // Registered, so that event["channel"] is the name again.
      const key_t channel = script_bridge::script_key(py_tostr(py_arg(1)));
      std::int64_t fn = rt->retain(py_arg(2));
      inst->generators.insert(fn); // released with the instance
      std::weak_ptr<impl> weak = rt->shared_from_this();
      std::uint32_t ik = inst->key;
      event_handler handler = [weak, fn, ik](const event& e) {
        if (auto self = weak.lock())
          self->deliver_subscription(fn, ik, e);
      };
      subscription_id id;
      if (py_isnone(py_arg(3))) {
        id = rt->svc.events->subscribe(channel, handler);
      } else {
        std::uint32_t source = 0;
        if (dynamic_ptr t = script_bridge::ref_target(py_arg(3)))
          if (auto* o = dynamic_cast<object*>(t.get()))
            source = o->id().id;
        id = rt->svc.events->subscribe(channel, key_t{source}, handler);
      }
      inst->subscriptions.push_back(id);
      py_newint(py_retval(), static_cast<py_i64>(id));
      return true;
    });
    py_bindfunc(m, "unsubscribe", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(2);
      impl* rt = current();
      auto inst = instance_arg(rt, py_arg(0));
      if (!inst)
        return false;
      if (py_isint(py_arg(1)) && rt->svc.events) {
        auto id = static_cast<subscription_id>(py_toint(py_arg(1)));
        auto& subs = inst->subscriptions;
        if (std::find(subs.begin(), subs.end(), id) != subs.end()) {
          rt->svc.events->unsubscribe(id);
          subs.erase(std::remove(subs.begin(), subs.end(), id), subs.end());
        }
      }
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "log", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(3);
      impl* rt = current();
      auto inst = instance_arg(rt, py_arg(0));
      if (!inst)
        return false;
      std::string text = "[" + inst->object_name + "/" + inst->script + "] " +
          std::string{py_tostr(py_arg(2))};
      if (py_toint(py_arg(1)) >= 2)
        log_warning(kLogComponent, text);
      else
        log_info(kLogComponent, text);
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "slot_enabled", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      auto inst = instance_arg(current(), py_arg(0));
      if (!inst)
        return false;
      py_newbool(py_retval(), inst->enabled);
      return true;
    });
    py_bindfunc(m, "time_value", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      impl* rt = current();
      py_i64 which = py_toint(py_arg(0));
      py_newfloat(
          py_retval(),
          which == 0       ? rt->dt
              : which == 1 ? rt->time
              : which == 3 ? (rt->unscaled_dt < 0.0f ? rt->dt : rt->unscaled_dt)
              : which == 4 ? (rt->svc.time ? rt->svc.time->scale() : 1.0f)
                           : static_cast<double>(rt->frame));
      return true;
    });
    // genie.time.left: what the running callback may still use.
    py_bindfunc(m, "time_left", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(0);
      py_newfloat(py_retval(), current()->vm->callback_remaining_ms() / 1000.0);
      return true;
    });
    // genie.time.scale = x (spec/44_game_ui section 9.5).
    py_bindfunc(m, "set_time_scale", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      impl* rt = current();
      double v = 0.0;
      if (!py_castfloat(py_arg(0), &v))
        return false;
      if (rt->svc.time)
        rt->svc.time->set_scale(static_cast<float>(v));
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "send", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(3);
      impl* rt = current();
      PY_CHECK_ARG_TYPE(1, tp_str);
      dynamic_ptr t = script_bridge::ref_target(py_arg(0));
      auto* o = dynamic_cast<object*>(t.get());
      if (o == nullptr)
        return TypeError("send() target must be a live object");
      field params;
      if (!script_bridge::from_python(py_arg(2), params))
        return false;
      if (rt->messages.size() >= 4096)
        return RuntimeError("too many queued messages this frame");
      // `@genie.rpc` methods of classes with no instance here are forwarded
      // to the host or owner (spec/39_networking section 12.4).
      if (auto nm = rt->net(); nm && nm->active()) {
        const std::string name = py_tostr(py_arg(1));
        const std::set<std::uint8_t> dests = rt->rpc_destinations(*o, name, *nm);
        if (!dests.empty()) {
          dynamic_ptr args;
          if (!rt->to_rpc_args(params.is<dynamic_ptr>() ? params.as<dynamic_ptr>().get() : nullptr, args))
            return false;
          try {
            for (std::uint8_t dest : dests)
              nm->send_rpc(*o, name, args, dest);
          } catch (const std::exception& ex) {
            return RuntimeError("%s", ex.what());
          }
        }
      }
      rt->messages.push_back(
          {o->id().id,
           py_tostr(py_arg(1)),
           params.is<dynamic_ptr>() ? params.as<dynamic_ptr>()
                                    : dynamic_ptr{nullptr}});
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "publish", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(3);
      impl* rt = current();
      PY_CHECK_ARG_TYPE(0, tp_str);
      if (!rt->svc.events)
        return RuntimeError("no event manager in this session");
      std::uint32_t source = 0;
      if (dynamic_ptr t = script_bridge::ref_target(py_arg(1)))
        if (auto* o = dynamic_cast<object*>(t.get()))
          source = o->id().id;
      field params;
      if (!script_bridge::from_python(py_arg(2), params))
        return false;
      const key_t channel = script_bridge::script_key(py_tostr(py_arg(0)));
      rt->svc.events->send(
          channel,
          key_t{source},
          params.is<dynamic_ptr>() ? params.as<dynamic_ptr>()
                                   : dynamic_ptr{std::make_shared<dynamic>()});
      rt->published.insert(channel);
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "find_object", [](int argc, py_StackRef argv) -> bool {
      return find_objects_impl(argc, argv, /*first=*/true, 0);
    });
    py_bindfunc(m, "find_objects", [](int argc, py_StackRef argv) -> bool {
      return find_objects_impl(argc, argv, /*first=*/false, 0);
    });
    py_bindfunc(m, "find_by_tag", [](int argc, py_StackRef argv) -> bool {
      return find_objects_impl(argc, argv, /*first=*/false, 1);
    });
    py_bindfunc(m, "objects_with", [](int argc, py_StackRef argv) -> bool {
      return find_objects_impl(argc, argv, /*first=*/false, 2);
    });
    py_bindfunc(m, "spawn", [](int argc, py_StackRef argv) -> bool {
      return current()->spawn(argc, argv);
    });
    py_bindfunc(m, "clone", [](int argc, py_StackRef argv) -> bool {
      return current()->clone(argc, argv);
    });
    py_bindfunc(m, "instantiate", [](int argc, py_StackRef argv) -> bool {
      return current()->instantiate(argc, argv);
    });
    py_bindfunc(m, "destroy", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      dynamic_ptr t = script_bridge::ref_target(py_arg(0));
      auto* o = dynamic_cast<object*>(t.get());
      if (o == nullptr)
        return TypeError("destroy() takes a live object");
      current()->pending_destroy.insert(o->id().id);
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "load_scene", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(2);
      PY_CHECK_ARG_TYPE(0, tp_str);
      impl* rt = current();
      key_t name{0U};
      if (py_isstr(py_arg(1))) {
        name = key_t{std::string{py_tostr(py_arg(1))}};
      } else {
        // Default: the scene of the script currently running.
        name = rt->current_scene;
      }
      if (name.id == 0)
        return ValueError(
            "load(): no scene name given and no calling script scene");
      rt->pending_loads.push_back({py_tostr(py_arg(0)), name, rt->current_scene});
      py_newnone(py_retval());
      return true;
    });
    // ── genie.world (docs/worlds.md) ──────────────────────────────────────
    py_bindfunc(m, "load_world", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      PY_CHECK_ARG_TYPE(0, tp_str);
      const std::string path = py_tostr(py_arg(0));
      asset_ptr world;
      try {
        if (impl* rt = current(); rt->svc.assets)
          world = rt->svc.assets->load_sync(path, "WorldAsset"_key);
      } catch (const std::exception& e) {
        return py_exception(tp_ValueError, "world(): %s", e.what());
      }
      if (!world || world->state() != "loaded"_key)
        return py_exception(tp_ValueError, "world(): cannot load '%s'", path.c_str());
      script_bridge::push_ref(py_retval(), dynamic_ptr{std::static_pointer_cast<dynamic>(world)});
      return true;
    });
    py_bindfunc(m, "scene_file", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      auto* sc = dynamic_cast<scene*>(script_bridge::ref_target(py_arg(0)).get());
      if (sc == nullptr)
        return TypeError("expected a scene path or a scene");
      py_newstr(py_retval(), sc->source_path().c_str());
      return true;
    });
    py_bindfunc(m, "load_scene_async", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(5);
      PY_CHECK_ARG_TYPE(0, tp_str);
      impl* rt = current();
      if (!rt->svc.loader || !rt->svc.scenes)
        return RuntimeError("load_async(): asynchronous loading is not available");
      scene_load_request request;
      request.path = py_tostr(py_arg(0));
      if (py_isstr(py_arg(1)))
        request.name = py_tostr(py_arg(1));
      else if (rt->current_scene.id != 0)
        request.name = key_name(rt->current_scene);
      if (py_isstr(py_arg(2)))
        request.loading_scene = py_tostr(py_arg(2));
      if (py_isbool(py_arg(3)))
        request.activate = py_tobool(py_arg(3));
      if (!py_checktype(py_arg(4), tp_list))
        return false;
      for (int i = 0; i < py_list_len(py_arg(4)); ++i) {
        py_Ref item = py_list_getitem(py_arg(4), i);
        if (!py_isstr(item))
          return TypeError("load_async(): preload takes asset paths");
        request.preload.emplace_back(py_tostr(item));
      }
      try {
        rt->svc.loader->load_async(request);
      } catch (const std::exception& e) {
        return ValueError("%s", e.what());
      }
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "set_active_scene", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      PY_CHECK_ARG_TYPE(0, tp_str);
      impl* rt = current();
      try {
        if (rt->svc.scenes)
          rt->svc.scenes->set_active(key_t{std::string{py_tostr(py_arg(0))}});
      } catch (const std::exception& e) {
        return ValueError("%s", e.what());
      }
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "unload_scene", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      PY_CHECK_ARG_TYPE(0, tp_str);
      current()->pending_unloads.emplace_back(std::string{py_tostr(py_arg(0))});
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "previous_scene", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(0);
      impl* rt = current();
      const key_t previous = rt->svc.scenes ? rt->svc.scenes->previous() : key_t{0U};
      py_newstr(py_retval(), previous.id != 0 ? key_name(previous).c_str() : "");
      return true;
    });
    // ── genie.save / genie.globals (spec/43_persistence) ──────────────────
    py_bindfunc(m, "global_scene", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(0);
      impl* rt = current();
      scene_ptr g = rt->svc.scenes ? rt->svc.scenes->global_scene() : nullptr;
      script_bridge::push_ref(py_retval(), dynamic_ptr{std::static_pointer_cast<dynamic>(g)});
      return true;
    });
    py_bindfunc(m, "save_game", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(5);
      PY_CHECK_ARG_TYPE(0, tp_str);
      impl* rt = current();
      if (!rt->svc.saves)
        return RuntimeError("saving is not available in this session");
      save_request r;
      r.slot = py_tostr(py_arg(0));
      if (!rt->object_ids_arg(py_arg(1), r.objects))
        return false;
      r.scene = py_tobool(py_arg(2));
      r.globals = py_tobool(py_arg(3));
      if (!py_isnone(py_arg(4))) {
        if (!py_isdict(py_arg(4)))
          return TypeError("meta must be a dict of bool/int/float/str");
        r.meta = dynamic_ptr{key_t{0U}, {}};
        bool ok = py_dict_apply(
            py_arg(4),
            [](py_Ref k, py_Ref v, void* c) -> bool {
              auto* meta = static_cast<dynamic*>(c);
              if (!py_isstr(k))
                return TypeError("meta keys must be str");
              field value;
              if (!(py_isbool(v) || py_isint(v) || py_isfloat(v) || py_isstr(v)))
                return TypeError("meta values must be bool, int, float or str");
              if (!script_bridge::from_python(v, value))
                return false;
              const std::string name = py_tostr(k);
              register_key_name(hash(name.c_str()), name);
              (*meta)[key_t{name}] = value;
              return true;
            },
            r.meta.get());
        if (!ok)
          return false;
      }
      try {
        py_newint(py_retval(), rt->svc.saves->save(r));
      } catch (const std::exception& e) {
        return RuntimeError("%s", e.what());
      }
      return true;
    });
    py_bindfunc(m, "load_game", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(3);
      PY_CHECK_ARG_TYPE(0, tp_str);
      impl* rt = current();
      if (!rt->svc.saves)
        return RuntimeError("loading is not available in this session");
      load_request r;
      r.slot = py_tostr(py_arg(0));
      if (py_isstr(py_arg(1)))
        r.loading_scene = py_tostr(py_arg(1));
      r.reload_scene = py_tobool(py_arg(2));
      try {
        py_newint(py_retval(), rt->svc.saves->load(r));
      } catch (const std::exception& e) {
        return RuntimeError("%s", e.what());
      }
      return true;
    });
    py_bindfunc(m, "list_saves", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(0);
      impl* rt = current();
      py_newlist(py_retval());
      if (!rt->svc.saves)
        return true;
      py_Ref list = py_pushtmp();
      py_assign(list, py_retval());
      for (const dynamic_ptr& row : rt->svc.saves->list()) {
        py_Ref d = py_pushtmp();
        push_save_info(d, *row);
        py_list_append(list, d);
        py_pop();
      }
      py_assign(py_retval(), list);
      py_pop();
      return true;
    });
    py_bindfunc(m, "save_info", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      PY_CHECK_ARG_TYPE(0, tp_str);
      impl* rt = current();
      if (!rt->svc.saves)
        return RuntimeError("saving is not available in this session");
      try {
        dynamic_ptr row = rt->svc.saves->info(py_tostr(py_arg(0)));
        push_save_info(py_retval(), *row);
      } catch (const std::exception& e) {
        return RuntimeError("%s", e.what());
      }
      return true;
    });
    py_bindfunc(m, "save_exists", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      PY_CHECK_ARG_TYPE(0, tp_str);
      impl* rt = current();
      try {
        py_newbool(py_retval(), rt->svc.saves && rt->svc.saves->exists(py_tostr(py_arg(0))));
      } catch (const std::exception& e) {
        return ValueError("%s", e.what());
      }
      return true;
    });
    py_bindfunc(m, "delete_save", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      PY_CHECK_ARG_TYPE(0, tp_str);
      impl* rt = current();
      try {
        if (rt->svc.saves)
          rt->svc.saves->remove(py_tostr(py_arg(0)));
      } catch (const std::exception& e) {
        return ValueError("%s", e.what());
      }
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "reset_globals", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(0);
      impl* rt = current();
      if (rt->svc.saves)
        rt->svc.saves->reset_globals();
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "stash", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(2);
      PY_CHECK_ARG_TYPE(0, tp_str);
      impl* rt = current();
      if (!rt->svc.saves)
        return RuntimeError("stashing is not available in this session");
      std::vector<std::uint32_t> ids;
      if (!rt->object_ids_arg(py_arg(1), ids))
        return false;
      try {
        rt->svc.saves->stash(py_tostr(py_arg(0)), ids);
      } catch (const std::exception& e) {
        return RuntimeError("%s", e.what());
      }
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "unstash", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      PY_CHECK_ARG_TYPE(0, tp_str);
      impl* rt = current();
      if (!rt->svc.saves)
        return RuntimeError("stashing is not available in this session");
      try {
        py_newint(py_retval(), rt->svc.saves->unstash(py_tostr(py_arg(0))));
      } catch (const std::exception& e) {
        return RuntimeError("%s", e.what());
      }
      return true;
    });
    py_bindfunc(m, "has_stash", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      PY_CHECK_ARG_TYPE(0, tp_str);
      impl* rt = current();
      py_newbool(py_retval(), rt->svc.saves && rt->svc.saves->has_stash(py_tostr(py_arg(0))));
      return true;
    });
    py_bindfunc(m, "clear_stash", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      PY_CHECK_ARG_TYPE(0, tp_str);
      impl* rt = current();
      if (rt->svc.saves)
        rt->svc.saves->clear_stash(py_tostr(py_arg(0)));
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "quit", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(0);
      impl* rt = current();
      if (rt->svc.request_quit)
        rt->svc.request_quit();
      py_newnone(py_retval());
      return true;
    });
    // genie.platform
    py_bindfunc(m, "platform_json", [](int argc, py_StackRef argv) -> bool {
      (void)argv;
      PY_CHECK_ARGC(0);
      const platform::info& p = platform::current();
      const nlohmann::json doc = {{"os", p.os}, {"mobile", p.mobile}, {"touch", p.touch}, {"quality", p.quality},
          {"cpu_cores", p.cpu_cores}, {"memory_mb", p.memory_mb}, {"tags", p.tags()},
          {"all_tags", platform::all_tags()}};
      py_newstr(py_retval(), doc.dump().c_str());
      return true;
    });
    py_bindfunc(m, "config_json", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      PY_CHECK_ARG_TYPE(0, tp_str);
      const std::string path = py_tostr(py_arg(0));
      if (!is_script_setting(path))
        return ValueError("platform.setting() reads game.*, video.*, render.*, audio.* and controls.*");
      py_newstr(py_retval(), config_scalar_json(path).c_str());
      return true;
    });
    py_bindfunc(m, "open_url", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      PY_CHECK_ARG_TYPE(0, tp_str);
      const std::string url = py_tostr(py_arg(0));
      if (!is_web_address(url))
        return ValueError("open_url() takes a web address that starts with https:// or http://");
      impl* rt = current();
      py_newbool(py_retval(), rt->svc.open_url && rt->svc.open_url(url));
      return true;
    });
    py_bindfunc(m, "scene_names", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(0);
      impl* rt = current();
      py_newlist(py_retval());
      py_Ref list = py_pushtmp();
      py_assign(list, py_retval());
      if (rt->svc.scenes) {
        rt->svc.scenes->for_each_scene([&](key_t name, scene&) {
          py_Ref s = py_pushtmp();
          py_newstr(s, key_name(name).c_str());
          py_list_append(list, s);
          py_pop();
        });
      }
      py_assign(py_retval(), list);
      py_pop();
      return true;
    });
    py_bindfunc(m, "manager", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      PY_CHECK_ARG_TYPE(0, tp_str);
      impl* rt = current();
      std::string n = py_tostr(py_arg(0));
      dynamic_ptr mgr = n == "audio" ? rt->svc.audio
          : n == "input"             ? rt->svc.input
          : n == "cursor"            ? rt->svc.cursor
          : n == "nav"               ? rt->svc.nav
          : n == "physics"           ? rt->svc.physics
          : n == "vision"            ? rt->svc.vision
          : n == "animation"         ? rt->svc.animation
          : n == "packages"          ? rt->svc.packages
          : n == "localization"      ? rt->svc.localization
          : n == "ui"                ? rt->svc.ui
          : n == "settings"          ? rt->svc.settings
          : n == "assets"
          ? dynamic_ptr{std::static_pointer_cast<dynamic>(rt->svc.assets)}
          : dynamic_ptr{nullptr};
      script_bridge::push_ref(py_retval(), mgr);
      return true;
    });
    // ── Multiplayer (spec/39_networking section 12) ─────────────────────────
    netvars_type = py_newtype("NetVars", tp_object, m, nullptr);
    py_tpsetfinal(netvars_type);
    py_bindmagic(netvars_type, py_name("__getattr__"), [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(2);
      auto* ud = static_cast<netvars_ud*>(py_touserdata(py_arg(0)));
      const std::string name{py_tosv(py_arg(1)).data, static_cast<std::size_t>(py_tosv(py_arg(1)).size)};
      return current()->netvar_get(ud->object_id, name);
    });
    py_tphookattributes(
        netvars_type, nullptr,
        [](py_Ref self, py_Name pname, py_Ref value) -> bool {
          auto* ud = static_cast<netvars_ud*>(py_touserdata(self));
          if (!current()->netvar_set(ud->object_id, py_name2str(pname), value))
            return false;
          py_newnone(py_retval());
          return true;
        },
        nullptr, nullptr);
    py_bindfunc(m, "net_proxy", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      dynamic_ptr t = script_bridge::ref_target(py_arg(0));
      auto* o = dynamic_cast<object*>(t.get());
      if (o == nullptr)
        return TypeError("net: expected a live object");
      current()->push_net_proxy(py_retval(), o->id().id);
      return true;
    });
    py_bindfunc(m, "mp_predicted", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      impl* rt = current();
      dynamic_ptr t = script_bridge::ref_target(py_arg(0));
      auto* o = dynamic_cast<object*>(t.get());
      if (o == nullptr)
        return TypeError("predicted() target must be a live object");
      auto nm = rt->net();
      py_newbool(py_retval(), nm && nm->predicts(*o));
      return true;
    });
    py_bindfunc(m, "mp_broadcast", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(3);
      PY_CHECK_ARG_TYPE(1, tp_str);
      impl* rt = current();
      dynamic_ptr t = script_bridge::ref_target(py_arg(0));
      auto* o = dynamic_cast<object*>(t.get());
      if (o == nullptr)
        return TypeError("broadcast() target must be a live object");
      const std::string name = py_tostr(py_arg(1));
      if (name.empty() || name[0] == '_')
        return ValueError("broadcast(): '%s' is not a public method name", name.c_str());
      field params;
      if (!script_bridge::from_python(py_arg(2), params))
        return false;
      const dynamic* raw = params.is<dynamic_ptr>() ? params.as<dynamic_ptr>().get() : nullptr;
      auto nm = rt->net();
      if (nm && nm->active()) {
        if (!nm->is_host() && !nm->is_authority(*o))
          return py_exception(tp_PermissionError,
              "broadcast(): only the network host or the object's authority may broadcast");
        dynamic_ptr args;
        if (!rt->to_rpc_args(raw, args))
          return false;
        try {
          nm->send_rpc(*o, name, args, 0);
        } catch (const std::exception& ex) {
          return RuntimeError("%s", ex.what());
        }
      }
      if (rt->messages.size() >= 4096)
        return RuntimeError("too many queued messages this frame");
      pending_message msg{o->id().id, name, params.is<dynamic_ptr>() ? params.as<dynamic_ptr>() : dynamic_ptr{nullptr}};
      msg.rpc = true;
      msg.sender = rt->net_local_peer();
      rt->messages.push_back(std::move(msg));
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "net_role", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(2);
      impl* rt = current();
      auto inst = instance_arg(rt, py_arg(0));
      if (!inst)
        return false;
      const py_i64 which = py_toint(py_arg(1));
      auto nm = rt->net();
      bool value = true;
      if (nm && nm->active()) {
        if (which == 0) {
          value = nm->is_host();
        } else {
          auto it = rt->objects.find(inst->object_id);
          auto o = it == rt->objects.end() ? nullptr : it->second.obj.lock();
          auto* obj = dynamic_cast<object*>(o.get());
          value = obj == nullptr || (which == 1 ? nm->is_owner(*obj) : nm->is_authority(*obj));
        }
      }
      py_newbool(py_retval(), value);
      return true;
    });
    py_bindfunc(m, "mp_state", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      impl* rt = current();
      const py_i64 which = py_toint(py_arg(0));
      if (which == 0)
        py_newbool(py_retval(), rt->net_active());
      else if (which == 1)
        py_newbool(py_retval(), rt->net_is_host());
      else if (which == 3 && rt->rpc_sender > 0)
        py_newint(py_retval(), rt->rpc_sender);
      else
        py_newint(py_retval(), rt->net_local_peer());
      return true;
    });
    py_bindfunc(m, "mp_peers", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(0);
      impl* rt = current();
      auto nm = rt->net();
      py_Ref list = py_pushtmp();
      py_newlist(list);
      std::vector<uint8_t> ids{1};
      std::vector<net_peer_stats> stats;
      if (nm && nm->active()) {
        ids = nm->peer_ids();
        stats = nm->stats();
      }
      for (uint8_t id : ids) {
        py_Ref d = py_pushtmp();
        py_newdict(d);
        py_Ref v = py_pushtmp();
        py_newint(v, id);
        py_dict_setitem_by_str(d, "id", v);
        const std::string name = nm ? nm->peer_name(id) : std::string{};
        py_newstr(v, name.c_str());
        py_dict_setitem_by_str(d, "name", v);
        float rtt = 0.0f;
        for (const auto& st : stats)
          if (st.peer == id)
            rtt = st.rtt_ms;
        py_newfloat(v, rtt);
        py_dict_setitem_by_str(d, "rtt_ms", v);
        py_pop();
        py_list_append(list, d);
        py_pop();
      }
      py_assign(py_retval(), list);
      py_pop();
      return true;
    });
    py_bindfunc(m, "mp_host", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(2);
      PY_CHECK_ARG_TYPE(0, tp_int);
      PY_CHECK_ARG_TYPE(1, tp_str);
      auto nm = current()->net();
      if (!nm)
        return RuntimeError("networking is not available in this session");
      const py_i64 port = py_toint(py_arg(0));
      const std::string mode = py_tostr(py_arg(1));
      if (port < 0 || port > 65535)
        return ValueError("port out of range");
      if (mode != "client_server" && mode != "p2p")
        return ValueError("mode must be 'client_server' or 'p2p'");
      try {
        // Opens a socket and reads the scene's file.
        const script_vm::limits_pause pause{*current()->vm};
        nm->host(static_cast<uint16_t>(port), mode == "p2p" ? net_mode::p2p : net_mode::client_server);
      } catch (const std::exception& ex) {
        return RuntimeError("%s", ex.what());
      }
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "mp_connect", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(2);
      PY_CHECK_ARG_TYPE(0, tp_str);
      PY_CHECK_ARG_TYPE(1, tp_int);
      auto nm = current()->net();
      if (!nm)
        return RuntimeError("networking is not available in this session");
      const py_i64 port = py_toint(py_arg(1));
      if (port < 0 || port > 65535)
        return ValueError("port out of range");
      try {
        // May look the host's name up.
        const script_vm::limits_pause pause{*current()->vm};
        nm->connect(py_tostr(py_arg(0)), static_cast<uint16_t>(port));
      } catch (const std::exception& ex) {
        return RuntimeError("%s", ex.what());
      }
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "mp_disconnect", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(0);
      if (auto nm = current()->net())
        nm->disconnect();
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "mp_check_owner", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      PY_CHECK_ARG_TYPE(0, tp_int);
      impl* rt = current();
      if (!rt->net_is_host())
        return py_exception(tp_PermissionError, "owner=: only the network host assigns owners");
      const py_i64 peer = py_toint(py_arg(0));
      if (peer < 0 || peer > 255)
        return ValueError("owner must be a peer id");
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "assign_owner", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(2);
      PY_CHECK_ARG_TYPE(1, tp_int);
      impl* rt = current();
      dynamic_ptr t = script_bridge::ref_target(py_arg(0));
      auto* obj = dynamic_cast<object*>(t.get());
      if (obj == nullptr)
        return TypeError("owner=: expected a live object");
      if (obj->find_component("NetworkComponent"_key) == nullptr)
        return ValueError("owner=: the object has no NetworkComponent");
      const auto peer = static_cast<uint8_t>(py_toint(py_arg(1)));
      try {
        if (auto nm = rt->net())
          nm->set_owner(*obj, peer);
        else if (auto* nc = dynamic_cast<network_component*>(obj->find_component("NetworkComponent"_key)))
          nc->set_owner(peer == 1 ? 0 : peer);
      } catch (const std::exception& ex) {
        return py_exception(tp_PermissionError, "%s", ex.what());
      }
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "storage_write", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(1);
      PY_CHECK_ARG_TYPE(0, tp_str);
      impl* rt = current();
      std::string text = py_tostr(py_arg(0));
      std::size_t cap = rt->limits.storage_bytes;
      if (text.size() > cap)
        return RuntimeError(
            "save data exceeds the %d byte storage limit",
            static_cast<int>(cap));
      if (rt->svc.resource_dir.empty())
        return RuntimeError("no session storage directory");
      std::error_code ec;
      std::filesystem::create_directories(rt->storage_path().parent_path(), ec);
      std::ofstream out(rt->storage_path(), std::ios::binary | std::ios::trunc);
      out << text;
      if (!out)
        return RuntimeError("could not write save data");
      out.close();
      sync_save_storage(); // browser: persist to IndexedDB
      py_newnone(py_retval());
      return true;
    });
    py_bindfunc(m, "net_request", [](int argc, py_StackRef argv) -> bool {
      PY_CHECK_ARGC(4);
      PY_CHECK_ARG_TYPE(0, tp_str);
      PY_CHECK_ARG_TYPE(1, tp_str);
      impl* rt = current();
      std::string method = py_tostr(py_arg(0));
      std::string url = py_tostr(py_arg(1));
      std::string host = url_host(url);
      auto allowed = split_hosts(
          config::get_as<std::string>("scripting.net.allowed_hosts", ""));
      if (host.empty() ||
          std::find(allowed.begin(), allowed.end(), host) == allowed.end())
        return py_exception(
            tp_PermissionError,
            "network access to '%s' is not allowed (scripting.net.allowed_hosts)",
            host.c_str());
      if (method != "GET")
        return py_exception(
            tp_NotImplementedError, "only GET requests are supported");
      if (!py_callable(py_arg(3)))
        return TypeError("on_done must be callable");
      if (rt->requests.size() >= 16)
        return RuntimeError("too many concurrent network requests");
      // The calling instance owns the callback (faulted on error).
      std::uint32_t owner = rt->current_instance;
      pending_request req;
      req.inst = owner;
      req.callback = rt->retain(py_arg(3));
      req.result = std::async(std::launch::async, [url] {
        return wish::net::http_get(url, 1 << 20, 10000);
      });
      rt->requests.push_back(std::move(req));
      py_newnone(py_retval());
      return true;
    });
  }

  static bool
  find_objects_impl(int argc, py_StackRef argv, bool first, int mode) {
    PY_CHECK_ARGC(2);
    PY_CHECK_ARG_TYPE(0, tp_str);
    impl* rt = current();
    std::string needle = py_tostr(py_arg(0));
    std::optional<key_t> scene_filter;
    if (!py_isnone(py_arg(1))) {
      scene_filter = scene_arg(rt, py_arg(1), nullptr);
      if (!scene_filter)
        return ValueError("unknown scene");
    }
    py_newlist(py_retval());
    py_Ref list = py_pushtmp();
    py_assign(list, py_retval());
    for (std::uint32_t id : rt->object_order) {
      auto it = rt->objects.find(id);
      if (it == rt->objects.end())
        continue;
      if (scene_filter && it->second.scene.id != scene_filter->id)
        continue;
      // genie.scene.find() searches the running scene; genie.globals the
      // global tree (spec/43_persistence section 6.3).
      if (!scene_filter && it->second.scene == scene_manager::global_key())
        continue;
      auto o = it->second.obj.lock();
      if (!o)
        continue;
      bool match = false;
      if (mode == 0) {
        match = o->get_as<std::string>("name"_key) == needle;
      } else if (mode == 1) {
        std::string tags = "," + o->get_as<std::string>("tags"_key) + ",";
        tags.erase(std::remove(tags.begin(), tags.end(), ' '), tags.end());
        match = tags.find("," + needle + ",") != std::string::npos;
      } else {
        auto* comps = o->findField<dynamic_ptr>("components"_key);
        match =
            comps && *comps && (*comps)->findField(key_t{needle}) != nullptr;
      }
      if (!match)
        continue;
      py_Ref r = py_pushtmp();
      script_bridge::push_object_ref(r, id);
      if (first) {
        py_assign(py_retval(), r);
        py_shrink(2);
        return true;
      }
      py_list_append(list, r);
      py_pop();
    }
    if (first)
      py_newnone(py_retval());
    else
      py_assign(py_retval(), list);
    py_pop();
    return true;
  }

  /// Layer to attach new top-level objects to.
  layer* target_layer(scene& sc, const std::string& wanted) {
    layer* chosen = nullptr;
    sc.for_each_layer_ordered([&](key_t name, layer& lyr) {
      if (chosen && wanted.empty())
        return;
      if (wanted.empty() || key_name(name) == wanted)
        chosen = &lyr;
    });
    return chosen;
  }

  void attach_new_object(
      const std::shared_ptr<object>& obj,
      object* parent,
      layer* lyr,
      key_t scene_name) {
    key_t entry{
        obj->get_as<std::string>("name"_key) + "#" +
        std::to_string(obj->id().id)};
    dynamic_ptr as_dyn{std::static_pointer_cast<dynamic>(obj)};
    if (parent != nullptr) {
      // add_child() links and indexes the new subtree alone.
      parent->add_child(entry, as_dyn);
      auto ud = std::dynamic_pointer_cast<object_parent>(parent->getUserdata());
      if (ud && ud->owning_layer)
        ud->owning_layer->mark_dirty(*obj);
    } else {
      lyr->add_object(entry, as_dyn);
      lyr->mark_dirty(*obj);
    }
    const size_t walked = object_order.size();
    walk_object(as_dyn, scene_name); // appends the subtree's ids
    awaiting_scripts.insert(object_order.begin() + static_cast<std::ptrdiff_t>(walked), object_order.end());
    spawned = true;
    if (svc.scenes)
      if (auto sc = svc.scenes->find(scene_name))
        sc->index_subtree(*obj);
  }

  bool spawn(int argc, py_StackRef argv) {
    PY_CHECK_ARGC(6);
    PY_CHECK_ARG_TYPE(0, tp_str);
    if (!py_isdict(py_arg(2)))
      return TypeError(
          "components must be a dict of class name -> dict of fields");
    // Parent / scene / layer.
    object* parent = nullptr;
    key_t scene_name{0U};
    if (!py_isnone(py_arg(3))) {
      dynamic_ptr p = script_bridge::ref_target(py_arg(3));
      parent = dynamic_cast<object*>(p.get());
      if (parent == nullptr)
        return TypeError("parent must be a live object");
      scene_name = objects[parent->id().id].scene;
    } else {
      auto s = scene_arg(this, py_arg(4), nullptr);
      scene_name = s ? *s : current_scene;
    }
    scene_ptr sc = svc.scenes ? svc.scenes->find(scene_name) : nullptr;
    if (!sc)
      return ValueError("spawn(): unknown scene");
    layer* lyr = nullptr;
    if (parent == nullptr) {
      lyr = target_layer(*sc, py_isstr(py_arg(5)) ? py_tostr(py_arg(5)) : "");
      if (lyr == nullptr)
        return ValueError("spawn(): the scene has no such layer");
    }
    auto obj = object::create(py_tostr(py_arg(0)));
    // Components.
    struct ctx_t {
      object* obj;
      bool ok;
    } ctx{obj.get(), true};
    bool ok = py_dict_apply(
        py_arg(2),
        [](py_Ref k, py_Ref v, void* c) -> bool {
          auto* cx = static_cast<ctx_t*>(c);
          if (!py_isstr(k) || !py_isdict(v)) {
            cx->ok = false;
            return TypeError(
                "components: expected {'ClassName': {field: value}}");
          }
          key_t klass{std::string{py_tostr(k)}};
          dynamic_ptr comp = dynamic::create_instance(key_t{"genie"}, klass);
          if (!comp || dynamic_cast<component*>(comp.get()) == nullptr) {
            cx->ok = false;
            return ValueError("unknown component class '%s'", py_tostr(k));
          }
          struct fctx_t {
            dynamic* comp;
          } fctx{comp.get()};
          bool fok = py_dict_apply(
              v,
              [](py_Ref fk, py_Ref fv, void* fc) -> bool {
                auto* f = static_cast<fctx_t*>(fc);
                if (!py_isstr(fk))
                  return TypeError("field names must be str");
                key_t name{std::string{py_tostr(fk)}};
                if (!script_bridge::field_readable(*f->comp, name))
                  return py_exception(
                      tp_AttributeError,
                      "'%s' is not a script-visible field",
                      py_tostr(fk));
                field* existing = f->comp->findField(name);
                field converted;
                if (!script_bridge::from_python(fv, converted, existing))
                  return false;
                (*f->comp)[name] = std::move(converted);
                return true;
              },
              &fctx);
          if (!fok) {
            cx->ok = false;
            return false;
          }
          cx->obj->set_component(klass, comp);
          return true;
        },
        &ctx);
    if (!ok || !ctx.ok)
      return false;
    if (!py_isnone(py_arg(1))) {
      if (!py_istype(py_arg(1), tp_vec2))
        return TypeError("at must be a vec2");
      c11_vec2 at = py_tovec2(py_arg(1));
      auto* pose = dynamic_cast<pose_component*>(
          obj->find_component(key_t{"PoseComponent"}));
      if (pose == nullptr) {
        auto p = dynamic::instantiate<pose_component>(
            key_t{"genie"}, key_t{"PoseComponent"});
        obj->set_component(
            key_t{"PoseComponent"},
            dynamic_ptr{std::static_pointer_cast<dynamic>(p)});
        pose = p.get();
      }
      pose->set_position(at.data[0], at.data[1]);
    }
    attach_new_object(obj, parent, lyr, scene_name);
    script_bridge::push_object_ref(py_retval(), obj->id().id);
    return true;
  }

  /// genie.scene.instantiate(path, at, parent, name, scene, layer): a linked
  /// prefab instance (spec/24_prefabs), attached like spawn().
  bool instantiate(int argc, py_StackRef argv) {
    PY_CHECK_ARGC(6);
    PY_CHECK_ARG_TYPE(0, tp_str);
    if (!svc.make_prefab_instance)
      return RuntimeError("instantiate(): prefabs are not available");
    object* parent = nullptr;
    key_t scene_name{0U};
    if (!py_isnone(py_arg(2))) {
      dynamic_ptr p = script_bridge::ref_target(py_arg(2));
      parent = dynamic_cast<object*>(p.get());
      if (parent == nullptr)
        return TypeError("parent must be a live object");
      scene_name = objects[parent->id().id].scene;
    } else {
      auto s = scene_arg(this, py_arg(4), nullptr);
      scene_name = s ? *s : current_scene;
    }
    scene_ptr sc = svc.scenes ? svc.scenes->find(scene_name) : nullptr;
    if (!sc)
      return ValueError("instantiate(): unknown scene");
    layer* lyr = nullptr;
    if (parent == nullptr) {
      lyr = target_layer(*sc, py_isstr(py_arg(5)) ? py_tostr(py_arg(5)) : "");
      if (lyr == nullptr)
        return ValueError("instantiate(): the scene has no such layer");
    }
    std::shared_ptr<object> obj;
    try {
      obj = svc.make_prefab_instance(py_tostr(py_arg(0)));
    } catch (const std::exception& e) {
      return RuntimeError("instantiate(): %s", e.what());
    }
    if (py_isstr(py_arg(3)))
      (*obj)["name"_key] = std::string{py_tostr(py_arg(3))};
    if (!py_isnone(py_arg(1))) {
      if (!py_istype(py_arg(1), tp_vec2))
        return TypeError("at must be a vec2");
      c11_vec2 at = py_tovec2(py_arg(1));
      auto* pose = dynamic_cast<pose_component*>(obj->find_component(key_t{"PoseComponent"}));
      if (pose == nullptr) {
        auto p = dynamic::instantiate<pose_component>(key_t{"genie"}, key_t{"PoseComponent"});
        obj->set_component(key_t{"PoseComponent"}, dynamic_ptr{std::static_pointer_cast<dynamic>(p)});
        pose = p.get();
      }
      pose->set_position(at.data[0], at.data[1]);
    }
    attach_new_object(obj, parent, lyr, scene_name);
    script_bridge::push_object_ref(py_retval(), obj->id().id);
    return true;
  }

  /// A clone shares its components' owner back-pointers with the original
  /// until they are re-attached.
  static void relink_components(object& obj) {
    if (auto* comps = obj.findField<dynamic_ptr>("components"_key);
        comps && *comps) {
      std::vector<std::pair<key_t, dynamic_ptr>> all;
      (*comps)->forEach([&](key_t k, const field& f) {
        if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>())
          all.emplace_back(k, f.as<dynamic_ptr>());
      });
      for (auto& [k, c] : all)
        obj.set_component(k, c);
    }
    if (auto* children = obj.findField<dynamic_ptr>("children"_key);
        children && *children) {
      (*children)->forEach([&](key_t, const field& f) {
        if (f.is<dynamic_ptr>())
          if (auto* c = dynamic_cast<object*>(f.as<dynamic_ptr>().get()))
            relink_components(*c);
      });
    }
  }

  bool clone(int argc, py_StackRef argv) {
    PY_CHECK_ARGC(4);
    dynamic_ptr src = script_bridge::ref_target(py_arg(0));
    auto* original = dynamic_cast<object*>(src.get());
    if (original == nullptr)
      return TypeError("clone() takes a live object");
    auto copy = std::dynamic_pointer_cast<object>(
        std::shared_ptr<dynamic>(original->clone_ptr()));
    if (!copy)
      return RuntimeError("clone failed");
    assign_fresh_object_ids(*copy);
    // A copy of a node inside a prefab instance is an object the instance
    // added, not a second prefab node (spec/24_prefabs D5).
    if (is_locked_prefab_node(*original))
      detach_prefab_ids(*copy);
    relink_components(*copy);
    if (py_isstr(py_arg(1)))
      (*copy)["name"_key] = std::string{py_tostr(py_arg(1))};
    link_parents(*copy);
    key_t scene_name = objects[original->id().id].scene;
    object* parent = nullptr;
    layer* lyr = nullptr;
    if (!py_isnone(py_arg(3))) {
      parent =
          dynamic_cast<object*>(script_bridge::ref_target(py_arg(3)).get());
      if (parent == nullptr)
        return TypeError("parent must be a live object");
    } else {
      auto ud =
          std::dynamic_pointer_cast<object_parent>(original->getUserdata());
      parent = ud ? ud->parent : nullptr;
      lyr = ud ? ud->owning_layer : nullptr;
      if (parent == nullptr && lyr == nullptr)
        return RuntimeError("clone(): the original is not attached to a scene");
    }
    if (!py_isnone(py_arg(2))) {
      if (!py_istype(py_arg(2), tp_vec2))
        return TypeError("at must be a vec2");
      c11_vec2 at = py_tovec2(py_arg(2));
      if (auto* pose = dynamic_cast<pose_component*>(
              copy->find_component(key_t{"PoseComponent"})))
        pose->set_position(at.data[0], at.data[1]);
    }
    attach_new_object(copy, parent, lyr, scene_name);
    script_bridge::push_object_ref(py_retval(), copy->id().id);
    return true;
  }

  void deliver_subscription(
      std::int64_t fn,
      std::uint32_t inst_key,
      const event& e) {
    std::lock_guard lock(mutex);
    auto inst = by_key.count(inst_key) ? by_key[inst_key].lock() : nullptr;
    if (!inst || inst->state != inst_state::ok || !vm)
      return;
    script_vm::entry en(*vm);
    perf::attributed_scope perf_scope(perf::system_id::scripts, perf::attribution_kind::script, inst->script);
    stack_mark mark;
    py_Ref f = py_pushtmp();
    if (!fetch(fn, f)) {
      py_pop();
      return;
    }
    py_Ref ev = py_pushtmp();
    py_newdict(ev);
    py_Ref tmp = py_pushtmp();
    py_newstr(tmp, key_name(e.channel).c_str());
    py_dict_setitem_by_str(ev, "channel", tmp);
    if (e.source_id.id != 0 && objects.count(e.source_id.id))
      script_bridge::push_object_ref(tmp, e.source_id.id);
    else
      py_newnone(tmp);
    py_dict_setitem_by_str(ev, "source", tmp);
    push_dynamic_as_dict(tmp, e.params.get());
    py_dict_setitem_by_str(ev, "params", tmp);
    py_pop();
    caller_scope caller(*this, *inst);
    if (!py_call(f, 1, ev)) {
      script_result r = en.take_error();
      fault(*inst, r);
      return;
    }
    py_shrink(2);
  }
};

// ── script_runtime ───────────────────────────────────────────────────────────

script_runtime::script_runtime(script_services services, script_limits limits)
    : impl_(std::make_shared<impl>(std::move(services), limits)) {
  impl_->subscribe_routes();
}

script_runtime::~script_runtime() {
  impl_->shutdown();
}

int64_t script_runtime::heap_bytes() const {
  std::lock_guard lock(impl_->mutex);
  return impl_->vm ? impl_->vm->heap_bytes() : 0;
}

void script_runtime::memory_usage(std::vector<perf::memory_item>& out) const {
  std::lock_guard lock(impl_->mutex);
  const impl& s = *impl_;
  auto add = [&](std::string name, std::string detail, std::size_t bytes) {
    if (bytes > 0)
      out.push_back({perf::memory_domain::system, perf::memory_category::scripts, std::move(name), std::move(detail),
          static_cast<uint64_t>(bytes)});
  };
  if (s.vm)
    add("Python heap", "all scripts", static_cast<std::size_t>(std::max<std::int64_t>(s.vm->heap_footprint(), 0)));

  struct script_total {
    std::size_t bytes = 0;
    int instances = 0;
  };
  std::map<std::string, script_total> scripts;
  for (const auto& [key, inst] : s.instances) {
    script_total& total = scripts[inst->script];
    ++total.instances;
    total.bytes += sizeof(impl::instance_rec) + sizeof(std::pair<const impl::inst_key, void*>) + 2 * kNodeOverhead +
        string_bytes(inst->object_name) + string_bytes(inst->script) + string_bytes(inst->class_name) +
        string_bytes(inst->error) + inst->coroutines.capacity() * sizeof(coroutine_id) +
        inst->generators.size() * (sizeof(std::int64_t) + kNodeOverhead) +
        inst->subscriptions.capacity() * sizeof(subscription_id);
    if (inst->snapshot)
      total.bytes += estimate_bytes(*inst->snapshot);
  }
  for (const auto& [path, total] : scripts)
    add(path, std::to_string(total.instances) + (total.instances == 1 ? " instance" : " instances"), total.bytes);

  std::size_t tables = s.objects.size() * (sizeof(std::pair<const std::uint32_t, impl::object_entry>) + kNodeOverhead) +
      s.objects.bucket_count() * sizeof(void*) + s.object_order.capacity() * sizeof(std::uint32_t) +
      s.messages.capacity() * sizeof(impl::pending_message);
  add("Object index", std::to_string(s.objects.size()) + " objects", tables);
}

std::uint64_t script_runtime::scene_walks() {
  std::lock_guard<std::recursive_mutex> lock{impl_->mutex};
  return impl_->walks;
}

void script_runtime::tick(float dt) {
  std::lock_guard lock(impl_->mutex);
  impl_->tick(dt);
}

void script_runtime::set_unscaled_dt(float dt) {
  std::lock_guard lock(impl_->mutex);
  impl_->unscaled_dt = dt;
}

void script_runtime::destroy_later(std::uint32_t object_id) {
  impl_->pending_destroy.insert(object_id);
}

void script_runtime::late_tick(float dt) {
  std::lock_guard lock(impl_->mutex);
  impl_->late_tick(dt);
}

void script_runtime::clear() {
  std::lock_guard lock(impl_->mutex);
  impl_->destroy_all(/*call_callbacks=*/true);
  impl_->pending_restore.clear();
}

void script_runtime::clear_scene_instances() {
  std::lock_guard lock(impl_->mutex);
  impl_->destroy_scene_instances(/*global_only=*/false);
}

void script_runtime::clear_global_instances() {
  std::lock_guard lock(impl_->mutex);
  impl_->destroy_scene_instances(/*global_only=*/true);
}

void script_runtime::prepare_save(const std::vector<std::uint32_t>& object_ids) {
  std::lock_guard lock(impl_->mutex);
  impl_->prepare_save(object_ids);
}

void script_runtime::release_objects(const std::vector<std::uint32_t>& object_ids) {
  std::lock_guard lock(impl_->mutex);
  impl_->release_objects(object_ids);
}

void script_runtime::mark_restored(const std::vector<std::uint32_t>& object_ids) {
  std::lock_guard lock(impl_->mutex);
  impl_->pending_restore.insert(object_ids.begin(), object_ids.end());
}

void script_runtime::queue_message(
    std::uint32_t object_id,
    std::string name,
    dynamic_ptr params) {
  std::lock_guard lock(impl_->mutex);
  impl_->messages.push_back(
      {object_id, std::move(name), std::move(params), -1});
}

void script_runtime::queue_call(
    std::uint32_t object_id,
    int32_t slot,
    std::string method,
    dynamic_ptr params) {
  std::lock_guard lock(impl_->mutex);
  impl_->messages.push_back(
      {object_id, std::move(method), std::move(params), std::max(0, slot)});
}

std::optional<field> script_runtime::storage_value(const std::string& key) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->vm || !impl_->internal)
    return std::nullopt;
  script_vm::entry e(*impl_->vm);
  stack_mark mark;
  py_Ref storage = py_getdict(impl_->internal, py_name("__storage__"));
  if (!storage || !py_isdict(storage))
    return std::nullopt;
  const int found = py_dict_getitem_by_str(storage, key.c_str());
  if (found <= 0) {
    if (found < 0)
      py_clearexc(nullptr);
    return std::nullopt;
  }
  py_Ref v = py_retval();
  if (!(py_isbool(v) || py_isint(v) || py_isfloat(v) || py_isstr(v)))
    return std::nullopt;
  field out;
  if (!script_bridge::from_python(v, out)) {
    py_clearexc(nullptr);
    return std::nullopt;
  }
  return std::optional<field>{std::in_place, out};
}

std::vector<script_slot_status> script_runtime::status() {
  std::lock_guard lock(impl_->mutex);
  std::vector<script_slot_status> out;
  for (auto& [k, inst] : impl_->instances) {
    script_slot_status s;
    s.scene = key_name(inst->scene);
    s.object_id = inst->object_id;
    s.object_name = inst->object_name;
    s.slot = inst->slot;
    s.script = inst->script;
    s.class_name = inst->cls ? inst->cls->name : inst->class_name;
    s.state = inst->state == impl::inst_state::ok
        ? (inst->enabled ? "ok" : "disabled")
        : inst->state == impl::inst_state::compile_error ? "compile_error"
                                                         : "faulted";
    s.error = inst->error;
    out.push_back(std::move(s));
  }
  return out;
}

std::size_t script_runtime::instance_count() {
  std::lock_guard lock(impl_->mutex);
  return impl_->instances.size();
}

dynamic_ptr script_runtime::script_state(
    std::uint32_t object_id,
    int32_t slot) {
  std::lock_guard lock(impl_->mutex);
  for (auto& [k, inst] : impl_->instances) {
    if (inst->object_id == object_id && inst->slot == slot) {
      if (!inst->snapshot)
        return dynamic_ptr{nullptr};
      dynamic_ptr out{std::make_shared<dynamic>(inst->snapshot->clone())};
      // The object's NetVars (spec/39_networking section 12.3).
      auto o = impl_->find_object(object_id);
      auto* obj = dynamic_cast<object*>(o.get());
      if (dynamic* map = obj ? impl::net_map_of(*obj, false) : nullptr)
        (*out)["net"_rkey] = dynamic_ptr{std::make_shared<dynamic>(map->clone())};
      return out;
    }
  }
  return dynamic_ptr{nullptr};
}

#if GENIE_ENABLE_SCRIPT_DEBUGGER
void script_runtime::set_debug_hooks(debug_hooks hooks) {
  std::lock_guard lock(impl_->mutex);
  impl_->dbg_hooks = std::move(hooks);
}

std::string script_runtime::debug_entry_label() {
  std::lock_guard lock(impl_->mutex);
  const impl::instance_rec* running = nullptr;
  for (const auto& [k, inst] : impl_->instances) {
    if (inst->key == impl_->current_instance) {
      running = inst.get();
      break;
    }
  }
  if (running == nullptr)
    return {};
  std::string label = impl_->current_callback != nullptr ? impl_->current_callback : "script";
  if (!running->class_name.empty())
    label += " - " + running->class_name;
  return label + " on '" + running->object_name +
      "' (slot " + std::to_string(running->slot) + ")";
}
#endif

dynamic_ptr script_runtime::param_schema(
    const std::string& script,
    const std::string& class_name,
    std::string* error) {
  std::lock_guard lock(impl_->mutex);
  if (!impl_->ensure_vm()) {
    if (error)
      *error = "scripting is unavailable in this session";
    return dynamic_ptr{nullptr};
  }
  std::string err;
  bool pending = false;
  auto mod = impl_->module_for(script, &err, &pending);
  if (!mod || !mod->ok) {
    if (error)
      *error = pending ? "script is still loading"
                       : (err.empty() && mod ? mod->error : err);
    return dynamic_ptr{nullptr};
  }
  auto cls = impl_->class_for(*mod, class_name, &err);
  if (!cls) {
    if (error)
      *error = err;
    return dynamic_ptr{nullptr};
  }
  auto schema = std::make_shared<dynamic>();
  auto kinds = std::make_shared<dynamic>();
  for (const auto& p : cls->params) {
    (*schema)[key_t{p.name}] = p.default_value;
    (*kinds)[key_t{p.name}] = p.kind;
  }
  (*schema)["__kind"_key] = dynamic_ptr{kinds};
  return dynamic_ptr{schema};
}

void script_runtime::reload(const std::string& script) {
  std::lock_guard lock(impl_->mutex);
  if (script.empty())
    impl_->reload_all = true;
  else
    impl_->pending_reload.insert(script);
}

bool script_runtime::any_pointer_listeners() {
  std::lock_guard lock(impl_->mutex);
  return impl_->pointer_listeners > 0;
}

bool script_runtime::wants_pointer_events(std::uint32_t object_id) {
  std::lock_guard lock(impl_->mutex);
  auto it = impl_->by_object.find(object_id);
  if (it == impl_->by_object.end())
    return false;
  for (auto& inst : it->second) {
    if (inst->state == impl::inst_state::ok && inst->enabled &&
        impl::has_pointer_callback(*inst))
      return true;
  }
  return false;
}

std::shared_ptr<script_vm> script_runtime::vm() {
  std::lock_guard lock(impl_->mutex);
  return impl_->vm;
}

} // namespace bdg::genie
