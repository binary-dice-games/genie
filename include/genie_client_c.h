// MIT License © 2026 Binary Dice Games
/**
 * @file genie_client_c.h
 * @brief C ABI for embedding genie -- a host application's entry point into
 *        a fully in-process, headless genie session.
 *
 * This header only adds genie-specific session/scene operations. Every
 * object genie hands back is either a plain `bison_handle` (see
 * `bison_c.h`) -- use `bison_get_*`/`bison_set_*`/`bison_call()` -- or a
 * `genie_object_handle` (below) -- use `genie_object_get()`/
 * `genie_object_set()`/`genie_object_call()`/`genie_object_release()`. Per
 * the root DESIGN.md's "Every public capability is a bison field or
 * method" decision, that generic surface -- plus the handful of plain
 * functions below that bootstrap a host application's first handle -- is
 * the *entire* way to drive genie: this library never hands back a C++
 * pointer, and a host application never links against genie's C++ classes.
 *
 * ## Which handle kind, and why
 *
 * - `genie_instantiate()` and `genie_find_manager()` return a
 *   `genie_object_handle`: both reach a session-tracked object (an
 *   arbitrary freshly-instantiated one, or one of genie's per-session
 *   singleton managers) via `genie::standalone`'s own instantiate() queue,
 *   so every field/method operation on the result is serialized through
 *   genie's single worker thread -- safe to call from any thread. (Under
 *   the hood this reuses bison's in-process RMI proxy machinery purely for
 *   that queuing/thread-safety, not for anything remote or serialized --
 *   see the root DESIGN.md's "standalone-only" architectural decision --
 *   `genie_object_handle` exists so that implementation detail never has
 *   to leak into a host application's own vocabulary.)
 * - `genie_load_scene()`/`genie_find_scene()` (and `genie_find_object()`,
 *   which takes a scene handle rather than a session handle) return a plain
 *   `bison_handle`: a scene and everything reachable inside it (layers,
 *   objects, components) is a raw `bison::dynamic` tree, not a
 *   session-tracked object with its own id -- reached by calling a bison
 *   method directly on the handle you already have, exactly as genie's own
 *   C++ code does (see `src/server/DESIGN.md`). This is simpler, but not
 *   queued through the worker thread -- do not mutate a scene handle
 *   concurrently with genie's own render loop touching the same session.
 *
 * All functions are thread-safe (each independently -- see above for what
 * "thread-safe" means for the handle kind involved) unless noted otherwise.
 * `genie_handle` is heap-allocated by the library and freed with
 * `genie_destroy()`.
 *
 * ## Typical usage
 * ```c
 * genie_handle g = genie_create();
 *
 * bison_handle scene = NULL;
 * genie_load_scene(g, "level1.bin", "Level1", &scene);
 *
 * bison_handle obj = NULL;
 * genie_find_object(scene, genie_key("player"), &obj);
 * bison_set_key(obj, bison_key("id"), genie_key("player")); // example field write
 * bison_release(obj);
 * bison_release(scene);
 *
 * genie_object_handle physics = genie_find_manager(g, "physics_manager");
 * genie_object_release(physics);
 *
 * genie_destroy(g);
 * ```
 */
#pragma once

#include "bison_c.h"
#include "rmi_c.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ── Export macro ─────────────────────────────────────────────────────────── */
#if defined(_WIN32)
#ifdef GENIE_CLIENT_BUILDING_DLL
#define GENIE_API __declspec(dllexport)
#else
#define GENIE_API __declspec(dllimport)
#endif
#else
#define GENIE_API __attribute__((visibility("default")))
#endif

/* ── Opaque handles ───────────────────────────────────────────────────────── */

/** @brief Opaque genie session handle. Freed by genie_destroy(). */
typedef struct genie_handle_* genie_handle;

