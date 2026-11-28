// MIT License © 2026 Binary Dice Games
/**
 * @file genie_client_c.h
 * @brief C ABI for embedding genie -- a host application's RMI client to an
 *        in-process genie server.
 *
 * Each `genie_handle` runs a `genie::server` (engine state, managers,
 * renderer) in-process and a `genie::client` connected to it over bison's
 * in-memory transport -- the same client/server split as every wish
 * application. The host application is the client: it never touches
 * engine objects directly, only through RMI proxies.
 *
 * This header only adds genie-specific session/scene operations on top of
 * the generic object model: every engine object the host holds is a
 * `genie_object_handle` -- a proxy to a live server object, driven with
 * `genie_object_get()`/`genie_object_set()`/`genie_object_call()` and
 * released with `genie_object_release()`. `bison_handle`s (`bison_c.h`)
 * only carry *values*: method parameters, `set` patches, and `get`/`call`
 * results (a `get` result is a snapshot copy -- writing to it changes
 * nothing on the server). Per spec/01_core_architecture/DESIGN.md's
 * "Architectural decisions" section ("Every public capability is a bison field
 * or method"), that surface -- plus the handful of plain functions below that
 * bootstrap a host application's first handle -- is the *entire* way to drive
 * genie.
 *
 * ## Object references
 *
 * - **Passing an object** to a method (`Layer.add_object`'s `"object"`,
 *   `Object.set_component`'s `"component"`, `__GenieSceneManager.add`'s
 *   `"scene"`, ...): store `genie_object_id(handle)` in the parameter with
 *   `bison_set_key()`. The server resolves the id against the session's
 *   objects -- the same convention wish uses for `"children"`.
 * - **Receiving an object** a method returns (`scene_manager.load`/`find`,
 *   `asset_manager.load`/`find`, `Scene.find_object`,
 *   `Object.find_component`): the result field holds an object id; turn it
 *   into a handle with `genie_object_ref()`. `genie_load_scene()`/
 *   `genie_find_scene()`/`genie_find_object()` do that for you.
 *
 * Releasing a handle to an object that something else owns (a scene, an
 * object linked into one, a cached asset) only drops the handle; the object
 * stays where it is.
 *
 * All functions are thread-safe unless noted otherwise. `genie_handle` is
 * heap-allocated by the library and freed with `genie_destroy()`.
 *
 * ## Typical usage
 *
 * ```c
 * genie_handle g = genie_create();
 * genie_object_handle scene = NULL;
 * genie_load_scene(g, "level1.bin", "Level1", &scene);
 * genie_object_handle player = NULL;
 * genie_find_object(g, scene, genie_key("player"), &player);
 * bison_handle patch = bison_create(0);
 * bison_set_string(patch, bison_key("name"), "Hero");
 * genie_object_set(player, patch, -1);      // edits the live object
 * bison_release(patch);
 * genie_object_release(player);
 * genie_object_release(scene);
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
 * @brief Opaque handle to a live genie server object -- a manager reached
 *        via genie_find_manager(), an object created via
 *        genie_instantiate(), or one a method returned by reference
 *        (genie_object_ref()).
 *
 * Interact with it via genie_object_get()/genie_object_set()/
 * genie_object_call()/genie_object_release() below, never by reaching into
 * the handle itself. (It is an `rmi_proxy_handle` -- rmi_c.h's own
 * `rmi_proxy_*()` functions work on it too -- but prefer the
 * genie_object_*() names below in genie-facing code.)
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
 * @brief Create and start a headless genie session.
 *
 * Starts a `genie::server` with a `wish::null_renderer` and connects a
 * `genie::client` to it over the in-memory transport (see
 * `spec/05_server/DESIGN.md`) -- there is no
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
 * Starts the `genie::server` with a live `sdl3_gpu_renderer` or
 * `sdl3_gl_renderer` (see `spec/07_rendering/DESIGN.md`'s "Renderer backends"
 * section) instead of `genie_create()`'s `wish::null_renderer`. No demo scene
 * is built -- use the ordinary object-model functions
 * (`genie_load_scene()`/`genie_instantiate()`/`genie_find_manager()`/...) on
 * the returned handle to populate the window, then the `genie_automation_*`
 * functions below to inspect/drive it.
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
 * Any `genie_object_handle` obtained from @p g must be released first --
 * this does not release them for you.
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

/**
 * @brief The session's resource directory: the sandbox every resource-
 *        relative path (scenes, assets) resolves against. Lets a host
 *        application put files where `genie_load_scene()` finds them, or
 *        collect what `genie_save_scene()` wrote.
 *
 * @param g  Session handle.
 * @return Null-terminated absolute path, valid until the next call on @p g
 *         (never NULL; empty if @p g is NULL or has no session yet).
 */
