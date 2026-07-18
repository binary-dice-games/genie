# genie — Building

genie inherits its platform support from wish: **Linux, MSYS2, and native
Windows (MSVC)**. See [wish's own building guide](../extern/wish/docs/building.md)
for prerequisites (CMake, a C++20 compiler, and the packages wish's SDL3/ImGui
stack needs on each platform) -- genie only supports the standalone mode,
which needs at least one of `WISH_ENABLE_SDL3` (the default) or
`WISH_ENABLE_WEB` on, so the `genie` app has a renderer backend to run.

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
| `GENIE_ENABLE_SDL3_GPU` | `OFF` | Build `sdl3_gpu_renderer`, the SDL_GPU-based deferred rendering backend (DESIGN.md §12). Requires `glslc` (Ubuntu/Debian: `apt-get install glslc`, part of the `shaderc` package) on `PATH` to compile `src/imgui/shaders/*.glsl` to SPIR-V at build time. |

wish's own CMake options (`WISH_ENABLE_SDL3`, `WISH_ENABLE_WEB`, etc.) are
still available and forwarded through `add_subdirectory(extern/wish)` -- see
[wish's building.md](../extern/wish/docs/building.md#cmake-options) for the
full list. genie forces `WISH_BUILD_TESTS=OFF` so wish's own (much larger)
test suite doesn't build as part of a normal genie build.

## Building

```sh
cmake --build build
```

The `genie` app binary lands at `build/app/genie` (`build/app/genie.exe` on
Windows).

## Running the tests

```sh
ctest --test-dir build
```

## Deferred rendering (`--renderer sdl3_gpu`)

Building the SDL_GPU backend (`-DGENIE_ENABLE_SDL3_GPU=ON`) needs `glslc` on
`PATH` (see the CMake options table above). Actually *running* it needs a
Vulkan-capable device -- on a machine/container with no GPU, install a
software Vulkan implementation (Ubuntu/Debian: `apt-get install
mesa-vulkan-drivers`, which provides the llvmpipe/lavapipe software
rasterizer) so `SDL_CreateGPUDevice()` has something to bind to. See
DESIGN.md §12 for the pipeline itself and its current limitations.
