# Language Bindings

genie's host-application interface is a small C ABI built on bison's own
object model (`include/genie_client_c.h`, `genie_client_dll` --
see [src/server/DESIGN.md](../src/server/DESIGN.md#the-host-application-interface-a-bison-abi-dynamic-library)
for the full design). The bindings below wrap that C ABI for C++ and Python
applications that want to embed genie without compiling any genie/wish/bison
C++ source themselves -- mirroring how [wish's own bindings](../extern/wish/docs/bindings.md)
wrap `wish_client_c.h`.

Both bindings are layered directly on bison's own C++/Python bindings rather
than reimplementing any part of them: a genie scene, and everything inside
it (layers, objects, components), is a plain `bison_handle`/`bison.Dynamic`
tree, walked with the exact same field/method accessors bison's own binding
already provides.

Build `genie_client_dll` first (shared by both bindings):

```bash
cmake -S . -B build -DGENIE_BUILD_SHARED=ON
cmake --build build --target genie_client_dll
```

---

## C++ (`bindings/cpp/`)

Header-only wrapper (`bindings/cpp/include/genie_cpp/`) around
`genie_client_c.h` (plus `bison_c.h`/`rmi_c.h`), for C++ applications that
only want to link the prebuilt `genie_client_dll` shared library -- no
genie/wish/bison source needs to be compiled in.

Since C++ (unlike Python) has `constexpr`, `genie_cpp::key_t`'s `const
char*` constructor reimplements the FNV-1a hash used by
`genie_key()`/`bison_key()`/`"name"_key` as a `constexpr` function instead of
calling into the shared library: a `"name"_key` literal is evaluated
entirely at compile time and costs nothing at runtime, with no
hashing-related library call at all -- see `bindings/cpp/include/genie_cpp/key.hpp`
(mirrors `wish_cpp::key_t`, [wish's own bindings/cpp/include/wish_cpp/key.hpp](../extern/wish/bindings/cpp/include/wish_cpp/key.hpp)).
Only names known solely at runtime (e.g. a name read from a config file) pay
for hashing, via that same function, at the point they're used.

There is no header-only equivalent of `bison::dynamic` (that class is
compiled/linked library code), so this binding ships its own thin
`genie_cpp::value` -- a header-only RAII wrapper directly over `bison_handle`
(`bindings/cpp/include/genie_cpp/value.hpp`, mirroring `wish_cpp::value`) --
for scene/layer/object field access and method calls, plus
`genie_cpp::object` (`bindings/cpp/include/genie_cpp/object.hpp`) wrapping a
session-tracked `genie_object_handle` (returned by `session::instantiate()`/
`session::find_manager()`).

**Requirements:** A C++17 compiler and CMake.

The `genie_cpp` CMake target (`bindings/cpp/CMakeLists.txt`, added
automatically when `GENIE_BUILD_SHARED=ON`) is an `INTERFACE` library that
sets up the include paths and links `genie_client_dll` -- link your own
target against it the same way `genie_cpp_binding_example` does.

### Running the example

```bash
cmake --build build --target genie_cpp_binding_example
./build/bindings/cpp/genie_cpp_binding_example
```

`bindings/cpp/examples/scene_smoke.cpp` is a line-for-line port of
`tests/c_abi/smoke_test.c` (the plain-C ABI smoke test) using the ergonomic
C++ wrapper: build a scene through `scene_manager`, save/reload it from
disk, walk and mutate the reloaded tree.

Quick-start snippet:

```cpp
#include <genie_cpp/genie.hpp>

namespace genie = bdg::genie::binding;
using namespace bdg::genie::binding;  // for the "_key" literal operator

int main() {
  genie::session s;   // boots a full in-process genie::standalone

  genie::object scene_mgr = s.find_manager("scene_manager");
  genie::value params;
  params["name"_key] = std::string{"Level1"};
  genie::value result = scene_mgr.call("create"_key, params);

  auto scene = result.get_object("scene"_key);
  scene->set_string("description"_key, "A fresh, empty scene");
}
```

A registered class's own `key_t`-typed fields (e.g. an object's `"id"`) go
through `value::set_key()`/`get_key()`, not `set_int()`/`get_int()` --
`bison_set_key()`/`bison_get_key()` (not `bison_set_int()`) are the only way
to read or write a field the C++ side declares as `bison::key_t`, a distinct
bison field-variant type from `int32_t`.

### Tests

```bash
cmake --build build --target genie_cpp_binding_tests
ctest --test-dir build -R genie_cpp_binding_tests
```

Unlike wish's own `bindings/cpp` tests (which spin up a real `wish::server`
as a counterpart process), a `genie_cpp::session` boots a full in-process
session synchronously -- these tests exercise the binding end-to-end against
only `genie_client_dll`'s C ABI, with no extra server fixture needed.

---

## Python (`bindings/python/`)

Thin `ctypes` wrapper (`bindings/python/genie/`) exposing `genie_client_c.h`
through idiomatic Python syntax. genie's ABI depends on bison's (a
`genie_object_handle` is just a plain `rmi_proxy_handle`, reused purely for
its thread-safe, session-queued dispatch -- see `genie_client_c.h`'s own top
comment), and `libgenie_client.so` embeds `bison_c.h`/`rmi_c.h` alongside
`genie_client_c.h` in one shared object (see the `genie_client_dll` CMake
target) -- so `genie/_native.py` loads that one library and reuses
`extern/wish/extern/bison/bindings/python/bison`'s own signature setup for
the `bison_*`/`rmi_*` half of the ABI, then layers `genie_*` on top. This is
also why scenes and everything inside them come back as plain
`bison.Dynamic` instances -- see
[extern/wish/extern/bison/docs/bindings.md](../extern/wish/extern/bison/docs/bindings.md)
for their API.

`bison_set_key`/`bison_get_key`/`bison_add_field_key` -- bison's C ABI
support for `bison::key_t`-typed fields (an object's `"id"`, see
[src/server/DESIGN.md](../src/server/DESIGN.md)'s "Two bison-side fixes this
surface depends on") -- come along for free as part of reusing bison's own
Python binding: `Dynamic.set_key(name, value)` writes one (a plain Python
`int` handed to `obj["id"] = ...` is always written as a different bison
field-variant type, `int32`, since there's no way to tell the two apart from
the value alone), and plain item access (`obj["id"]`) reads one back
automatically once the other field types have all failed by type mismatch --
see [extern/wish/extern/bison/docs/bindings.md](../extern/wish/extern/bison/docs/bindings.md)
for the full `Dynamic` API.

Field/method names are hashed through `genie.key()`, which *is*
`bison.dynamic.key()` (the same `functools.lru_cache`-memoized function, not
a separate copy) -- so a name used more than once (e.g. `"id"`, a class
name) costs one dictionary lookup after the first call instead of a repeated
`genie_key()`/`bison_key()` FFI round trip.

No installation needed -- import directly. Every handle is RAII-wrapped
(`Session`, `GenieObject`, and the reused `bison.Dynamic`); none of the
`genie_destroy()` / `genie_object_release()` / `bison_release()` functions
need to be called directly outside of matching them 1:1 in code that doesn't
use a `with` block.

**Requirements:** Python 3.x. Build `genie_client_dll` first (see above).

Set `GENIE_LIB` to the full path of the shared library if it is not found
automatically (default search is `build/libgenie_client.so` /
`.dylib` / `build/Debug/genie_client.dll`):

```bash
# Linux:
export GENIE_LIB=$(pwd)/build/libgenie_client.so
# macOS:
export GENIE_LIB=$(pwd)/build/libgenie_client.dylib
# Windows (cmd):
set GENIE_LIB=%cd%\build\Debug\genie_client.dll
# Windows (powershell):
$env:GENIE_LIB = "$PWD\build\Debug\genie_client.dll"
```

### Running the example

```bash
python bindings/python/examples/scene_smoke.py
```

A line-for-line port of `tests/c_abi/smoke_test.c`, same round trip as the
C++ example above.

Quick-start snippet:

```python
from genie import Session

with Session() as s:
    scene_mgr = s.find_manager("scene_manager")
    result = scene_mgr.call("create", {"name": "Level1"})
    scene = result["scene"]
    scene["description"] = "A fresh, empty scene"
```

`Session()` above is headless (no window). Pass `renderer="sdl3_gpu"`/`"sdl3_gl"`
to open a real window and unlock `get_tree()`/`screenshot()`/`click()`/...
-- see [docs/building.md](building.md#running-native-automation-sdl3).

### Tests

```bash
python -m pytest bindings/python/tests -v
python -m unittest discover -s bindings/python/tests
```

Like the C++ tests above, constructing a `Session` boots a full in-process
session synchronously, so these run end-to-end with no separate server
process.
