// MIT License © 2026 Binary Dice Games
/// @file genie_client_c.cpp
/// @brief C ABI implementation for the genie client shared library.
///
/// A host application in any language with a C FFI drives genie through
/// this interface the same way any wish client drives its server: each
/// genie_handle runs a genie::server in-process and talks to it through a
/// genie::client over bison's in-memory transport. Every object a host
/// holds is a proxy (genie_object_handle) to a live server object.
#include "include/genie_client_c.h"

#include "src/client/genie_client.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/timeline_renderer.hpp"
#include "src/extensions/install_extensions.hpp"
#include "src/server/genie_server.hpp"

#include <server/renderer.hpp>

#include "src/rmi/transport/memory_transport.hpp"

#ifdef GENIE_SDL3_GPU_ENABLED
#include "src/render/sdl3_gpu_renderer.hpp"
#endif
#ifdef GENIE_SDL3_GL_ENABLED
#include "src/render/sdl3_gl_renderer.hpp"
#endif
#ifdef WISH_AUTOMATION_ENABLED
#include <automation/automation_backend.hpp>
#endif

// bison_c.cpp's and rmi_c.cpp's handle-wrapping helpers (sp_dyn/as_handle/dyn,
// proxy_ptr/as_proxy_handle, bison_handle_to_dynamic, ...) are file-local
// statics -- bison_handle and rmi_proxy_handle are otherwise fully opaque
// outside those translation units. #including the sources directly (mirrors
// wish's own src/wish_client_c.cpp) gives this file access to them so
// functions here can build/return real bison_handle / rmi_proxy_handle
// values instead of a second, genie-private handle representation. See the
// CMakeLists.txt comment above the genie_client_dll target: neither file may
// also be compiled as a separate source of this target.
#include "src/bison/bison_c.cpp"
#include "src/rmi/rmi_c.cpp"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace wish = bdg::wish;

// ── Session state ─────────────────────────────────────────────────────────────

// Members are declared in construction order and destroyed in reverse: the
// client must go before the server, and the server before the transport
// it borrows.
struct genie_handle_ {
  rmi::transport::memory_server_transport transport;
  std::unique_ptr<genie::server> server;
  std::unique_ptr<genie::client> client;
  std::string last_error;
  std::string resource_dir; // genie_resource_dir()'s returned storage
#ifdef WISH_AUTOMATION_ENABLED
  // Non-owning pointer to the windowed session's renderer, captured (via
  // renderer::as_automation_backend()) *before* ownership of the renderer
  // transfers into `server` -- see the "Automation" section further down
  // for why these calls go to the renderer directly rather than through the
  // client's automation RMI service. Null for a headless genie_create()
  // session, or when the renderer doesn't implement
  // automation::automation_backend.
  wish::automation::automation_backend* automation_backend = nullptr;
#endif
};

namespace {

// Starts a server on @p r and connects a client to it over the handle's own
// in-memory transport.
std::unique_ptr<genie_handle_> start_session(
    std::unique_ptr<wish::renderer> r) {
  auto state = std::make_unique<genie_handle_>();
#ifdef WISH_AUTOMATION_ENABLED
  state->automation_backend = r->as_automation_backend();
#endif
  state->server =
      std::make_unique<genie::server>(state->transport, std::move(r));
  genie::install_extensions();
  state->server->start();
  try {
    state->client = std::make_unique<genie::client>(state->transport.connect());
    state->client->connect();
  } catch (...) {
    state->client.reset();
    state->server->stop();
    throw;
  }
  return state;
}

// Wraps a proxy into the C ABI's owning handle representation.
genie_object_handle as_object_handle(rmi::proxy::dynamic px) {
  return as_proxy_handle(
      new proxy_ptr(std::make_unique<rmi::proxy::dynamic>(std::move(px))));
}

// result[field] as an object handle (an RMI reference result, see
// src/scene/ref_param.hpp), or nullptr if absent.
genie_object_handle
ref_handle(genie_handle g, const dynamic& result, bdg::bison::key_t field) {
  auto px = g->client->ref_proxy(result, field);
  return px ? as_object_handle(std::move(*px)) : nullptr;
}

} // namespace

