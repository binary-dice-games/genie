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

All steps are implemented (the user approved the bison and wish changes).
The bison and wish changes are on their `claude/cool-rubin-3uneh3`
branches; genie's submodule pointers reference those commits until they
merge upstream.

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
`CMAKE_CROSSCOMPILING_EMULATOR`, all passing. **Status: done.** Emscripten 7.0.1 via emsdk. The probe matched the
dependency table: configuring failed first on libcurl's OpenSSL lookup, and
compiling on libuv (`pthread_setname_np`); bison's and genie's own sources
compiled unchanged except for `resource_sync.hpp`'s `__int128`
`std::to_string` (fixed in step 3). The preset never needed a separate
"does not configure yet" note in `docs/building.md`, which got its final
section in step 8. Node-run tests landed with step 4 (see there).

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
RMI tests built and passing as wasm under Node. **Status: done.** As planned; when `OFF`, bison exports the PUBLIC
define `BISON_NO_NET_TRANSPORTS`, and also skips `bison_abi`, its tests,
examples, `srv`, `bindings/cpp` and `bison-cli` (all built on the network
transports or app layer). The cap is `server::kMaxEmscriptenDispatchWorkers`
(4). bison's own test suite is network-transport-based and is not built
with the option off; its RMI core over `memory_transport` is instead
exercised by genie's wasm tests (editor, server and app tests all run
through it) -- all passing under Node. Native: unchanged (option `ON`),
genie's full native suite passes.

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
element rendered, then stops cleanly. **Status: done.** As planned, with the API spelled
`set_external_render_loop(bool)` (before `start()`) + `run_frame()`;
`render_loop()`'s body is now `render_iteration()`, shared by both.
`http_get` is `src/net/http_client_emscripten.cpp` (`emscripten_fetch`,
synchronous, refuses the main thread). `app/` and `examples/` are also
skipped under Emscripten. `machine_info.cpp` needed no change.
`resource_sync.hpp`: `__int128` ticks narrowed for `std::to_string`.
Tests: new `tests/test_external_render_loop.cpp` (5 tests, using a
recording renderer rather than `console_renderer`: setup/poll/teardown run
on the calling thread, no thread in external mode, quit -> teardown once,
`run_frame()` throws in default mode, default mode unchanged) and the
existing `test_server` (17) pass natively.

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
pass under Node; native build unchanged. **Status: done.** `find_package(OpenGL)` resolves under Emscripten, so
no GL special-casing was needed there; Box2D and miniaudio build with their
defaults (Box2D's AVX2 is off by default; miniaudio's CMake enables only
Web Audio under Emscripten -- AudioWorklet mode left for later). Asset
baking: `GENIE_HOST_ASSET_PROCESSOR` / `find_program()` (hint
`./build/tools/asset_processor`) with a configure error otherwise;
`tools/` isn't built for wasm. Also: `src/assets/stb_image_impl.cpp`
(genie_core relied on wish's web renderer for stb_image's implementation).
Tests: `tests/CMakeLists.txt` links test executables with
`-sPROXY_TO_PTHREAD -sNODERAWFS -sPTHREAD_POOL_SIZE=24` and discovers them
at ctest time; `ctest --test-dir build-wasm`: 879/879 pass under Node (the two
mixer-driven audio tests skip there, see step 7; `sdl3_gl_renderer`'s
lifecycle tests aren't built for wasm). Native: full suite passes.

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
(Mesa provides one). **Status: done.** No GLSL changes were needed -- all six shaders were
already valid GLSL ES 3.00 after the header swap. The profile adds
`glClearDepthf` (loaded like the other entry points) and, in the browser,
swap interval 1 (requestAnimationFrame pacing). Native opt-in:
`-DGENIE_SDL3_GL_ES=ON` (also compiles `imgui_impl_opengl3.cpp` with
`IMGUI_IMPL_OPENGL_ES3`). Tests: `test_gl_gbuffer_shaders.cpp` (rewrite
contract + all six shaders through `glslangValidator`) passes natively;
the lifecycle tests could not run natively in both profiles here (no
display; they skip as before). The browser smoke test exercises the ES
profile on a real WebGL2 context instead.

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
**Status: done.** As planned (`run_in_browser()` in `app/main.cpp`,
`app/wasm/shell.html`, `tools/wasm/serve.py`, `docs/examples.md`), with a
`[genie] demo scene ready` line added to `demo_client::on_session()`.
The smoke test is `tests/wasm/smoke_test.cjs` (Node Playwright -- the
variant installed in the cloud environment -- instead of Python); it
passes in headless Chromium/SwiftShader: scene ready, page cross-origin
isolated, 64+ distinct canvas colours, no aborts or page errors. The pool
is 16 (`GENIE_WASM_PTHREAD_POOL_SIZE`).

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
after a click. **Status: done.** Input needed no code change (SDL3's Emscripten port);
the shell focuses the canvas on pointer-down so keys reach SDL. Audio did:
miniaudio's Web Audio backend only works on the browser main thread, so
`audio_manager` proxies engine init/teardown there
(`run_on_browser_main_thread()`); without it the engine silently fell back
to device-less mode. miniaudio already resumes the `AudioContext` on the
first gesture. Smoke test: after a click the context is `running`, and a
key press doesn't break anything. Under Node there is no Web Audio and
miniaudio has no null backend on Emscripten, so two mixer tests skip there.
Clicking an object to select it isn't asserted (no automation in the
browser build yet); left as a follow-up.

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
**Status: done.** `wasm-release` preset (`GENIE_WASM_RELEASE`: `-flto
--closure=1`; both presets compile at `-O3`). Measured with Emscripten
7.0.1: `genie.wasm` 8.6 MB release / 8.7 MB default (4.4 / 4.3 MB gzip -9),
`genie.js` 108 KB / 313 KB, `genie.data` 5.8 MB -- recorded in
`docs/building.md`. The smoke test passes against both builds; its audio
probe wraps `AudioContext` itself because Closure renames miniaudio's JS
names. Docs: `docs/building.md` "WebAssembly (browser build)",
`docs/examples.md`, README iteration 25, `spec/07`/`10`/`12` notes, wish's
`DESIGN.md`/`docs/building.md`/`CHANGELOG.md` and bison's
`docs/building.md`/`CHANGELOG.md`. Nothing new in `docs/known-issues.md`;
open follow-ups are listed in DESIGN.md's "Risks and open questions".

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
