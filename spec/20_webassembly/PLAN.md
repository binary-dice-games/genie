# 20_webassembly — Implementation Plan

See [DESIGN.md](DESIGN.md) for the architecture this plan builds: the whole
`genie` app (server + client over `memory_transport`) compiled with
Emscripten and pthreads, rendering through a GLES 3.0 profile of
`sdl3_gl_renderer` on the browser main thread.

Steps 2 and 3 change the bison and wish submodules. Per `CLAUDE.md` ("The
bison library"), each such change is proposed to the user and approved
before it is implemented, and lands upstream first, then the submodule
pointer is updated. Every step leaves the native build and its full test
suite passing with default options.

## 1. Toolchain bring-up and portability probe

**Goal**: an Emscripten toolchain is available and the dependency-free
parts of genie build and pass their tests as wasm under Node, so later
steps only deal with the known blockers.

**Deliverables**:
- `CMakePresets.json`: a `wasm` configure preset (Emscripten toolchain
  file, `build-wasm/` binary dir, the options from DESIGN.md section 8:
  `GENIE_ENABLE_SDL3_GPU`/`GENIE_ENABLE_WEB_DEFERRED`/`GENIE_ENABLE_VIDEO`/
  `GENIE_BUILD_SHARED`/`WISH_ENABLE_WEB`/`WISH_BUILD_SHARED` all `OFF`,
  `-pthread -fwasm-exceptions` in `CMAKE_C_FLAGS`/`CMAKE_CXX_FLAGS`).
- `docs/building.md`: a "WebAssembly (Emscripten)" section -- emsdk
  version, installing it, the preset, and that the preset does not
  configure yet past step 3 (kept accurate as steps land).
- A written record (in this step's **Status**) of what fails to configure
  or compile, confirming or correcting DESIGN.md's dependency table.

**Tests**: `genie_math_tests`, the navigation grid tests, `genie_config`
tests and `genie_events_tests` built against bison only where that is
already possible, run with `node` through ctest's
`CMAKE_CROSSCOMPILING_EMULATOR`, all passing. **Status: not started.**

## 2. bison: build without network transports (needs approval)

**Goal**: bison builds for Emscripten with only `memory_transport`, and
its RMI server's dispatch worker count can be capped.

**Deliverables** (in bison, then the submodule pointer in wish and genie):
- `CMakeLists.txt`: `BISON_ENABLE_NET_TRANSPORTS` option (default `ON`,
  `OFF` when `EMSCRIPTEN`) that drops libuv, mbedTLS and the socket,
  TLS, named-pipe and term transport sources plus any code that
  references them (e.g. `src/app/transport_flags.hpp` paths).
- `src/rmi/server/server.cpp`: dispatch worker count capped under
  `__EMSCRIPTEN__` (or a server setting), documented in its header.

**Tests**: bison's own suite unchanged natively; its `memory_transport`
RMI tests built and passing as wasm under Node. **Status: not started.**

## 3. wish: Emscripten build and externally driven render loop (needs approval)

**Goal**: `wish_server`/`wish_client` build for Emscripten with SDL3 on,
and a host can drive frames itself instead of `wish::server` running its
own render thread.

**Deliverables** (in wish, then the submodule pointer in genie):
- `CMakeLists.txt`: civetweb and libcurl skipped under `EMSCRIPTEN` (same
  shape as the `ANDROID` guard); SDL3_image's tiff/webp/avif externals
  off under `EMSCRIPTEN`.
- `src/net/http_client.cpp`: Emscripten implementation of `http_get` via
  `emscripten_fetch` (synchronous, off the main thread), or an
  "unsupported" error if that proves larger than planned (update this
  step first).
- `src/server/server.hpp/.cpp`: `render_loop()`'s body extracted into a
  public `run_frame()`; a start option that skips creating
  `render_thread_`, with `setup()` called on the first `run_frame()`;
  `stop()` not joining a thread it never started. Documented contract:
  `run_frame()` is called from one thread only.
- `src/server/machine_info.cpp`: missing `/proc` files report 0 (verify;
  change only if needed).

**Tests**: wish's native suite unchanged; a new native test that starts a
server with the external-loop option over `memory_transport` with
`console_renderer`, calls `run_frame()` in a loop, and sees an RMI-created
element rendered, then stops cleanly. **Status: not started.**

## 4. genie: CMake configuration for Emscripten

**Goal**: `genie_core`, `genie_server`, `genie_client` and
`genie_demo_client` configure and compile with the `wasm` preset.

**Deliverables**:
- `CMakeLists.txt` / `src/CMakeLists.txt`: `EMSCRIPTEN` handling --
  `GENIE_ENABLE_SDL3_GL` uses `-sUSE_WEBGL2=1 -sFULL_ES3=1` instead of
  `find_package(OpenGL)`; Box2D's AVX2 option off; miniaudio built with
  its Web Audio backend (AudioWorklet mode if it builds cleanly,
  `-sAUDIO_WORKLET -sWASM_WORKERS`); `GENIE_ENABLE_SDL3_GL` forced on and
  checked (wasm needs a renderer).
- Asset baking (DESIGN.md section 5): `GENIE_HOST_ASSET_PROCESSOR` cache
  path, `find_program()` fallback, `genie_assets` runs it when
  cross-compiling, or a configure error naming the native build to run
  first. `tools/asset_processor` is not built for wasm.

**Tests**: the step-1 Node tests still pass; `genie_scene_tests`,
`genie_events_tests` and the other GPU-free suites now build as wasm and
pass under Node; native build unchanged. **Status: not started.**

## 5. `sdl3_gl_renderer` GLES 3.0 profile

**Goal**: `sdl3_gl_renderer` runs on an OpenGL ES 3.0 / WebGL2 context,
selected at compile time.

**Deliverables**:
- `src/render/sdl3_gl_renderer.cpp/.hpp`: `GENIE_GL_ES` profile (defined
  under `__EMSCRIPTEN__`, and settable natively): ES 3.0 context
  attributes, `ImGui_ImplOpenGL3_Init("#version 300 es")`, ES headers.
- `src/render/gl_gbuffer_shaders.hpp`: one helper that rewrites the
  `#version 330 core` header into `#version 300 es` + precision
  qualifiers for the ES profile; any shader construct that is not valid
  GLSL ES 300 fixed in the shared source.
- `spec/07_rendering/DESIGN.md`: the `sdl3_gl_renderer` section documents
  the ES profile.

**Tests**: a native unit test compiling all six shaders through the ES
rewrite with glslang (`glslangValidator`, if present; skipped otherwise)
to check they are valid GLSL ES 300; the existing `sdl3_gl_renderer`
tests pass natively in both profiles where a GLES context is available
(Mesa provides one). **Status: not started.**

## 6. Browser entry point and packaging

**Goal**: `genie.html` opens in a browser, builds the demo scene and
renders it.

**Deliverables**:
- `app/main.cpp`: an `__EMSCRIPTEN__` path -- start the server with the
  external render loop, run the demo client on a `std::thread`, drive
  `server.run_frame()` from `emscripten_set_main_loop()`, cancel the loop
  and join on quit. Native `main()` unchanged.
- `app/CMakeLists.txt`: under `EMSCRIPTEN`, `genie` links as
  `genie.html` with a custom shell (`app/wasm/shell.html`: full-window
  canvas, URL query string to `Module.arguments`, load progress),
  `--preload-file resources@/resources`,
  `GENIE_RESOURCES_DIR="/resources"`, and the link flags in DESIGN.md
  section 8 (`-sPTHREAD_POOL_SIZE` sized from step 2's cap).
- `tools/wasm/serve.py`: a static file server that sets COOP/COEP
  headers and the right `application/wasm` MIME type.
- `docs/examples.md`: running the wasm build.

**Tests**: `tests/wasm/test_wasm_smoke.py` (Playwright, headless
Chromium): serves `build-wasm/app/`, opens `genie.html`, waits for the
demo client's "scene loaded" console line, asserts no uncaught error or
`Aborted(` in the console, and that a canvas screenshot has non-background
pixels. Runs only when `build-wasm/app/genie.html` exists.
**Status: not started.**

## 7. Input and audio in the browser

**Goal**: keyboard, mouse and touch drive the editor and input action
maps, and audio plays after the first user gesture.

**Deliverables**:
- Fixes, if any, in `src/input/input_manager.cpp` for SDL3 Emscripten
  differences (key codes, pointer lock, gamepad hot-plug).
- `src/audio/audio_manager.cpp`: resume the Web Audio context on the
  first input event if miniaudio does not already do it.
- `spec/12_input/DESIGN.md`, `spec/10_audio/DESIGN.md`: wasm notes.

**Tests**: the smoke test extended -- a Playwright click on an object in
the canvas selects it (the Inspector window title or a console line
changes), and a key press is reported by an input action bound in the
demo; audio verified by checking the `AudioContext` state is `running`
after a click. **Status: not started.**

## 8. Release build, size and docs

**Goal**: an optimised build is measured and the feature is documented.

**Deliverables**:
- `wasm-release` preset: `-O3`, `-flto`, `--closure 1`.
- `docs/building.md`: final WebAssembly section, including hosting
  requirements (COOP/COEP, compression, `coi-serviceworker` for static
  hosts) and measured `.wasm`/`.data` sizes.
- `README.md`: one iteration paragraph; `spec/INDEX.md` status updated;
  this plan's statuses filled in.
- `docs/known-issues.md`: any limitation left open.

**Tests**: the smoke test passes against the release build.
**Status: not started.**

## Completion Criteria

- `emcmake`-based `wasm` preset builds `genie.html` from a clean tree
  (after a native asset bake), with no source forks of genie, wish or
  bison beyond the approved, upstreamed changes.
- The demo scene renders in headless Chromium in Deferred and Forward
  modes, the editor responds to mouse and keyboard, and audio plays after
  a user gesture.
- GPU-free genie unit tests pass as wasm under Node.
- The native build, with default options, and its whole test suite are
  unaffected.
- `docs/building.md`, `docs/examples.md`, `spec/07_rendering/DESIGN.md`
  and `spec/INDEX.md` describe the wasm build as implemented.