// ── genie_key ─────────────────────────────────────────────────────────────────

extern "C" genie_hash genie_key(const char* name) {
  return bison_key(name);
}

// ── Session lifecycle ────────────────────────────────────────────────────────

extern "C" genie_handle genie_create(void) {
  try {
    return start_session(std::make_unique<wish::null_renderer>()).release();
  } catch (...) {
    return nullptr;
  }
}

extern "C" genie_handle
genie_create_windowed(const char* renderer, const char* title, int width, int height, int font_size) {
  if (!renderer || !title)
    return nullptr;
  try {
    std::unique_ptr<wish::renderer> r;
    std::string name{renderer};
    // genie's own UI elements, as the genie app registers them
    // (app/main.cpp's make_renderer()) -- without these a Viewport renders
    // as wish's "unknown element" placeholder.
    [[maybe_unused]] wish::render_fn_map render_fns{
        {"Viewport"_key.id, genie::render_viewport},
        {"CurveEditor"_key.id, genie::render_curve_editor},
        {"Timeline"_key.id, genie::render_timeline}, {"TileStampPicker"_key.id, genie::render_tile_stamp_picker}};
    if (name == "sdl3_gpu") {
#ifdef GENIE_SDL3_GPU_ENABLED
      r = std::make_unique<genie::sdl3_gpu_renderer>(
          title, width, height, font_size, render_fns);
#else
      return nullptr;
#endif
    } else if (name == "sdl3_gl") {
#ifdef GENIE_SDL3_GL_ENABLED
      r = std::make_unique<genie::sdl3_gl_renderer>(
          title, width, height, font_size, render_fns);
#else
      return nullptr;
#endif
    } else {
      return nullptr;
    }
    return start_session(std::move(r)).release();
  } catch (...) {
    return nullptr;
  }
}

extern "C" void genie_destroy(genie_handle g) {
  if (!g)
    return;
  try {
    g->client->disconnect();
  } catch (...) {
    // Never propagate an exception across the C ABI boundary.
  }
  g->client.reset();
  try {
    g->server->stop();
  } catch (...) {
  }
  delete g;
}

extern "C" const char* genie_last_error(genie_handle g) {
  if (!g)
    return "";
  return g->last_error.c_str();
}

extern "C" const char* genie_resource_dir(genie_handle g) {
  if (!g)
    return "";
  try {
    // The handle's one session; its context holds the sandbox path.
    auto contexts = g->server->session_contexts().rlock();
    for (const auto& [id, sync_ctx] : *contexts) {
      (void)id;
      g->resource_dir = wish::context_rlock{*sync_ctx}->resource_dir.string();
      return g->resource_dir.c_str();
    }
  } catch (const std::exception& e) {
    g->last_error = e.what();
  }
  return "";
}

// Maps rmi_error (rmi_c.h's error vocabulary) onto genie_error, so
// genie_object_*()'s public error codes never leak rmi_c.h's own semantics.
static genie_error map_rmi_error(rmi_error e) {
  switch (e) {
    case RMI_OK:
      return GENIE_OK;
    case RMI_ERR_NULL:
      return GENIE_ERR_NULL;
    default:
      return GENIE_ERR_EXCEPTION;
  }
}

// ── Generic object model ─────────────────────────────────────────────────────

extern "C" genie_object_handle
genie_instantiate(genie_handle g, genie_hash ns, genie_hash klass, bison_handle params) {
  if (!g)
    return nullptr;
  try {
    dynamic dyn_params = bison_handle_to_dynamic(params);
    return as_object_handle(g->client
                                ->instantiate(
                                    bdg::bison::key_t{ns},
                                    bdg::bison::key_t{klass},
                                    std::move(dyn_params))
                                .get());
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return nullptr;
  }
}