/**
 * @brief Opaque handle to a session-tracked genie object -- a manager
 *        reached via genie_find_manager(), or an object reached via
 *        genie_instantiate().
 *
 * Interact with it via genie_object_get()/genie_object_set()/
 * genie_object_call()/genie_object_release() below, never by reaching into
 * the handle itself. (The underlying representation happens to be an
 * `rmi_proxy_handle`, reused purely for its thread-safe, session-queued
 * dispatch -- see this header's own top comment -- but treat that as an
 * implementation detail; nothing about this handle is remote or
 * serialized, and rmi_c.h's own `rmi_proxy_*()` functions work on it too if
 * you already have that header in scope, but prefer the genie_object_*()
 * names below in genie-facing code.)
 */
typedef rmi_proxy_handle genie_object_handle;

/* ── Key hashing ──────────────────────────────────────────────────────────── */

/** @brief Pre-hashed name type; identical to bison_hash. */
typedef bison_hash genie_hash;

/**
 * @brief Compute the FNV-1a hash of a name at runtime.
 *
 * Identical to `bison_key()`; provided so genie-only callers don't need to
 * reference `bison_c.h` directly. Produces the same value as the C++
 * `"name"_key` user-defined literal.
 *
 * @param name  Null-terminated ASCII/UTF-8 name.
 * @return      Hash value with MSB set (never zero for non-empty input).
 */
GENIE_API genie_hash genie_key(const char* name);

/* ── Error codes ──────────────────────────────────────────────────────────── */

/** @brief Return type for fallible API calls below. */
typedef int genie_error;

#define GENIE_OK 0 /**< Success.                                    */
#define GENIE_ERR_NULL -1 /**< A required pointer argument was NULL.      */
#define GENIE_ERR_NOT_FOUND -2 /**< Unknown manager name, or nothing to find.   */
#define GENIE_ERR_EXCEPTION -3 /**< An internal C++ exception was thrown.       */

/* ── Session lifecycle ────────────────────────────────────────────────────── */

/**
 * @brief Create and start a headless, in-process genie session.
 *
 * Builds a `genie::standalone` (see `src/standalone/DESIGN.md`-adjacent
 * `src/server/DESIGN.md`) with a `wish::null_renderer` -- there is no
 * window, no render backend, and no `--renderer` choice: a host application
 * embeds genie for its scene graph / asset / physics / ... state, not its
 * own rendering. Every genie class is registered and the session's
 * managers (`scene_manager`, `asset_manager`, ...) are already constructed
 * by the time this returns.
 *
 * @return Non-null handle on success; NULL on allocation/startup failure.
 */
GENIE_API genie_handle genie_create(void);

/**
 * @brief Create and start an in-process genie session with a real, visible
 *        rendering window -- the windowed counterpart to `genie_create()`.
 *
 * Builds a `genie::standalone` with a live `sdl3_gpu_renderer` or
 * `sdl3_gl_renderer` (see `src/render/DESIGN.md` §12) instead of
 * `genie_create()`'s `wish::null_renderer`, and starts its render thread
 * (`genie::standalone::start()`) the same way `genie_create()` does. No demo
 * scene is built -- use the ordinary object-model functions above
 * (`genie_load_scene()`/`genie_instantiate()`/`genie_find_manager()`/...) on
 * the returned handle to populate the window, then the `genie_automation_*`
 * functions below to inspect/drive it -- both operate on the same handle, in
 * the same process, since there is no transport between them (see
 * `genie::standalone`'s own doc comment).
 *
 * Requires this library to have been built with `WISH_ENABLE_AUTOMATION=ON`
 * and the requested @p renderer compiled in (`GENIE_ENABLE_SDL3_GPU`/
 * `GENIE_ENABLE_SDL3_GL`, both ON by default) for the `genie_automation_*`
 * functions below to do anything useful -- the window itself opens either
 * way, but every `genie_automation_*` call returns `GENIE_ERR_NOT_FOUND`
 * without automation support compiled in.
 *
 * @param renderer   Renderer backend name: `"sdl3_gpu"` or `"sdl3_gl"`.
 * @param title      Window title string.
 * @param width      Initial window width in pixels.
 * @param height     Initial window height in pixels.
 * @param font_size  Base UI font size in pixels.
 * @return Non-null handle on success; NULL on an unrecognized @p renderer
 *         name, a renderer not compiled into this library, or an
 *         allocation/startup failure (see `genie_last_error()`).
 */
