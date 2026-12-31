// MIT License © 2026 Binary Dice Games
/// @file script_manager.cpp
/// @brief Registers and implements the per-session script driver.
#include "src/scripting/script_manager.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/config/config.hpp"
#include "src/scene/ref_param.hpp"
#if GENIE_ENABLE_SCRIPT_DEBUGGER
#include "src/packaging/vfs.hpp"
#include "src/script_debug/script_debug_service.hpp"
#endif

#include <algorithm>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// Same stall clamp as coroutine_manager/animation_manager.
constexpr float kMaxDtSeconds = 0.25f;

std::uint32_t object_id_param(const dynamic& p) {
  if (dynamic_ptr obj = resolve_ref_param(p, "object"_key))
    return obj->get_as<key_t>("id"_key, key_t{0U}).id;
  if (const field* f = p.findField("object_id"_key)) {
    if (f->is<key_t>())
      return f->as<key_t>().id;
    if (f->is<int32_t>())
      return static_cast<std::uint32_t>(f->as<int32_t>());
  }
  return 0;
}

} // namespace

script_limits script_limits::from_config() {
  script_limits l;
  l.callback_ms = std::max(
      1, config::get_as<int32_t>("scripting.callback_ms", l.callback_ms));
  l.frame_ms =
      std::max(1, config::get_as<int32_t>("scripting.frame_ms", l.frame_ms));
  l.load_ms =
      std::max(1, config::get_as<int32_t>("scripting.load_ms", l.load_ms));
  l.overrun = std::max(1, config::get_as<int32_t>("scripting.overrun", l.overrun));
  l.heap_bytes = static_cast<std::int64_t>(std::max(
                     4, config::get_as<int32_t>("scripting.heap_mb", 64)))
      << 20;
  l.max_coroutines = std::max(
      1, config::get_as<int32_t>("scripting.max_coroutines", l.max_coroutines));
  l.max_subscriptions = std::max(
      1,
      config::get_as<int32_t>(
          "scripting.max_subscriptions", l.max_subscriptions));
  l.storage_bytes =
      static_cast<std::size_t>(
          std::max(1, config::get_as<int32_t>("scripting.storage_kb", 1024))) *
      1024;
  return l;
}

script_manager_ptr script_manager::instantiate(
    script_services services,
    script_limits limits) {
  auto mgr = std::make_shared<script_manager>(
      dynamic::instantiate("genie"_key, "__GenieScriptManager"_key));
  mgr->configure(std::move(services), limits);
  return mgr;
}

script_manager::script_manager(dynamic&& base) : dynamic(std::move(base)) {}

void script_manager::configure(script_services services, script_limits limits) {
#if GENIE_ENABLE_SCRIPT_DEBUGGER
  if (debug_thread_id_ != 0) {
    script_debug_service::instance().unregister_session(debug_thread_id_);
    debug_thread_id_ = 0;
  }
  std::shared_ptr<asset_manager> assets = services.assets;
  std::filesystem::path resource_dir = services.resource_dir;
#endif
  runtime_ = std::make_unique<script_runtime>(std::move(services), limits);
#if GENIE_ENABLE_SCRIPT_DEBUGGER
  // Every scripted session is a thread of the script debugger
  // (spec/58_script_debugger section 3.2).
  std::weak_ptr<asset_manager> weak_assets = assets;
  auto paths = std::make_shared<project_script_paths>(
      assets ? assets->sources() : source_tree{},
      resource_dir,
      [weak_assets](const std::string& asset) -> std::optional<std::string> {
        auto a = weak_assets.lock();
        return a ? vfs::read_all(a->file_path(asset)) : std::nullopt;
      });
  script_runtime* runtime = runtime_.get();
  auto& service = script_debug_service::instance();
  debug_thread_id_ = service.register_session(
      {std::string{}, paths, [runtime] { return runtime->debug_entry_label(); }});
  int id = debug_thread_id_;
  runtime_->set_debug_hooks(
      {[id](const std::shared_ptr<script_vm>& vm) {
         script_debug_service::instance().on_vm_ready(id, vm);
       },
       [id](std::string_view category, std::string_view text) {
         script_debug_service::instance().output(id, category, text);
       }});
#endif
}

script_manager::~script_manager() {
#if GENIE_ENABLE_SCRIPT_DEBUGGER
  if (debug_thread_id_ != 0)
    script_debug_service::instance().unregister_session(debug_thread_id_);
#endif
}

#if GENIE_ENABLE_SCRIPT_DEBUGGER
void script_manager::note_debugger_pause() {
  std::shared_ptr<script_vm> vm = runtime_ ? runtime_->vm() : nullptr;
  if (!vm)
    return;
  std::int64_t paused_ns = vm->take_paused_ns();
  if (paused_ns <= 0)
    return;
  // The next tick's dt excludes the pause.
  last_tick_ += std::chrono::duration_cast<std::chrono::steady_clock::duration>(
      std::chrono::nanoseconds(paused_ns));
  debugger_paused_ = true;
}

bool script_manager::take_debugger_pause() {
  note_debugger_pause(); // pauses in coroutine steps or late ticks too
  return std::exchange(debugger_paused_, false);
}
#endif

