// MIT License © 2026 Binary Dice Games
/// @file genie_client_c.cpp
/// @brief C ABI implementation for the genie client shared library.
///
/// Wraps genie::standalone in a plain-C interface so a host application in
/// any language with a C FFI can embed genie without linking against its
/// C++ classes directly.
#include "include/genie_client_c.h"

#include "src/standalone/genie_standalone.hpp"

#include <server/renderer.hpp>

#ifdef GENIE_SDL3_GPU_ENABLED
#include "src/render/sdl3_gpu_renderer.hpp"
#endif
#ifdef GENIE_SDL3_GL_ENABLED
#include "src/render/sdl3_gl_renderer.hpp"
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

struct genie_handle_ {
  std::unique_ptr<genie::standalone> sa;
  std::string last_error;
};

// ── genie_key ─────────────────────────────────────────────────────────────────

extern "C" genie_hash genie_key(const char* name) {
  return bison_key(name);
}

// ── Session lifecycle ────────────────────────────────────────────────────────

extern "C" genie_handle genie_create(void) {
  try {
    auto state = std::make_unique<genie_handle_>();
    state->sa = std::make_unique<genie::standalone>(std::make_unique<wish::null_renderer>());
    state->sa->start();
    return state.release();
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
    if (name == "sdl3_gpu") {
#ifdef GENIE_SDL3_GPU_ENABLED
      r = std::make_unique<genie::sdl3_gpu_renderer>(title, width, height, font_size);
#else
      return nullptr;
#endif
    } else if (name == "sdl3_gl") {
#ifdef GENIE_SDL3_GL_ENABLED
      r = std::make_unique<genie::sdl3_gl_renderer>(title, width, height, font_size);
#else
      return nullptr;
#endif
    } else {
      return nullptr;
    }

    auto state = std::make_unique<genie_handle_>();
    state->sa = std::make_unique<genie::standalone>(std::move(r));
    state->sa->start();
    return state.release();
  } catch (...) {
    return nullptr;
  }
}

extern "C" void genie_destroy(genie_handle g) {
  if (!g)
    return;
  try {
    g->sa->stop();
  } catch (...) {
    // stop() is not expected to throw; swallow defensively so a destroy call
    // never propagates an exception across the C ABI boundary.
  }
  delete g;
}

extern "C" const char* genie_last_error(genie_handle g) {
  if (!g)
    return "";
  return g->last_error.c_str();
}

// Maps rmi_error (rmi_c.h's error vocabulary -- transport/timeout/remote-
// exception distinctions that don't apply to an in-process, no-transport
// session) onto genie_error, so genie_object_*()'s public error codes never
// leak rmi_c.h's own semantics.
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
    rmi::proxy::dynamic px =
        g->sa->instantiate(bdg::bison::key_t{ns}, bdg::bison::key_t{klass}, std::move(dyn_params)).get();
    auto* pp = new proxy_ptr(std::make_unique<rmi::proxy::dynamic>(std::move(px)));
    return as_proxy_handle(pp);
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return nullptr;
  }
}

namespace {

// Maps genie_find_manager()'s plain friendly names to the mangled class keys
// genie_context.hpp's session-scoped singleton services are registered
// under (see genie_standalone.cpp's on_create_object() special-casing).
bdg::bison::key_t manager_class_key(const std::string& name) {
  static const std::unordered_map<std::string, bdg::bison::key_t> table = {
      {"scene_manager", "__GenieSceneManager"_key},
      {"asset_manager", "__GenieAssetManager"_key},
      {"event_manager", "__GenieEventManager"_key},
      {"editor_manager", "__GenieEditorManager"_key},
      {"audio_manager", "__GenieAudioManager"_key},
      {"physics_manager", "__GeniePhysicsManager"_key},
      {"nav_manager", "__GenieNavManager"_key},
      {"input_manager", "__GenieInputManager"_key},
      {"animation_manager", "__GenieAnimationManager"_key},
      {"particle_manager", "__GenieParticleManager"_key},
#ifdef GENIE_VIDEO_ENABLED
      {"video_manager", "__GenieVideoManager"_key},
#endif
      {"coroutine_manager", "__GenieCoroutineManager"_key},
  };
  auto it = table.find(name);
  return it != table.end() ? it->second : bdg::bison::key_t{0U};
}

// Shared tail of every scene-lifecycle function below: instantiate() the
// __GenieSceneManager class key, which genie_standalone.cpp's
// on_create_object() special-cases to return the session's one existing
// scene_manager instance rather than constructing a new one.
rmi::proxy::dynamic scene_manager_proxy(genie_handle g) {
  return g->sa->instantiate("genie"_key, "__GenieSceneManager"_key).get();
}

} // namespace