GENIE_API genie_handle genie_create_windowed(
    const char* renderer, const char* title, int width, int height, int font_size);

/**
 * @brief Stop the session and free every resource associated with @p g.
 *
 * Any `genie_object_handle`/`bison_handle` obtained from @p g must be
 * released first -- this does not release them for you.
 *
 * @param g  Handle to destroy; NULL is a no-op.
 */
GENIE_API void genie_destroy(genie_handle g);

/**
 * @brief Retrieve the last error message recorded for this session.
 *
 * @param g  Session handle.
 * @return Null-terminated string (never NULL); empty string if no error.
 */
GENIE_API const char* genie_last_error(genie_handle g);

/* ── Generic object model ─────────────────────────────────────────────────── */

/**
 * @brief Instantiate a registered genie (or wish) class by key.
 *
 * Mirrors `wish_instantiate()`/`rmi_client_instantiate()` for a genie
 * session. If @p klass names one of genie's session-scoped singleton
 * managers (e.g. `genie_key("__GenieSceneManager")`), the *existing*
 * per-session instance is returned rather than a new one -- prefer
 * `genie_find_manager()` for that case, which takes a plain friendly name
 * instead of the mangled registered class key.
 *
 * @param g       Session handle.
 * @param ns      Namespace key to instantiate in (use `genie_key("genie")`
 *                for genie's own classes, `genie_key("wish")` for `Viewport`
 *                -- see `src/server/DESIGN.md`'s "Class registration").
 * @param klass   Class key to instantiate (use `genie_key()`).
 * @param params  Constructor parameters (`bison_handle` or `NULL`).
 * @return New object handle, or `NULL` on failure (see `genie_last_error()`).
 *         Caller owns the handle and must release it with
 *         `genie_object_release()`.
 */
GENIE_API genie_object_handle
genie_instantiate(genie_handle g, genie_hash ns, genie_hash klass, bison_handle params);

/**
 * @brief Reach one of genie's per-session singleton manager services by
 *        its plain, friendly name.
 *
 * Recognized names: `"scene_manager"`, `"asset_manager"`, `"event_manager"`,
 * `"editor_manager"`, `"audio_manager"`, `"physics_manager"`,
 * `"nav_manager"`, `"input_manager"`, `"animation_manager"`,
 * `"particle_manager"`, `"video_manager"` (only present when genie was
 * built with FFmpeg available -- see `docs/building.md`), and
 * `"coroutine_manager"` -- one per `genie::context` field (see
 * `src/server/genie_context.hpp`).
 *
 * Equivalent to (but safer/clearer than) calling `genie_instantiate()` with
 * the manager's registered class key directly: every genie session already
 * constructs exactly one instance of each at startup, and instantiating by
 * class key returns that same instance rather than creating a new one.
 *
 * @param g     Session handle.
 * @param name  One of the manager names above.
 * @return New object handle sharing the session's singleton instance, or
 *         `NULL` if @p name is not recognized (see `genie_last_error()`).
 *         Caller owns the handle and must release it with
 *         `genie_object_release()`.
 */
GENIE_API genie_object_handle genie_find_manager(genie_handle g, const char* name);