void script_manager::tick() {
  auto now = std::chrono::steady_clock::now();
  float dt;
  if (preroll_ >= 0.0f) {
    dt = preroll_;
    preroll_ = -1.0f;
  } else if (!clock_started_) {
    dt = 0.0f;
  } else {
    dt = std::chrono::duration<float>(now - last_tick_).count();
  }
  clock_started_ = true;
  last_tick_ = now;
  dt = std::min(dt, kMaxDtSeconds);
  last_unscaled_dt_ = dt;
  if (runtime_)
    runtime_->set_unscaled_dt(dt);
  tick(scaled_dt(game_time_, dt));
}

void script_manager::late_tick() {
  late_tick(last_dt_);
}

void script_manager::tick(float dt_seconds) {
  last_dt_ = dt_seconds;
  if (runtime_)
    runtime_->tick(dt_seconds);
#if GENIE_ENABLE_SCRIPT_DEBUGGER
  note_debugger_pause();
#endif
}

void script_manager::late_tick(float dt_seconds) {
  if (runtime_)
    runtime_->late_tick(dt_seconds);
}

void script_manager::debug_step(float dt_seconds) {
  if (runtime_)
    runtime_->set_unscaled_dt(dt_seconds);
  tick(dt_seconds);
  late_tick(dt_seconds);
}

void script_manager::clear() {
  if (runtime_)
    runtime_->clear();
}

void script_manager::reset_clock(float preroll_seconds) {
  clock_started_ = true;
  last_tick_ = std::chrono::steady_clock::now();
  preroll_ = preroll_seconds;
}

void register_script_manager() {
  auto proto = dynamic_ptr{"__GenieScriptManager"_rkey, {}};
  proto->addMethod(
      "status"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            dynamic result;
            auto list = std::make_shared<dynamic>();
            int32_t i = 0;
            if (auto* rt = static_cast<script_manager&>(self).runtime()) {
              for (const script_slot_status& s : rt->status()) {
                auto entry = std::make_shared<dynamic>();
                (*entry)["scene"_key] = s.scene;
                (*entry)["object_id"_key] = key_t{s.object_id};
                (*entry)["object"_key] = s.object_name;
                (*entry)["slot"_key] = s.slot;
                (*entry)["script"_key] = s.script;
                (*entry)["class_name"_key] = s.class_name;
                (*entry)["state"_key] = s.state;
                (*entry)["error"_key] = s.error;
                (*list)[key_t{std::to_string(i++)}] = dynamic_ptr{entry};
              }
            }
            result["count"_key] = i;
            result["slots"_key] = dynamic_ptr{list};
            return result;
          },
          attr<DisplayName>("status"),
          attr<Description>(
              "Per-slot script state: \"slots\" maps \"<i>\" to {scene, object_id, object, slot, "
              "script, class_name, state (ok/disabled/faulted/compile_error), error}; \"count\".")});
  proto->addMethod(
      "reload"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            if (auto* rt = static_cast<script_manager&>(self).runtime())
              rt->reload(p.get_as<std::string>("script"_key));
            return dynamic{};
          },
          attr<DisplayName>("reload"),
          attr<Description>(
              "Recompile a script (\"script\" path, or every script when empty) on the next tick; "
              "instances are replaced, keeping matching attributes.")});
  proto->addMethod(
      "send_message"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            auto* rt = static_cast<script_manager&>(self).runtime();
            const auto* params = p.findField<dynamic_ptr>("params"_key);
            if (rt)
              rt->queue_message(
                  object_id_param(p),
                  p.get_as<std::string>("name"_key),
                  params ? *params : dynamic_ptr{nullptr});
            return dynamic{};
          },
          attr<DisplayName>("send_message"),
          attr<Description>(
              "Queue genie.send(): calls \"name\"(**params) (or on_message) on every script of "
              "\"object\" (ref) / \"object_id\" at the next script dispatch point.")});
  proto->addMethod(
      "call_script"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            auto* rt = static_cast<script_manager&>(self).runtime();
            const auto* params = p.findField<dynamic_ptr>("params"_key);
            if (rt)
              rt->queue_call(
                  object_id_param(p),
                  p.get_as<int32_t>("slot"_key, 0),
                  p.get_as<std::string>("method"_key),
                  params ? *params : dynamic_ptr{nullptr});
            return dynamic{};
          },
          attr<DisplayName>("call_script"),
          attr<Description>(
              "Queue a call of \"method\"(**params) on one slot (\"slot\", default 0) of "
              "\"object\"/\"object_id\".")});
  proto->addMethod(
      "get_script_state"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            if (auto* rt = static_cast<script_manager&>(self).runtime())
              result["state"_key] = rt->script_state(
                  object_id_param(p), p.get_as<int32_t>("slot"_key, 0));
            return result;
          },
          attr<DisplayName>("get_script_state"),
          attr<Description>(
              "Public bool/int/float/str attributes of one slot's script instance, as of the last "
              "tick, as \"state\".")});
  proto->addMethod(
      "param_schema"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            std::string error;
            dynamic_ptr schema;
            if (auto* rt = static_cast<script_manager&>(self).runtime())
              schema = rt->param_schema(
                  p.get_as<std::string>("script"_key),
                  p.get_as<std::string>("class_name"_key),
                  &error);
            result["schema"_key] = schema;
            result["error"_key] = error;
            return result;
          },
          attr<DisplayName>("param_schema"),
          attr<Description>(
              "Declared parameters of a script class: \"schema\" (field per param with its default, "
              "plus \"__kind\") or \"error\".")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Script Manager"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Per-session driver of sandboxed Python game scripts (spec/23_scripting)."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