namespace {

// The session's scene_manager (genie::server::on_create_object() resolves
// its class key to the session's one instance).
rmi::proxy::dynamic scene_manager_proxy(genie_handle g) {
  return g->client->find_manager("scene_manager").get();
}

} // namespace

extern "C" genie_object_handle genie_find_manager(genie_handle g, const char* name) {
  if (!g || !name)
    return nullptr;
  try {
    if (genie::client::manager_class_key(name) == bdg::bison::key_t{0U}) {
      g->last_error = std::string{"unknown manager: "} + name;
      return nullptr;
    }
    return as_object_handle(g->client->find_manager(name).get());
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return nullptr;
  }
}

extern "C" genie_error
genie_object_get(genie_object_handle obj, bison_handle projection, bison_handle* out_result, int64_t timeout_ms) {
  return map_rmi_error(rmi_proxy_get(obj, projection, out_result, timeout_ms));
}

extern "C" genie_error genie_object_set(genie_object_handle obj, bison_handle fields, int64_t timeout_ms) {
  return map_rmi_error(rmi_proxy_set(obj, fields, timeout_ms));
}

extern "C" genie_error genie_object_call(
    genie_object_handle obj, genie_hash method, bison_handle params, bison_handle* out_result, int64_t timeout_ms) {
  return map_rmi_error(rmi_proxy_call(obj, method, params, out_result, timeout_ms));
}

extern "C" void genie_object_release(genie_object_handle obj) {
  rmi_proxy_release(obj);
}

extern "C" genie_hash genie_object_id(genie_object_handle obj) {
  if (!obj)
    return 0;
  auto* px = proxy_deref(obj);
  return (px && px->valid()) ? px->object_id().id : 0;
}

extern "C" genie_object_handle
genie_object_ref(genie_handle g, bison_handle result, genie_hash field) {
  if (!g || !result)
    return nullptr;
  try {
    return ref_handle(g, *dyn(result), bdg::bison::key_t{field});
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return nullptr;
  }
}

// ── Scene lifecycle ───────────────────────────────────────────────────────────

extern "C" genie_error genie_load_scene(
    genie_handle g,
    const char* path,
    const char* name,
    genie_object_handle* out_scene) {
  if (!g || !path || !name)
    return GENIE_ERR_NULL;
  try {
    dynamic params;
    params["path"_key] = std::string{path};
    params["name"_key] = bdg::bison::key_t{name};
    dynamic result = scene_manager_proxy(g).call("load"_key, std::move(params)).get();
    if (out_scene)
      *out_scene = ref_handle(g, result, "scene"_key);
    else if (auto px = g->client->ref_proxy(result, "scene"_key))
      px->destroy(); // drop the unused reference's session-table entry
    return GENIE_OK;
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return GENIE_ERR_EXCEPTION;
  }
}

extern "C" genie_error genie_unload_scene(genie_handle g, const char* name) {
  if (!g || !name)
    return GENIE_ERR_NULL;
  try {
    dynamic params;
    params["name"_key] = bdg::bison::key_t{name};
    scene_manager_proxy(g).call("unload"_key, std::move(params)).get();
    return GENIE_OK;
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return GENIE_ERR_EXCEPTION;
  }
}