/**
 * @brief Retrieve fields from a genie_object_handle.
 *
 * Thin wrapper over `rmi_proxy_get()` -- see this header's top comment on
 * why `genie_object_handle` exists instead of using `rmi_proxy_handle`
 * directly.
 *
 * @param obj         Valid object handle.
 * @param projection  Optional projection object as a `bison_handle`, or
 *                    `NULL` for a full snapshot.
 * @param out_result  Output handle for the retrieved object; caller must
 *                    release it with `bison_release()`.
 * @param timeout_ms  Timeout in milliseconds, or -1 for the default timeout.
 * @return `GENIE_OK` on success, or an error code.
 */
GENIE_API genie_error
genie_object_get(genie_object_handle obj, bison_handle projection, bison_handle* out_result, int64_t timeout_ms);

/**
 * @brief Apply a partial field update to a genie_object_handle.
 *
 * Thin wrapper over `rmi_proxy_set()`.
 *
 * @param obj        Valid object handle.
 * @param fields     Field patch object as a `bison_handle`, or `NULL`.
 * @param timeout_ms Timeout in milliseconds, or -1 for the default timeout.
 * @return `GENIE_OK` on success, or an error code.
 */
GENIE_API genie_error genie_object_set(genie_object_handle obj, bison_handle fields, int64_t timeout_ms);

/**
 * @brief Call a method on a genie_object_handle.
 *
 * Thin wrapper over `rmi_proxy_call()`.
 *
 * @param obj        Valid object handle.
 * @param method     Method name hash (use `genie_key()`).
 * @param params     Method arguments as a `bison_handle` object, or `NULL`.
 * @param out_result Output result object; caller must release with
 *                   `bison_release()`, or `NULL` to ignore the result.
 * @param timeout_ms Timeout in milliseconds, or -1 for no timeout.
 * @return `GENIE_OK` on success, or an error code.
 */
GENIE_API genie_error genie_object_call(
    genie_object_handle obj, genie_hash method, bison_handle params, bison_handle* out_result, int64_t timeout_ms);

/**
 * @brief Release a genie_object_handle.
 *
 * Thin wrapper over `rmi_proxy_release()`.
 *
 * @param obj  Handle to release; `NULL` is a no-op.
 */
GENIE_API void genie_object_release(genie_object_handle obj);

/* ── Scene lifecycle ───────────────────────────────────────────────────────
 *
 * These are the entry points a host application uses to reach its first
 * scene -- once you have one, its layers/objects/components (and any
 * further scene found via genie_find_scene()) are ordinary bison_handle
 * trees, walked with bison_call(), bison_get_..., and bison_set_... like any
 * other object (see genie_find_object() below for the one further
 * convenience this header adds on top of that). ─────────────────────────── */

/**
 * @brief Load a scene from a sandboxed path and register it under a lookup
 *        name, replacing any scene already registered under that name.
 *
 * @param g          Session handle.
 * @param path       Resource-relative source path, sandboxed against the
 *                   session's resource directory.
 * @param name       Lookup key for this scene, independent of @p path --
 *                   pass to genie_unload_scene()/genie_save_scene()/
 *                   genie_find_scene() to address it again later.
 * @param out_scene  Optional; receives the loaded scene as a `bison_handle`.
 *                   Caller must release it with `bison_release()`. Pass
 *                   `NULL` to ignore.
 * @return `GENIE_OK` or an error code (see `genie_last_error()`).
 */
GENIE_API genie_error
genie_load_scene(genie_handle g, const char* path, const char* name, bison_handle* out_scene);

/**
 * @brief Remove a previously loaded scene so subsequent genie_find_scene()
 *        calls for @p name return `NULL` and genie_save_scene() calls for
 *        it fail with `GENIE_ERR_NOT_FOUND`.
 *
 * No-op (returns `GENIE_OK`) if @p name was never loaded.
 *
 * @param g     Session handle.
 * @param name  Lookup key passed to `genie_load_scene()`.
 * @return `GENIE_OK` or an error code.
 */
GENIE_API genie_error genie_unload_scene(genie_handle g, const char* name);

