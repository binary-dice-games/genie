# Language Bindings

genie's host-application interface is a small C ABI built on bison's own
object model (`include/genie_client_c.h`, `genie_client_dll` --
see [spec/05_server/DESIGN.md](../spec/05_server/DESIGN.md#the-host-application-interface-a-bison-abi-dynamic-library)
for the full design). The bindings below wrap that C ABI for C++ and Python
applications that want to embed genie without compiling any genie/wish/bison
C++ source themselves -- mirroring how [wish's own bindings](../extern/wish/docs/bindings.md)
wrap `wish_client_c.h`.

A session (`genie_create()`) runs a `genie::server` in-process and drives
it as an RMI client over the in-memory transport -- the same client/server
split as every wish application. So both bindings follow wish's RMI model:

- every engine object (scene, layer, object, component, asset, manager) is
  an object handle (`genie_cpp::object` / `genie.GenieObject`) to the live
  server object; build scene content by `instantiate()`-ing classes on the
  server and linking them with their methods;
- an object passed to a method goes by id (`object.id()` in C++; in Python,
  put the `GenieObject` itself in the params dict);
- an object a method returns comes back as an id: wrap it with
  `session.ref(result, field)` (`load_scene`/`find_scene`/`find_object` do it
  for you);
- values (params, patches, results, `get()` snapshots) are bison's own
  `bison_handle`/`bison.Dynamic` -- both bindings reuse bison's bindings
  rather than reimplementing them. A snapshot is a copy: write through the
  object handle instead.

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
for parameters, patches and results, plus `genie_cpp::object`
(`bindings/cpp/include/genie_cpp/object.hpp`) wrapping a
`genie_object_handle` to a live server object (returned by
`session::instantiate()`/`find_manager()`/`ref()` and the scene lookups).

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
  genie::session s;   // starts an in-process genie::server and connects to it

  genie::object scene_mgr = s.find_manager("scene_manager");
  genie::value params;
  params.set_key("name"_key, "Level1"_key);
  auto scene = s.ref(scene_mgr.call("create"_key, params), "scene"_key);  // live handle

  genie::object layer = s.instantiate("Layer"_key, "genie"_key);         // created on the server
  genie::value link;
  link.set_key("name"_key, "L"_key);
  link.set_key("layer"_key, layer.id());                                  // objects go by id
  scene->call("add_layer"_key, link);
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

A `genie_cpp::session` starts its own in-process server and connects to it
synchronously -- these tests exercise the binding end-to-end against only
`genie_client_dll`'s C ABI, with no extra server fixture needed.

---

## Python (`bindings/python/`)

Thin `ctypes` wrapper (`bindings/python/genie/`) exposing `genie_client_c.h`
through idiomatic Python syntax. genie's ABI depends on bison's (a
`genie_object_handle` is a plain `rmi_proxy_handle`), and `libgenie_client.so` embeds `bison_c.h`/`rmi_c.h` alongside
`genie_client_c.h` in one shared object (see the `genie_client_dll` CMake
target) -- so `genie/_native.py` loads that one library and reuses
`extern/wish/extern/bison/bindings/python/bison`'s own signature setup for
the `bison_*`/`rmi_*` half of the ABI, then layers `genie_*` on top -- set
`BISON_LIB` to the same library as `GENIE_LIB`. Values (params, results,
`get()` snapshots) come back as `bison.Dynamic` -- see
[extern/wish/extern/bison/docs/bindings.md](../extern/wish/extern/bison/docs/bindings.md)
for their API.

`bison_set_key`/`bison_get_key`/`bison_add_field_key` -- bison's C ABI
support for `bison::key_t`-typed fields (an object's `"id"`, see
[spec/05_server/DESIGN.md](../spec/05_server/DESIGN.md)'s "Two bison-side fixes this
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
use a `with` block. `Session.destroy()` releases any `GenieObject` from it
that is still alive first, so a handle collected after its session's `with`
block is safe.

**Requirements:** Python 3.x. Build `genie_client_dll` first (see above).

Set `GENIE_LIB` to the full path of the shared library if it is not found
automatically (default search is `build/libgenie_client.so` /
`.dylib` / `build/Debug/genie_client.dll`):

```bash
# Linux (a default build puts it in build/src/):
export GENIE_LIB=$(pwd)/build/src/libgenie_client.so
export BISON_LIB=$GENIE_LIB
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
    scene = s.ref(scene_mgr.call("create", {"name": "Level1"}), "scene")  # live handle
    layer = s.instantiate("Layer")                                       # created on the server
    scene.call("add_layer", {"name": "L", "layer": layer})              # GenieObject goes by id
```

`Session()` above is headless (no window). Pass `renderer="sdl3_gpu"`/`"sdl3_gl"`
to open a real window and unlock `get_tree()`/`screenshot()`/`click()`/...
-- see [docs/building.md](building.md#running-native-automation-sdl3).

### Tests

```bash
python -m pytest bindings/python/tests -v
python -m unittest discover -s bindings/python/tests
```

Like the C++ tests above, constructing a `Session` starts its in-process
server synchronously, so these run end-to-end with no separate server
process.