extern "C" genie_error genie_save_scene(genie_handle g, const char* name, const char* path) {
  if (!g || !name || !path)
    return GENIE_ERR_NULL;
  try {
    auto proxy = scene_manager_proxy(g);

    // Check existence first so an unknown/unloaded name is reported as
    // GENIE_ERR_NOT_FOUND, not lumped into GENIE_ERR_EXCEPTION alongside a
    // genuinely unexpected failure -- a caller can react to the two very
    // differently (retry a transient write failure; don't retry a typo'd
    // name).
    dynamic find_params;
    find_params["name"_key] = bdg::bison::key_t{name};
    auto found = g->client->ref_proxy(
        proxy.call("find"_key, std::move(find_params)).get(), "scene"_key);
    if (!found)
      return GENIE_ERR_NOT_FOUND;
    found->destroy();

    dynamic save_params;
    save_params["name"_key] = bdg::bison::key_t{name};
    save_params["path"_key] = std::string{path};
    proxy.call("save"_key, std::move(save_params)).get();
    return GENIE_OK;
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return GENIE_ERR_EXCEPTION;
  }
}

extern "C" genie_error genie_find_scene(
    genie_handle g,
    const char* name,
    genie_object_handle* out_scene) {
  if (!g || !name || !out_scene)
    return GENIE_ERR_NULL;
  try {
    dynamic params;
    params["name"_key] = bdg::bison::key_t{name};
    *out_scene = ref_handle(
        g,
        scene_manager_proxy(g).call("find"_key, std::move(params)).get(),
        "scene"_key);
    return GENIE_OK;
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return GENIE_ERR_EXCEPTION;
  }
}

extern "C" genie_error genie_find_object(
    genie_handle g,
    genie_object_handle scene,
    genie_hash id,
    genie_object_handle* out_object) {
  if (!g || !scene || !out_object)
    return GENIE_ERR_NULL;
  try {
    auto* px = proxy_deref(scene);
    if (!px || !px->valid())
      return GENIE_ERR_NULL;
    dynamic params;
    params["id"_key] = bdg::bison::key_t{id};
    *out_object = ref_handle(
        g, px->call("find_object"_key, std::move(params)).get(), "object"_key);
    return GENIE_OK;
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return GENIE_ERR_EXCEPTION;
  }
}

// ── Automation
// ────────────────────────────────────────────────────────────────
//
// Mirrors wish_client_c.cpp's wish_automation_* section in shape, but these
// call g->automation_backend (the in-process renderer) directly instead of
// going through the client's automation RMI service. The direct path is
// required, not just an optimization: bison's server holds the session's
// write lock for an RMI call's *entire* dispatch, while automation_service's
// get_tree/screenshot handlers block on a future that only resolves once the
// render thread's per-frame code -- which needs that same session lock --
// runs. Routed through RMI, the first query that needs a real frame would
// deadlock. With no dispatch (and no lock) held by the calling thread, the
// render thread proceeds and drains the request via
// service_automation_queries(); request_render() makes sure an idle loop
// runs a frame to do so.
//
// get_logs() is the one exception, routed through the client's automation
// service: its handler reads the log buffer directly with no render-thread
// wait, so it can't deadlock.

extern "C" genie_error genie_automation_get_tree(genie_handle g, const char* root, char** out_json) {
  if (!g || !out_json)
    return GENIE_ERR_NULL;
#ifdef WISH_AUTOMATION_ENABLED
  if (!g->automation_backend)
    return GENIE_ERR_NOT_FOUND;
  try {
    static std::atomic<uint32_t> next_request_id{1};
    auto fut = g->automation_backend->query_tree(
        next_request_id.fetch_add(1, std::memory_order_relaxed), root ? std::string{root} : std::string{});
    // Bypassing RMI dispatch (see this section's header comment) also
    // bypasses on_after_dispatch()'s usual dirty-marking -- without this,
    // an otherwise-idle render loop would never wake up to service the
    // request the line above just queued.
    g->server->request_render();
    std::string json_str = fut.get();
    char* buf = new char[json_str.size() + 1];
    std::memcpy(buf, json_str.c_str(), json_str.size() + 1);
    *out_json = buf;
    return GENIE_OK;
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return GENIE_ERR_EXCEPTION;
  }
#else
  return GENIE_ERR_NOT_FOUND;
#endif
}