GENIE_API const char* genie_resource_dir(genie_handle g);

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
 *                -- see `spec/05_server/DESIGN.md`'s "Class registration").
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

/**
 * @brief The server-side object id of @p obj, for passing it as an object
 *        parameter (store it with `bison_set_key()`; see "Object references"
 *        at the top of this header).
 * @param obj  Valid object handle.
 * @return The id, or 0 if @p obj is NULL or released.
 */
GENIE_API genie_hash genie_object_id(genie_object_handle obj);

/**
 * @brief Turn an object a method returned by reference into a handle.
 * @param g       Session handle the result came from.
 * @param result  A `genie_object_call()` result.
 * @param field   Result field holding the object (e.g. `genie_key("asset")`
 *                for `asset_manager.load`, `genie_key("component")` for
 *                `Object.find_component`).
 * @return New object handle, or `NULL` if @p field is absent (e.g. a
 *         lookup that found nothing). Caller must release it with
 *         `genie_object_release()`.
 */
GENIE_API genie_object_handle
genie_object_ref(genie_handle g, bison_handle result, genie_hash field);

/* ── Scene lifecycle ───────────────────────────────────────────────────────
 * Entry points a host application uses to reach its first scene. Every
 * scene/object handle they return is a `genie_object_handle` to the live
 * server object. To build a scene from scratch, `genie_instantiate()` a
 * `Scene`, `Layer`s, `Object`s and components, link them with their bison
 * methods (passing `genie_object_id()`s), and register the scene with
 * `scene_manager`'s `"add"` method. ───────────────────────────────────── */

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
 * @param out_scene  Optional; receives a handle to the loaded scene. Caller
 *                   must release it with `genie_object_release()`. Pass
 *                   `NULL` to ignore.
 * @return `GENIE_OK` or an error code (see `genie_last_error()`).
 */
GENIE_API genie_error genie_load_scene(
    genie_handle g,
    const char* path,
    const char* name,
    genie_object_handle* out_scene);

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
 * @param out_scene  Receives a handle to the scene, or `NULL` if not
 *                   currently loaded. Caller must release a non-null result
 *                   with `genie_object_release()`.
 * @return `GENIE_OK` (even when @p out_scene comes back `NULL` -- that is
 *         not an error, see above) or an error code.
 */
GENIE_API genie_error genie_find_scene(
    genie_handle g,
    const char* name,
    genie_object_handle* out_scene);

/**
 * @brief O(1) lookup of an object inside @p scene by its stable `"id"` field.
 * Convenience wrapper around `Scene`'s `"find_object"` bison method:
 * ```c
 * bison_handle params = bison_create(0), result = NULL;
 * bison_set_key(params, bison_key("id"), id);
 * genie_object_call(scene, genie_key("find_object"), params, &result, -1);
 * *out_object = genie_object_ref(g, result, genie_key("object"));
 * ```
 * Requires `Scene`'s `"reindex_objects"` to have run since the last
 * structural change to @p scene's object tree (already true right after
 * `genie_load_scene()`, or `scene_manager`'s `"add"`).
 * @param g           Session handle.
 * @param scene       A scene handle from `genie_load_scene()`/
 *                    `genie_find_scene()`.
 * @param id          Value of the target object's `"id"` field.
 * @param out_object  Receives a handle to the live object, or `NULL` if no
 *                    object with that id is indexed in @p scene. Caller
 *                    must release a non-null result with
 *                    `genie_object_release()`.
 * @return `GENIE_OK` (even when @p out_object comes back `NULL`) or
 *         `GENIE_ERR_NULL`/`GENIE_ERR_EXCEPTION`.
 */
GENIE_API genie_error genie_find_object(
    genie_handle g,
    genie_object_handle scene,
    genie_hash id,
    genie_object_handle* out_object);

/* ── Automation ────────────────────────────────────────────────────────────
 *
 * Lets a host application (typically a Python script driving
 * `genie_create_windowed()`, see `bindings/python/genie/session.py`'s
 * automation methods) see and drive a genie window's rendered UI: query the
 * live widget tree, take a screenshot of exactly what the renderer produced,
 * and inject mouse/ keyboard input -- mirrors wish's own `wish_automation_*` C
 * ABI
 * (`wish_client_c.h`). Since the server runs in this process, every call
 * below reaches straight into its active renderer (via
 * `bdg::wish::automation::automation_backend`, see
 * `extern/wish/src/automation/automation_backend.hpp`) rather than through
 * an RMI round trip -- see `src/genie_client_c.cpp` for why.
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
