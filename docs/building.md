# genie — Building

genie inherits its platform support from wish: **Linux, MSYS2, and native
Windows (MSVC)**. See [wish's own building guide](../extern/wish/docs/building.md)
for prerequisites (CMake, a C++20 compiler, and the packages wish's SDL3/ImGui
stack needs on each platform) -- genie only supports the standalone mode,
which needs at least one of `WISH_ENABLE_SDL3` (the default) or
`WISH_ENABLE_WEB` on, so the `genie` app has a renderer backend to run.

genie's own renderers -- `sdl3_gpu` and `web_deferred` (DESIGN.md §1, §12) --
are the two **main**, tested renderer backends, and are ON by default
(`GENIE_ENABLE_SDL3_GPU`, `GENIE_ENABLE_WEB_DEFERRED` below). wish's
forward-only `sdl3`/`web` renderers remain available for compatibility but
new genie features only need to be tested against `sdl3_gpu`/`web_deferred`.

## Getting the source

Clone the repository and initialize submodules (`extern/wish`, plus
everything wish itself needs):

```sh
git clone <genie-repo-url>
cd genie
git submodule update --init --recursive
```

## Configuring

```sh
cmake -S . -B build
```

### CMake options

| Option | Default | Description |
|--------|---------|-------------|
| `GENIE_BUILD_TESTS` | `ON` | Build and register genie's GoogleTest suite. |
| `GENIE_ENABLE_SDL3_GPU` | `ON` | Build `sdl3_gpu_renderer`, genie's own SDL_GPU-based deferred rendering backend and one of genie's two main renderers (DESIGN.md §1, §12). Requires `glslc` (Ubuntu/Debian: `apt-get install glslc`, part of the `shaderc` package) on `PATH` to compile `src/imgui/shaders/*.glsl` to SPIR-V at build time. |
| `GENIE_ENABLE_WEB_DEFERRED` | `ON` | Build `web_deferred_renderer`, genie's own WebGL2 MRT deferred rendering web backend and the other of genie's two main renderers (DESIGN.md §1, §12.10). Requires `WISH_ENABLE_WEB=ON` (genie seeds this default to `ON` itself, overriding wish's own default, so this "just works" unless explicitly overridden). |

wish's own CMake options (`WISH_ENABLE_SDL3`, `WISH_ENABLE_WEB`, etc.) are
still available and forwarded through `add_subdirectory(extern/wish)` -- see
[wish's building.md](../extern/wish/docs/building.md#cmake-options) for the
full list. genie forces `WISH_BUILD_TESTS=OFF` so wish's own (much larger)
test suite doesn't build as part of a normal genie build, and defaults
`WISH_ENABLE_WEB=ON` (see `GENIE_ENABLE_WEB_DEFERRED` above).

## Building

```sh
cmake --build build
```

The `genie` app binary lands at `build/app/genie` (`build/app/genie.exe` on
Windows).

`cmake --build build` also bakes `assets/` into `resources/` (DESIGN.md
§17) via the `genie_assets` target, which `genie` depends on -- no extra
step needed, and cheap on an unchanged tree (the baker skips anything
already up to date). The shader toolchain (its only toolchain so far, used
to bake the checked-in demo shader) needs `glslc` on `PATH` -- the same
prerequisite `GENIE_ENABLE_SDL3_GPU` already documents, but required
*unconditionally* here, independent of that option: `genie_asset_processor`
exits non-zero if any asset fails to bake, which fails the whole
`cmake --build` (by design -- a broken/missing shader shouldn't silently
ship a stale or missing `resources/`). Run the baker by hand while
iterating on asset content, without a full rebuild:

```sh
./build/tools/asset_processor/genie_asset_processor --help
```

## Running the tests

```sh
ctest --test-dir build
```

## Deferred rendering -- genie's main renderers

### `--renderer sdl3_gpu`

Building the SDL_GPU backend (`GENIE_ENABLE_SDL3_GPU`, `ON` by default) needs
`glslc` on `PATH` (see the CMake options table above). Actually *running* it
needs a Vulkan-capable device -- on a machine/container with no GPU, install
a software Vulkan implementation (Ubuntu/Debian: `apt-get install
mesa-vulkan-drivers`, which provides the llvmpipe/lavapipe software
rasterizer) so `SDL_CreateGPUDevice()` has something to bind to. See
DESIGN.md §12 for the pipeline itself and its current limitations.

If a build environment has neither `glslc` nor a way to install it, configure
with `-DGENIE_ENABLE_SDL3_GPU=OFF` to fall back to `--renderer sdl3` (wish's
forward-only renderer, compatibility only).

### `--renderer web_deferred`

Building the WebGL2 MRT web backend (`GENIE_ENABLE_WEB_DEFERRED`, `ON` by
default) needs no extra tools -- open `http://<web_bind>:<web_port>` in any
WebGL2-capable browser (including headless Chromium, e.g. via automation).
See DESIGN.md §12.10 for the protocol and browser client. If
`-DWISH_ENABLE_WEB=OFF` is passed explicitly, also pass
`-DGENIE_ENABLE_WEB_DEFERRED=OFF` (its prerequisite) to fall back to
`--renderer web` (wish's forward-only renderer, compatibility only).