/**
 * @brief Save a previously loaded scene to a sandboxed path.
 *
 * @param g     Session handle.
 * @param name  Lookup key passed to `genie_load_scene()`.
 * @param path  Resource-relative destination path.
 * @return `GENIE_OK` on success; `GENIE_ERR_NOT_FOUND` if no scene is
 *         registered under @p name; `GENIE_ERR_EXCEPTION` if the write
 *         fails (see `genie_last_error()`).
 */
GENIE_API genie_error genie_save_scene(genie_handle g, const char* name, const char* path);

/**
 * @brief Look up a previously loaded scene by its `genie_load_scene()` name.
 *
 * @param g          Session handle.
 * @param name       Lookup key passed to `genie_load_scene()`.
 * @param out_scene  Receives the scene as a `bison_handle`, or `NULL` if not
 *                   currently loaded. Caller must release a non-null result
 *                   with `bison_release()`.
 * @return `GENIE_OK` (even when @p out_scene comes back `NULL` -- that is
 *         not an error, see above) or an error code.
 */
GENIE_API genie_error genie_find_scene(genie_handle g, const char* name, bison_handle* out_scene);

/**
 * @brief O(1) lookup of an object inside @p scene by its stable `"id"` field.
 *
 * Convenience wrapper around calling `Scene`'s own registered `"find_object"`
 * bison method directly on @p scene and unwrapping its `"object"` result
 * field -- equivalent to:
 * ```c
 * bison_handle params = bison_create(0), result = NULL;
 * bison_set_key(params, bison_key("id"), id);
 * bison_call(scene, bison_key("find_object"), params, &result);
 * bison_get_object(result, bison_key("object"), out_object);
 * ```
 *
 * Requires `Scene::reindex_objects()` to have been called since the last
 * structural change to @p scene's object tree (already true immediately
 * after `genie_load_scene()`/`genie_find_scene()` -- loading reindexes
 * automatically).
 *
 * @param scene       A scene handle from `genie_load_scene()`/
 *                    `genie_find_scene()`.
 * @param id          Value of the target object's `"id"` field (use
 *                    `genie_key()` if you assigned the id from a name).
 * @param out_object  Receives the object as a **non-owning** `bison_handle`
 *                    -- do not retain past the current call, and releasing
 *                    it (`bison_release()`) is optional but harmless. `NULL`
 *                    if no object with that id is indexed in @p scene.
 * @return `GENIE_OK` (even when @p out_object comes back `NULL`) or
 *         `GENIE_ERR_NULL`/`GENIE_ERR_EXCEPTION`.
 */
GENIE_API genie_error genie_find_object(bison_handle scene, genie_hash id, bison_handle* out_object);

/* ── Automation ────────────────────────────────────────────────────────────
 *
 * Lets a host application (typically a Python script driving `genie_create_windowed()`,
 * see `bindings/python/genie/session.py`'s automation methods) see and drive
 * a genie window's rendered UI: query the live widget tree, take a
 * screenshot of exactly what the renderer produced, and inject mouse/
 * keyboard input -- mirrors wish's own `wish_automation_*` C ABI
 * (`wish_client_c.h`), adapted for genie's in-process/no-transport
 * architecture: every call below reaches straight into the session's active
 * renderer (via `bdg::wish::automation::automation_backend`, see
 * `extern/wish/src/automation/automation_backend.hpp`) with no RMI proxy or
 * network hop involved, unlike wish's client/server equivalents.
 *
 * Only meaningful for a handle from `genie_create_windowed()` whose renderer
 * implements native automation (`sdl3_gpu_renderer`/`sdl3_gl_renderer`, both
 * gated behind `WISH_ENABLE_AUTOMATION`) -- every function here returns
 * `GENIE_ERR_NOT_FOUND` against a `genie_create()` (headless) handle, or a
 * build without automation support compiled in. Each blocks the calling
 * thread until the render thread has serviced the request against a
 * complete frame (the same promise/future hand-off wish's native SDL3
 * automation uses -- see that feature's `src/automation/DESIGN.md` section).
 */