extern "C" genie_error genie_automation_get_logs(genie_handle g, char** out_json) {
  if (!g || !out_json)
    return GENIE_ERR_NULL;
  if (!g->client->automation_supported())
    return GENIE_ERR_NOT_FOUND;
  try {
    std::string json_str = g->client->get_automation_logs().get();
    char* buf = new char[json_str.size() + 1];
    std::memcpy(buf, json_str.c_str(), json_str.size() + 1);
    *out_json = buf;
    return GENIE_OK;
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return GENIE_ERR_EXCEPTION;
  }
}

extern "C" genie_error genie_automation_screenshot(genie_handle g, char** out_png_data, size_t* out_len) {
  if (!g || !out_png_data || !out_len)
    return GENIE_ERR_NULL;
#ifdef WISH_AUTOMATION_ENABLED
  if (!g->automation_backend)
    return GENIE_ERR_NOT_FOUND;
  try {
    auto fut = g->automation_backend->capture_screenshot();
    g->server->request_render(); // see genie_automation_get_tree()'s identical
                                 // comment
    std::vector<uint8_t> png = fut.get();
    char* buf = new char[png.size()];
    if (!png.empty())
      std::memcpy(buf, png.data(), png.size());
    *out_png_data = buf;
    *out_len = png.size();
    return GENIE_OK;
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return GENIE_ERR_EXCEPTION;
  }
#else
  return GENIE_ERR_NOT_FOUND;
#endif
}

extern "C" genie_error genie_automation_mouse_move(genie_handle g, float x, float y) {
  if (!g)
    return GENIE_ERR_NULL;
#ifdef WISH_AUTOMATION_ENABLED
  if (!g->automation_backend)
    return GENIE_ERR_NOT_FOUND;
  try {
    g->automation_backend->inject_mouse_move(x, y);
    return GENIE_OK;
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return GENIE_ERR_EXCEPTION;
  }
#else
  return GENIE_ERR_NOT_FOUND;
#endif
}

extern "C" genie_error genie_automation_mouse_button(genie_handle g, int button, int down) {
  if (!g)
    return GENIE_ERR_NULL;
#ifdef WISH_AUTOMATION_ENABLED
  if (!g->automation_backend)
    return GENIE_ERR_NOT_FOUND;
  try {
    g->automation_backend->inject_mouse_button(button, down != 0);
    return GENIE_OK;
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return GENIE_ERR_EXCEPTION;
  }
#else
  return GENIE_ERR_NOT_FOUND;
#endif
}

extern "C" genie_error genie_automation_key_event(genie_handle g, int keycode, int down) {
  if (!g)
    return GENIE_ERR_NULL;
#ifdef WISH_AUTOMATION_ENABLED
  if (!g->automation_backend)
    return GENIE_ERR_NOT_FOUND;
  try {
    g->automation_backend->inject_key(keycode, down != 0);
    return GENIE_OK;
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return GENIE_ERR_EXCEPTION;
  }
#else
  return GENIE_ERR_NOT_FOUND;
#endif
}

extern "C" genie_error genie_automation_text_input(genie_handle g, const char* utf8_text) {
  if (!g || !utf8_text)
    return GENIE_ERR_NULL;
#ifdef WISH_AUTOMATION_ENABLED
  if (!g->automation_backend)
    return GENIE_ERR_NOT_FOUND;
  try {
    g->automation_backend->inject_text(std::string{utf8_text});
    // Unlike inject_mouse_move/button/key (real SDL events, picked up by
    // poll_events()'s own activity check every render_loop iteration),
    // inject_text() queues into pending_text_inputs_, drained only at the
    // top of the *next* begin_frame() -- which never runs at all while the
    // loop is otherwise idle. See genie_automation_get_tree()'s comment.
    g->server->request_render();
    return GENIE_OK;
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return GENIE_ERR_EXCEPTION;
  }
#else
  return GENIE_ERR_NOT_FOUND;
#endif
}