extern "C" genie_object_handle genie_find_manager(genie_handle g, const char* name) {
  if (!g || !name)
    return nullptr;
  try {
    bdg::bison::key_t klass = manager_class_key(name);
    if (klass == bdg::bison::key_t{0U}) {
      g->last_error = std::string{"unknown manager: "} + name;
      return nullptr;
    }
    rmi::proxy::dynamic px = g->sa->instantiate("genie"_key, klass).get();
    auto* pp = new proxy_ptr(std::make_unique<rmi::proxy::dynamic>(std::move(px)));
    return as_proxy_handle(pp);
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

// ── Scene lifecycle ───────────────────────────────────────────────────────────

extern "C" genie_error genie_load_scene(genie_handle g, const char* path, const char* name, bison_handle* out_scene) {
  if (!g || !path || !name)
    return GENIE_ERR_NULL;
  try {
    dynamic params;
    params["path"_key] = std::string{path};
    params["name"_key] = bdg::bison::key_t{name};
    dynamic result = scene_manager_proxy(g).call("load"_key, std::move(params)).get();
    if (out_scene) {
      // findField(), not as(): a missing "scene" field must come back as a
      // genuinely null handle, and as<dynamic_ptr>()'s auto-vivify-on-miss
      // behavior instead default-constructs a *fresh, non-null* dynamic_ptr
      // (dynamic_ptr's own default constructor allocates -- it is not
      // equivalent to a null shared_ptr).
      auto* sc = result.findField<dynamic_ptr>("scene"_key);
      *out_scene = (sc && *sc) ? as_handle(new sp_dyn(*sc)) : nullptr;
    }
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
    dynamic find_result = proxy.call("find"_key, std::move(find_params)).get();
    auto* found = find_result.findField<dynamic_ptr>("scene"_key);
    if (!found || !*found)
      return GENIE_ERR_NOT_FOUND;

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

extern "C" genie_error genie_find_scene(genie_handle g, const char* name, bison_handle* out_scene) {
  if (!g || !name)
    return GENIE_ERR_NULL;
  try {
    dynamic params;
    params["name"_key] = bdg::bison::key_t{name};
    dynamic result = scene_manager_proxy(g).call("find"_key, std::move(params)).get();
    if (out_scene) {
      // See genie_load_scene()'s identical comment: findField(), not as().
      auto* sc = result.findField<dynamic_ptr>("scene"_key);
      *out_scene = (sc && *sc) ? as_handle(new sp_dyn(*sc)) : nullptr;
    }
    return GENIE_OK;
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return GENIE_ERR_EXCEPTION;
  }
}

extern "C" genie_error genie_find_object(bison_handle scene, genie_hash id, bison_handle* out_object) {
  if (!scene || !out_object)
    return GENIE_ERR_NULL;
  try {
    dynamic params;
    params["id"_key] = bdg::bison::key_t{id};
    dynamic result = dyn(scene)->call("find_object"_key, params);
    // See genie_load_scene()'s comment on why findField(), not as(), is
    // required here to distinguish "found" from "not found".
    auto* obj = result.findField<dynamic_ptr>("object"_key);
    *out_object = (obj && *obj) ? as_handle(new sp_dyn(*obj)) : nullptr;
    return GENIE_OK;
  } catch (const std::exception&) {
    return GENIE_ERR_EXCEPTION;
  }
}

// ── Automation ────────────────────────────────────────────────────────────────
//
// Thin wrappers over genie::standalone's automation methods (inherited
// unmodified from wish::standalone -- see extern/wish/src/standalone/standalone.hpp),
// mirroring wish_client_c.cpp's wish_automation_* section 1:1 in shape. No
// RMI proxy/network hop involved: genie::standalone's own automation_proxy_
// already dispatches through bison's in-process RMI machinery purely for
// thread-safe hand-off to the render thread (see genie_client_c.h's own top
// comment on why genie_object_handle reuses the same mechanism).

extern "C" genie_error genie_automation_get_tree(genie_handle g, const char* root, char** out_json) {
  if (!g || !out_json)
    return GENIE_ERR_NULL;
  if (!g->sa->automation_supported())
    return GENIE_ERR_NOT_FOUND;
  try {
    std::string json_str = g->sa->get_automation_tree(root ? std::string{root} : std::string{}).get();
    char* buf = new char[json_str.size() + 1];
    std::memcpy(buf, json_str.c_str(), json_str.size() + 1);
    *out_json = buf;
    return GENIE_OK;
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return GENIE_ERR_EXCEPTION;
  }
}

extern "C" genie_error genie_automation_get_logs(genie_handle g, char** out_json) {
  if (!g || !out_json)
    return GENIE_ERR_NULL;
  if (!g->sa->automation_supported())
    return GENIE_ERR_NOT_FOUND;
  try {
    std::string json_str = g->sa->get_automation_logs().get();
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
  if (!g->sa->automation_supported())
    return GENIE_ERR_NOT_FOUND;
  try {
    std::vector<uint8_t> png = g->sa->take_screenshot().get();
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
}

extern "C" genie_error genie_automation_mouse_move(genie_handle g, float x, float y) {
  if (!g)
    return GENIE_ERR_NULL;
  if (!g->sa->automation_supported())
    return GENIE_ERR_NOT_FOUND;
  try {
    g->sa->inject_mouse_move(x, y).get();
    return GENIE_OK;
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return GENIE_ERR_EXCEPTION;
  }
}

extern "C" genie_error genie_automation_mouse_button(genie_handle g, int button, int down) {
  if (!g)
    return GENIE_ERR_NULL;
  if (!g->sa->automation_supported())
    return GENIE_ERR_NOT_FOUND;
  try {
    g->sa->inject_mouse_button(button, down != 0).get();
    return GENIE_OK;
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return GENIE_ERR_EXCEPTION;
  }
}

extern "C" genie_error genie_automation_key_event(genie_handle g, int keycode, int down) {
  if (!g)
    return GENIE_ERR_NULL;
  if (!g->sa->automation_supported())
    return GENIE_ERR_NOT_FOUND;
  try {
    g->sa->inject_key(keycode, down != 0).get();
    return GENIE_OK;
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return GENIE_ERR_EXCEPTION;
  }
}

extern "C" genie_error genie_automation_text_input(genie_handle g, const char* utf8_text) {
  if (!g || !utf8_text)
    return GENIE_ERR_NULL;
  if (!g->sa->automation_supported())
    return GENIE_ERR_NOT_FOUND;
  try {
    g->sa->inject_text(std::string{utf8_text}).get();
    return GENIE_OK;
  } catch (const std::exception& e) {
    g->last_error = e.what();
    return GENIE_ERR_EXCEPTION;
  }
}