/**
 * @brief Snapshot the current widget tree (and each widget's hit-test rect/
 *        hover/active/visible state) as JSON.
 *
 * @param g         Session handle from `genie_create_windowed()`.
 * @param root      Dot-path filter restricting the snapshot to one subtree,
 *                  or `NULL`/empty for the whole tree.
 * @param out_json  Receives a heap-allocated, null-terminated JSON string on
 *                  success. Release with `bison_free_string()`.
 * @return `GENIE_OK`, `GENIE_ERR_NULL`, `GENIE_ERR_NOT_FOUND` (automation
 *         unsupported), or `GENIE_ERR_EXCEPTION`.
 */
GENIE_API genie_error genie_automation_get_tree(genie_handle g, const char* root, char** out_json);

/**
 * @brief Fetch every application log message recorded so far, oldest first,
 *        as JSON (`{seq, timestamp, level, message}` per entry).
 *
 * @param g         Session handle from `genie_create_windowed()`.
 * @param out_json  Receives a heap-allocated, null-terminated JSON string on
 *                  success. Release with `bison_free_string()`.
 * @return `GENIE_OK`, `GENIE_ERR_NULL`, `GENIE_ERR_NOT_FOUND`, or `GENIE_ERR_EXCEPTION`.
 */
GENIE_API genie_error genie_automation_get_logs(genie_handle g, char** out_json);

/**
 * @brief Capture a PNG-encoded screenshot of exactly what the renderer
 *        produced this frame.
 *
 * @param g             Session handle from `genie_create_windowed()`.
 * @param out_png_data  Receives heap-allocated PNG bytes (not
 *                       null-terminated -- use @p out_len). Release with
 *                       `bison_free_string()`.
 * @param out_len       Receives the byte length of `*out_png_data`.
 * @return `GENIE_OK`, `GENIE_ERR_NULL`, `GENIE_ERR_NOT_FOUND`, or `GENIE_ERR_EXCEPTION`.
 */
GENIE_API genie_error genie_automation_screenshot(genie_handle g, char** out_png_data, size_t* out_len);

/**
 * @brief Inject a synthetic mouse-move event at window-relative coordinates.
 * @return `GENIE_OK`, `GENIE_ERR_NULL`, `GENIE_ERR_NOT_FOUND`, or `GENIE_ERR_EXCEPTION`.
 */
GENIE_API genie_error genie_automation_mouse_move(genie_handle g, float x, float y);

/**
 * @brief Inject a synthetic mouse-button press/release.
 * @param button  0 = left, 1 = right, 2 = middle.
 * @param down    Non-zero for press, zero for release.
 * @return `GENIE_OK`, `GENIE_ERR_NULL`, `GENIE_ERR_NOT_FOUND`, or `GENIE_ERR_EXCEPTION`.
 */
GENIE_API genie_error genie_automation_mouse_button(genie_handle g, int button, int down);

/**
 * @brief Inject a synthetic key press/release.
 * @param keycode  Platform keycode (`SDL_Keycode`).
 * @param down     Non-zero for press, zero for release.
 * @return `GENIE_OK`, `GENIE_ERR_NULL`, `GENIE_ERR_NOT_FOUND`, or `GENIE_ERR_EXCEPTION`.
 */
GENIE_API genie_error genie_automation_key_event(genie_handle g, int keycode, int down);

/**
 * @brief Inject synthetic UTF-8 text input (e.g. for typing into an
 *        `InputText`).
 * @return `GENIE_OK`, `GENIE_ERR_NULL`, `GENIE_ERR_NOT_FOUND`, or `GENIE_ERR_EXCEPTION`.
 */
GENIE_API genie_error genie_automation_text_input(genie_handle g, const char* utf8_text);

#ifdef __cplusplus
} /* extern "C" */
#endif
